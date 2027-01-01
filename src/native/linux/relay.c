/* Passes connections on through the proxy the user chose, so that an HTTP proxy with a password and a
   SOCKS5 proxy look the same to the rest of the program. Listens on the loopback address and accepts
   only this program's own connections. The same as src/native/relay_win.c, for Linux. */
#include "base.h"
#include <arpa/inet.h>
#include <dirent.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

enum { HTTP_PROXY = 1, SOCKS_PROXY = 2, HEAD_MAX = 65536 };

typedef struct { int mode; unsigned short port; char host[256], user[256], pass[256]; } Proxy;

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static Proxy proxy;
static unsigned short listen_port;

static int send_all(int s, const char *p, int n) {
    while (n > 0) { int k = (int)send(s, p, (size_t)n, MSG_NOSIGNAL); if (k <= 0) return 0; p += k; n -= k; }
    return 1;
}
static int recv_all(int s, unsigned char *p, int n) {
    while (n > 0) { int k = (int)recv(s, p, (size_t)n, 0); if (k <= 0) return 0; p += k; n -= k; }
    return 1;
}

/* Finds the socket at the other end, and then looks for it among our own open files. */
static int is_ours(unsigned short peer) {
    char line[512], want[64] = "", found[64], path[300];
    FILE *f = fopen("/proc/net/tcp", "re");
    while (f && !*want && fgets(line, sizeof line, f)) {
        unsigned local, remote;
        unsigned long inode;
        if (sscanf(line, " %*d: %*8x:%4x %*8x:%4x %*x %*s %*s %*s %*s %*s %lu", &local, &remote, &inode) == 3 && local == peer && remote == listen_port)
            snprintf(want, sizeof want, "socket:[%lu]", inode);
    }
    if (f) fclose(f);
    DIR *d = *want ? opendir("/proc/self/fd") : NULL;
    int ours = 0;
    for (struct dirent *e; d && !ours && (e = readdir(d));) {
        snprintf(path, sizeof path, "/proc/self/fd/%s", e->d_name);
        ssize_t n = readlink(path, found, sizeof found - 1);
        if (n > 0) { found[n] = 0; ours = !strcmp(found, want); }
    }
    if (d) closedir(d);
    return ours;
}

static int dial(const Proxy *p) {
    char port[8];
    struct addrinfo want = { 0 }, *list = NULL;
    want.ai_socktype = SOCK_STREAM;
    snprintf(port, sizeof port, "%u", p->port);
    if (getaddrinfo(p->host, port, &want, &list)) return -1;
    int s = -1;
    for (struct addrinfo *a = list; a && s == -1; a = a->ai_next) {
        s = socket(a->ai_family, a->ai_socktype | SOCK_CLOEXEC, a->ai_protocol);
        if (s != -1 && connect(s, a->ai_addr, a->ai_addrlen)) { close(s); s = -1; }
    }
    freeaddrinfo(list);
    struct timeval wait = { .tv_sec = 30 };
    if (s != -1) setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &wait, sizeof wait);
    return s;
}

/* The proxy looks names up itself, so sites are not revealed to the local DNS server. */
static int socks_connect(int s, const Proxy *p, const char *host, unsigned short port) {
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

static void pipe_both(int a, int b) {
    enum { SIZE = 65536 };
    char *buf = malloc(SIZE);
    int open_a = 1, open_b = 1;
    while (buf && (open_a || open_b)) {
        /* An entry with a negative number is skipped. */
        struct pollfd p[2] = { { open_a ? a : -1, POLLIN, 0 }, { open_b ? b : -1, POLLIN, 0 } };
        if (poll(p, 2, -1) <= 0) break;
        if (p[0].revents) {
            ssize_t n = recv(a, buf, SIZE, 0);
            if (n < 0 || (n > 0 && !send_all(b, buf, (int)n))) break;
            if (!n) { open_a = 0; shutdown(b, SHUT_WR); }
        }
        if (p[1].revents) {
            ssize_t n = recv(b, buf, SIZE, 0);
            if (n < 0 || (n > 0 && !send_all(a, buf, (int)n))) break;
            if (!n) { open_b = 0; shutdown(a, SHUT_WR); }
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

static int forward(int client, char *head, int got, int *up) {
    Proxy p;
    pthread_mutex_lock(&lock);
    p = proxy;
    pthread_mutex_unlock(&lock);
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
    if (*up == -1) return 0;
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
        if (tunnel || (strncasecmp(h, "connection:", 11) && strncasecmp(h, "proxy-connection:", 17))) {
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

static void *serve(void *arg) {
    int client = (int)(intptr_t)arg, up = -1;
    char *head = malloc(HEAD_MAX);
    int got = 0;
    while (head && got < HEAD_MAX - 1) {
        int n = (int)recv(client, head + got, (size_t)(HEAD_MAX - 1 - got), 0);
        if (n <= 0) { got = 0; break; }
        got += n; head[got] = 0;
        if (strstr(head, "\r\n\r\n")) break;
    }
    if (got && forward(client, head, got, &up)) pipe_both(client, up);
    else if (got) {
        static const char bad[] = "HTTP/1.1 599 Proxy failed\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
        send_all(client, bad, sizeof bad - 1);
        shutdown(client, SHUT_WR);
    }
    free(head);
    if (up != -1) close(up);
    close(client);
    return NULL;
}

/* Small stacks, as there may be hundreds. */
static int begin(void *(*run)(void *), int s) {
    pthread_t t;
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setstacksize(&a, 131072);
    pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    int ok = !pthread_create(&t, &a, run, (void *)(intptr_t)s);
    pthread_attr_destroy(&a);
    return ok;
}

static void *accept_all(void *arg) {
    int s = (int)(intptr_t)arg;
    for (;;) {
        struct sockaddr_in who;
        socklen_t len = sizeof who;
        int c = accept4(s, (struct sockaddr *)&who, &len, SOCK_CLOEXEC);
        if (c == -1) { usleep(50000); continue; }
        if (!is_ours(ntohs(who.sin_port)) || !begin(serve, c)) close(c);
    }
}

/* Sets the proxy and returns the relay's port, or 0. Text is UTF-8 and NUL-terminated. */
unsigned snifang_relay(int mode, const char *host, unsigned port, const char *user, const char *pass) {
    if (!port || port > 65535 || !*host || strlen(host) > 255 || strlen(user) > 255 || strlen(pass) > 255) return 0;
    pthread_mutex_lock(&lock);
    proxy.mode = mode; proxy.port = (unsigned short)port;
    strcpy(proxy.host, host); strcpy(proxy.user, user); strcpy(proxy.pass, pass);
    if (!listen_port) {
        struct sockaddr_in a = { 0 };
        socklen_t len = sizeof a;
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        int s = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (s != -1 && !bind(s, (struct sockaddr *)&a, sizeof a) && !listen(s, 128) && !getsockname(s, (struct sockaddr *)&a, &len)) {
            listen_port = ntohs(a.sin_port);
            if (!begin(accept_all, s)) listen_port = 0;
        }
    }
    unsigned result = listen_port;
    pthread_mutex_unlock(&lock);
    return result;
}
