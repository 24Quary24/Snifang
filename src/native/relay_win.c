/* WinHTTP cannot use SOCKS5, nor send a proxy password without an extra round trip. This relay
   listens on the loopback address, accepts only this program's own connections, and passes them
   on through the proxy the user chose. */
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { HTTP_PROXY = 1, SOCKS_PROXY = 2, HEAD_MAX = 65536 };

typedef struct { int mode; unsigned short port; char host[256], user[256], pass[256]; } Proxy;

static SRWLOCK lock = SRWLOCK_INIT;
static Proxy proxy;
static unsigned short listen_port;

static int send_all(SOCKET s, const char *p, int n) {
    while (n > 0) { int k = send(s, p, n, 0); if (k <= 0) return 0; p += k; n -= k; }
    return 1;
}
static int recv_all(SOCKET s, unsigned char *p, int n) {
    while (n > 0) { int k = recv(s, (char *)p, n, 0); if (k <= 0) return 0; p += k; n -= k; }
    return 1;
}

static int is_ours(unsigned short peer) {
    ULONG size = 0;
    int ours = 0;
    GetExtendedTcpTable(NULL, &size, FALSE, AF_INET, TCP_TABLE_OWNER_PID_CONNECTIONS, 0);
    size += 16384;
    MIB_TCPTABLE_OWNER_PID *t = malloc(size);
    if (!t) return 0;
    if (GetExtendedTcpTable(t, &size, FALSE, AF_INET, TCP_TABLE_OWNER_PID_CONNECTIONS, 0) == NO_ERROR)
        for (DWORD i = 0; i < t->dwNumEntries; i++)
            if (ntohs((u_short)t->table[i].dwLocalPort) == peer && ntohs((u_short)t->table[i].dwRemotePort) == listen_port)
                ours |= t->table[i].dwOwningPid == GetCurrentProcessId();
    free(t);
    return ours;
}

static SOCKET dial(const Proxy *p) {
    char port[8];
    struct addrinfo want = { 0 }, *list = NULL;
    want.ai_socktype = SOCK_STREAM;
    snprintf(port, sizeof port, "%u", p->port);
    if (getaddrinfo(p->host, port, &want, &list)) return INVALID_SOCKET;
    SOCKET s = INVALID_SOCKET;
    for (struct addrinfo *a = list; a && s == INVALID_SOCKET; a = a->ai_next) {
        s = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
        if (s != INVALID_SOCKET && connect(s, a->ai_addr, (int)a->ai_addrlen)) { closesocket(s); s = INVALID_SOCKET; }
    }
    freeaddrinfo(list);
    DWORD ms = 30000;
    if (s != INVALID_SOCKET) setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (char *)&ms, sizeof ms);
    return s;
}

/* The proxy looks names up itself, so sites are not revealed to the local DNS server. */
static int socks_connect(SOCKET s, const Proxy *p, const char *host, unsigned short port) {
    unsigned char b[600];
    int user = (int)strlen(p->user), pass = (int)strlen(p->pass), n = (int)strlen(host);
    b[0] = 5; b[1] = user ? 2 : 1; b[2] = 0; b[3] = 2;
    if (!send_all(s, (char *)b, 2 + b[1]) || !recv_all(s, b, 2) || b[0] != 5) return 0;
    if (b[1] == 2 && user) {
        int k = 0;
        b[k++] = 1; b[k++] = (unsigned char)user; memcpy(b + k, p->user, user); k += user;
        b[k++] = (unsigned char)pass; memcpy(b + k, p->pass, pass); k += pass;
        if (!send_all(s, (char *)b, k) || !recv_all(s, b, 2) || b[1]) return 0;
    } else if (b[1]) return 0;
    int k = 3;
    b[0] = 5; b[1] = 1; b[2] = 0;
    if (inet_pton(AF_INET, host, b + 4) == 1) { b[k] = 1; k += 5; }
    else if (inet_pton(AF_INET6, host, b + 4) == 1) { b[k] = 4; k += 17; }
    else if (n > 0 && n < 256) { b[k++] = 3; b[k++] = (unsigned char)n; memcpy(b + k, host, n); k += n; }
    else return 0;
    b[k++] = (unsigned char)(port >> 8); b[k++] = (unsigned char)port;
    if (!send_all(s, (char *)b, k) || !recv_all(s, b, 4) || b[1]) return 0;
    int rest = b[3] == 1 ? 6 : b[3] == 4 ? 18 : 0;
    if (b[3] == 3) { if (!recv_all(s, b, 1)) return 0; rest = b[0] + 2; }
    return rest && recv_all(s, b, rest);
}

static void base64(const char *in, char *out) {
    static const char set[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    size_t n = strlen(in);
    for (size_t i = 0; i < n; i += 3) {
        unsigned v = (unsigned char)in[i] << 16 | (i + 1 < n ? (unsigned char)in[i + 1] << 8 : 0) | (i + 2 < n ? (unsigned char)in[i + 2] : 0);
        *out++ = set[v >> 18]; *out++ = set[v >> 12 & 63];
        *out++ = i + 1 < n ? set[v >> 6 & 63] : '='; *out++ = i + 2 < n ? set[v & 63] : '=';
    }
    *out = 0;
}

static void pipe_both(SOCKET a, SOCKET b) {
    enum { SIZE = 65536 };
    char *buf = malloc(SIZE);
    int open_a = 1, open_b = 1;
    while (buf && (open_a || open_b)) {
        fd_set r;
        FD_ZERO(&r);
        if (open_a) FD_SET(a, &r);
        if (open_b) FD_SET(b, &r);
        if (select(0, &r, NULL, NULL, NULL) <= 0) break;
        if (open_a && FD_ISSET(a, &r)) {
            int n = recv(a, buf, SIZE, 0);
            if (n < 0 || (n > 0 && !send_all(b, buf, n))) break;
            if (!n) { open_a = 0; shutdown(b, SD_SEND); }
        }
        if (open_b && FD_ISSET(b, &r)) {
            int n = recv(b, buf, SIZE, 0);
            if (n < 0 || (n > 0 && !send_all(a, buf, n))) break;
            if (!n) { open_b = 0; shutdown(a, SD_SEND); }
        }
    }
    free(buf);
}

/* Splits "host:port", with brackets around IPv6 addresses. */
static int split(char *at, const char **host, unsigned short *port) {
    char *colon = strrchr(at, ':');
    if (colon && !strchr(colon, ']')) { *colon = 0; *port = (unsigned short)atoi(colon + 1); }
    size_t n = strlen(at);
    if (n > 1 && at[0] == '[' && at[n - 1] == ']') { at[n - 1] = 0; at++; }
    *host = at;
    return *at && *port;
}

static int forward(SOCKET client, char *head, int got, SOCKET *up) {
    Proxy p;
    AcquireSRWLockShared(&lock);
    p = proxy;
    ReleaseSRWLockShared(&lock);
    char *end = strstr(head, "\r\n\r\n"), *line = strstr(head, "\r\n");
    char *target = strchr(head, ' ');
    if (!end || !target || target > line) return 0;
    char *stop = strchr(target + 1, ' ');
    if (!stop || stop > line) return 0;
    int tunnel = !strncmp(head, "CONNECT ", 8);
    const char *body = end + 4;
    int body_len = got - (int)(body - head);
    *target++ = 0; *stop = 0; *line = 0; end[2] = 0;

    char authority[300];
    const char *path = "/", *host;
    unsigned short port = tunnel ? 443 : 80;
    const char *from = target;
    if (!tunnel) {
        if (strncmp(target, "http://", 7)) return 0;
        from += 7;
        const char *slash = strpbrk(from, "/?");
        if (slash) path = slash;
    }
    size_t n = tunnel || *path == 0 || path < from || path > from + strlen(from) ? strlen(from) : (size_t)(path - from);
    if (n >= sizeof authority) return 0;
    memcpy(authority, from, n); authority[n] = 0;
    if (!split(authority, &host, &port)) return 0;

    *up = dial(&p);
    if (*up == INVALID_SOCKET) return 0;
    if (p.mode == SOCKS_PROXY) {
        if (!socks_connect(*up, &p, host, port)) return 0;
        if (tunnel) {
            static const char ok[] = "HTTP/1.1 200 OK\r\n\r\n";
            return send_all(client, ok, sizeof ok - 1) && send_all(*up, body, body_len);
        }
    }
    char *out = malloc(HEAD_MAX + 2048);
    if (!out) return 0;
    int k = sprintf(out, "%s %s HTTP/1.1\r\n", head, p.mode == SOCKS_PROXY ? path : target);
    for (char *h = line + 2; *h; ) {
        char *next = strstr(h, "\r\n");
        if (!next) break;
        /* One request per connection, so the next one cannot go to the wrong site. */
        if (tunnel || (_strnicmp(h, "connection:", 11) && _strnicmp(h, "proxy-connection:", 17))) {
            memcpy(out + k, h, next + 2 - h); k += (int)(next + 2 - h);
        }
        h = next + 2;
    }
    if (!tunnel) k += sprintf(out + k, "Connection: close\r\n");
    if (p.mode == HTTP_PROXY && p.user[0]) {
        char pair[520], code[720];
        snprintf(pair, sizeof pair, "%s:%s", p.user, p.pass);
        base64(pair, code);
        k += sprintf(out + k, "Proxy-Authorization: Basic %s\r\n", code);
    }
    k += sprintf(out + k, "\r\n");
    int ok = send_all(*up, out, k) && send_all(*up, body, body_len);
    free(out);
    return ok;
}

static DWORD WINAPI serve(void *arg) {
    SOCKET client = (SOCKET)(UINT_PTR)arg, up = INVALID_SOCKET;
    char *head = malloc(HEAD_MAX);
    int got = 0;
    while (head && got < HEAD_MAX - 1) {
        int n = recv(client, head + got, HEAD_MAX - 1 - got, 0);
        if (n <= 0) { got = 0; break; }
        got += n; head[got] = 0;
        if (strstr(head, "\r\n\r\n")) break;
    }
    if (got && forward(client, head, got, &up)) pipe_both(client, up);
    else if (got) {
        static const char bad[] = "HTTP/1.1 599 Proxy failed\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
        send_all(client, bad, sizeof bad - 1);
        shutdown(client, SD_SEND);
    }
    free(head);
    if (up != INVALID_SOCKET) closesocket(up);
    closesocket(client);
    return 0;
}

static DWORD WINAPI accept_all(void *arg) {
    SOCKET s = (SOCKET)(UINT_PTR)arg;
    for (;;) {
        struct sockaddr_in who;
        int len = sizeof who;
        SOCKET c = accept(s, (struct sockaddr *)&who, &len);
        if (c == INVALID_SOCKET) { Sleep(50); continue; }
        HANDLE t = is_ours(ntohs(who.sin_port)) ? CreateThread(NULL, 131072, serve, (void *)(UINT_PTR)c, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL) : NULL;
        if (t) CloseHandle(t); else closesocket(c);
    }
}

/* Sets the proxy and returns the relay's port, or 0. Text is UTF-8 and NUL-terminated. */
unsigned snifang_relay(int mode, const char *host, unsigned port, const char *user, const char *pass) {
    if (!port || port > 65535 || !*host || strlen(host) > 255 || strlen(user) > 255 || strlen(pass) > 255) return 0;
    AcquireSRWLockExclusive(&lock);
    proxy.mode = mode; proxy.port = (unsigned short)port;
    strcpy(proxy.host, host); strcpy(proxy.user, user); strcpy(proxy.pass, pass);
    if (!listen_port) {
        WSADATA w;
        struct sockaddr_in a = { 0 };
        int len = sizeof a;
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        SOCKET s = WSAStartup(MAKEWORD(2, 2), &w) ? INVALID_SOCKET : socket(AF_INET, SOCK_STREAM, 0);
        if (s != INVALID_SOCKET && !bind(s, (struct sockaddr *)&a, sizeof a) && !listen(s, 128) && !getsockname(s, (struct sockaddr *)&a, &len)) {
            listen_port = ntohs(a.sin_port);
            HANDLE t = CreateThread(NULL, 0, accept_all, (void *)(UINT_PTR)s, 0, NULL);
            if (t) CloseHandle(t); else listen_port = 0;
        }
    }
    unsigned result = listen_port;
    ReleaseSRWLockExclusive(&lock);
    return result;
}
