/* The WinHTTP calls of src/net.blood, on top of the system's libcurl, with its certificates and its
   security updates. Each request is pulled by the thread that reads it. */
#include "base.h"
#include <curl/curl.h>
#include <dlfcn.h>
#include <pthread.h>
#include <stdatomic.h>
#include <strings.h>
#include <time.h>

enum { ENOUGH = 1 << 20, MOST_IDLE = 64, MOST_HEADERS = 128, SILENCE_MS = 30000 };
enum { IS_SESSION = 0x5e55, IS_PLACE, IS_REQUEST };

/* Loaded at run time, as distributions build libcurl with different version marks. */
#define CURL_CALLS(X) X(global_init) X(easy_init) X(easy_setopt) X(easy_getinfo) X(easy_cleanup) X(easy_pause) X(slist_append) X(slist_free_all) \
    X(multi_init) X(multi_setopt) X(multi_add_handle) X(multi_remove_handle) X(multi_perform) X(multi_poll) X(multi_info_read) X(multi_cleanup)
#define DECLARE(name) static __typeof__(&curl_##name) c_##name;
CURL_CALLS(DECLARE)
/* The checks in curl's headers turn these into macros. */
#undef curl_easy_setopt
#undef curl_easy_getinfo
#undef curl_multi_setopt

typedef struct Line { CURLM *m; char origin[300]; struct Line *next; } Line;
typedef struct { int kind; atomic_int users; unsigned access; char proxy[300], agent[300]; int connect_ms; pthread_mutex_t lock; Line *idle; int idle_count; } Session;
typedef struct { int kind; Session *s; char host[260]; unsigned port; } Place;
typedef struct {
    int kind;
    Session *s;
    CURL *e;
    Line *line;
    struct curl_slist *lines;
    char *names[MOST_HEADERS], *values[MOST_HEADERS];
    int count, status, ready, done;
    CURLcode result;
    char *buf;
    size_t have, at, cap, heard;
    int paused;
} Request;

static pthread_once_t once = PTHREAD_ONCE_INIT;
static int loaded;

static void load(void) {
    void *lib = NULL;
    static const char *const names[] = { "libcurl.so.4", "libcurl-gnutls.so.4", "libcurl.so" };
    for (size_t i = 0; !lib && i < sizeof names / sizeof *names; i++) lib = dlopen(names[i], RTLD_NOW | RTLD_LOCAL);
    if (!lib) { fputs("snifang: libcurl was not found. Please install libcurl4, or libcurl on Fedora and curl on Arch.\n", stderr); return; }
    int ok = 1;
#define FIND(name) ok = (c_##name = (__typeof__(c_##name))dlsym(lib, "curl_" #name)) != NULL && ok;
    CURL_CALLS(FIND)
    loaded = ok && !c_global_init(CURL_GLOBAL_DEFAULT);
}

static long long ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000ll + t.tv_nsec / 1000000;
}

static void drop_session(Session *s) {
    if (atomic_fetch_sub(&s->users, 1) != 1) return;
    for (Line *l = s->idle, *next; l; l = next) { next = l->next; c_multi_cleanup(l->m); free(l); }
    pthread_mutex_destroy(&s->lock);
    free(s);
}

uint64_t WinHttpOpen(const uint16_t *agent, uint32_t access, const uint16_t *proxy, uint64_t bypass, uint32_t flags) {
    (void)bypass; (void)flags;
    pthread_once(&once, load);
    Session *s = loaded ? calloc(1, sizeof *s) : NULL;
    if (!s) return 0;
    s->kind = IS_SESSION; s->access = access; s->connect_ms = 30000;
    atomic_init(&s->users, 1);
    pthread_mutex_init(&s->lock, NULL);
    if (!narrow(agent, s->agent, sizeof s->agent) || (proxy && !narrow(proxy, s->proxy, sizeof s->proxy))) { drop_session(s); return 0; }
    return (uint64_t)(uintptr_t)s;
}

int32_t WinHttpSetTimeouts(uint64_t h, int32_t resolve, int32_t connect, int32_t send, int32_t receive) {
    (void)send; (void)receive;
    Session *s = (Session *)(uintptr_t)h;
    if (!s || s->kind != IS_SESSION) return 0;
    s->connect_ms = resolve + connect;
    return 1;
}

/* Redirects and cookies, the two that are ever switched off, are never on here. */
int32_t WinHttpSetOption(uint64_t h, uint32_t option, uint32_t *value, uint32_t len) {
    (void)value; (void)len;
    return h && (option == 88 || option == 63);
}

uint64_t WinHttpConnect(uint64_t h, const uint16_t *host, uint16_t port, uint32_t reserved) {
    (void)reserved;
    Session *s = (Session *)(uintptr_t)h;
    Place *p = s && s->kind == IS_SESSION ? calloc(1, sizeof *p) : NULL;
    if (!p) return 0;
    p->kind = IS_PLACE; p->s = s; p->port = port;
    if (!narrow(host, p->host, sizeof p->host)) { free(p); return 0; }
    atomic_fetch_add(&s->users, 1);
    return (uint64_t)(uintptr_t)p;
}

static void forget_headers(Request *r) {
    for (int i = 0; i < r->count; i++) { free(r->names[i]); free(r->values[i]); }
    r->count = 0;
}

static size_t on_header(char *p, size_t one, size_t n, void *at) {
    Request *r = at;
    size_t len = one * n, end = len;
    r->heard += len;
    if (r->ready) return len; /* these come after the file */
    while (end && (p[end - 1] == '\r' || p[end - 1] == '\n')) end--;
    if (end > 5 && !strncasecmp(p, "HTTP/", 5)) {
        forget_headers(r);
        r->status = 0;
        char *space = memchr(p, ' ', end);
        for (size_t i = space ? (size_t)(space - p) + 1 : end; i < end && p[i] >= '0' && p[i] <= '9' && r->status < 1000; i++) r->status = r->status * 10 + p[i] - '0';
    } else if (!end) r->ready = r->status >= 200;
    else {
        char *colon = memchr(p, ':', end);
        if (colon && r->count < MOST_HEADERS) {
            size_t from = (size_t)(colon - p) + 1;
            while (from < end && (p[from] == ' ' || p[from] == '\t')) from++;
            char *name = strndup(p, (size_t)(colon - p)), *value = strndup(p + from, end - from);
            if (!name || !value) { free(name); free(value); return 0; }
            r->names[r->count] = name; r->values[r->count++] = value;
        }
    }
    return len;
}

static size_t on_body(char *p, size_t one, size_t n, void *at) {
    Request *r = at;
    size_t len = one * n;
    if (r->have - r->at >= ENOUGH) { r->paused = 1; return CURL_WRITEFUNC_PAUSE; }
    if (r->at) { memmove(r->buf, r->buf + r->at, r->have - r->at); r->have -= r->at; r->at = 0; }
    if (r->have + len > r->cap) {
        size_t cap = r->have + len + 65536;
        char *more = realloc(r->buf, cap);
        if (!more) return 0;
        r->buf = more; r->cap = cap;
    }
    memcpy(r->buf + r->have, p, len);
    r->have += len; r->heard += len;
    return len;
}

uint64_t WinHttpOpenRequest(uint64_t h, const uint16_t *verb, const uint16_t *path, uint64_t version, uint64_t referrer, uint64_t accept, uint32_t flags) {
    (void)verb; (void)version; (void)referrer; (void)accept;
    Place *p = (Place *)(uintptr_t)h;
    if (!p || p->kind != IS_PLACE) return 0;
    size_t units = 0;
    while (path[units]) units++;
    size_t room = units * 3 + 400;
    char *url = malloc(room);
    Request *r = calloc(1, sizeof *r);
    int secure = (flags & 0x800000) != 0;
    if (r) { r->e = c_easy_init(); r->kind = IS_REQUEST; }
    if (!url || !r || !r->e) { if (r && r->e) c_easy_cleanup(r->e); free(r); free(url); return 0; }
    char origin[300];
    int n = snprintf(origin, sizeof origin, "%s://%s:%u", secure ? "https" : "http", p->host, p->port);
    /* The usual port is left out, as it also ends up in the Host header. */
    if (p->port == (secure ? 443 : 80)) n = snprintf(url, room, "%s://%s", secure ? "https" : "http", p->host);
    else n = snprintf(url, room, "%s", origin);
    narrow(path, url + n, room - (size_t)n);
    Session *s = r->s = p->s;
    atomic_fetch_add(&s->users, 1);
    CURL *e = r->e;
    c_easy_setopt(e, CURLOPT_URL, url);
    free(url);
    c_easy_setopt(e, CURLOPT_PROTOCOLS, (long)(CURLPROTO_HTTP | CURLPROTO_HTTPS));
    c_easy_setopt(e, CURLOPT_PATH_AS_IS, 1L);
    c_easy_setopt(e, CURLOPT_NOSIGNAL, 1L);
    c_easy_setopt(e, CURLOPT_HTTP_VERSION, (long)CURL_HTTP_VERSION_1_1);
    c_easy_setopt(e, CURLOPT_USERAGENT, s->agent);
    c_easy_setopt(e, CURLOPT_CONNECTTIMEOUT_MS, (long)s->connect_ms);
    c_easy_setopt(e, CURLOPT_BUFFERSIZE, 262144L);
    c_easy_setopt(e, CURLOPT_SUPPRESS_CONNECT_HEADERS, 1L);
    c_easy_setopt(e, CURLOPT_HTTP_CONTENT_DECODING, 0L);
    c_easy_setopt(e, CURLOPT_TCP_KEEPALIVE, 1L);
    c_easy_setopt(e, CURLOPT_HEADERFUNCTION, on_header);
    c_easy_setopt(e, CURLOPT_HEADERDATA, r);
    c_easy_setopt(e, CURLOPT_WRITEFUNCTION, on_body);
    c_easy_setopt(e, CURLOPT_WRITEDATA, r);
    if (s->access == 1) c_easy_setopt(e, CURLOPT_PROXY, "");
    if (s->access == 3) { c_easy_setopt(e, CURLOPT_PROXY, s->proxy); c_easy_setopt(e, CURLOPT_NOPROXY, ""); }
    /* A connection that already leads there saves the time to make a new one. */
    pthread_mutex_lock(&s->lock);
    for (Line **l = &s->idle; *l; l = &(*l)->next)
        if (!strcmp((*l)->origin, origin)) { r->line = *l; *l = r->line->next; s->idle_count--; break; }
    pthread_mutex_unlock(&s->lock);
    if (!r->line && (r->line = calloc(1, sizeof *r->line))) {
        strcpy(r->line->origin, origin);
        r->line->m = c_multi_init();
        if (r->line->m) c_multi_setopt(r->line->m, CURLMOPT_MAXCONNECTS, 2L);
    }
    if (!r->line || !r->line->m) { free(r->line); c_easy_cleanup(e); free(r); drop_session(s); return 0; }
    return (uint64_t)(uintptr_t)r;
}

int32_t WinHttpSendRequest(uint64_t h, const uint16_t *headers, uint32_t len, uint64_t body, uint32_t body_len, uint32_t total, uint64_t ctx) {
    (void)len; (void)body; (void)body_len; (void)total; (void)ctx;
    Request *r = (Request *)(uintptr_t)h;
    if (!r || r->kind != IS_REQUEST) return 0;
    size_t units = 0;
    while (headers[units]) units++;
    char *text = malloc(units * 3 + 1);
    if (!text) return 0;
    narrow(headers, text, units * 3 + 1);
    for (char *at = text, *next; *at; at = next) {
        char *end = strstr(at, "\r\n");
        next = end ? end + 2 : at + strlen(at);
        if (end) *end = 0;
        char *colon = strchr(at, ':');
        if (!colon) continue;
        /* curl takes "Name:" as a wish to leave the header out, and "Name;" as an empty one. */
        if (!colon[1 + strspn(colon + 1, " \t")]) strcpy(colon, ";");
        struct curl_slist *more = c_slist_append(r->lines, at);
        if (!more) { free(text); return 0; }
        r->lines = more;
    }
    free(text);
    if (r->lines) c_easy_setopt(r->e, CURLOPT_HTTPHEADER, r->lines);
    return c_multi_add_handle(r->line->m, r->e) == CURLM_OK;
}

/* Lets the transfer go on until there is something to read, or the headers are complete. */
static void pump(Request *r, int for_headers) {
    long long since = ms();
    size_t heard = r->heard;
    while (!r->done && !(for_headers ? r->ready : r->have > r->at)) {
        int running = 0, left = 0;
        if (r->paused) { r->paused = 0; c_easy_pause(r->e, CURLPAUSE_CONT); continue; }
        if (c_multi_perform(r->line->m, &running) != CURLM_OK) { r->done = 1; r->result = CURLE_RECV_ERROR; break; }
        for (CURLMsg *m; (m = c_multi_info_read(r->line->m, &left));) if (m->msg == CURLMSG_DONE) { r->done = 1; r->result = m->data.result; }
        if (r->done || (for_headers ? r->ready : r->have > r->at)) break;
        if (r->heard != heard) { heard = r->heard; since = ms(); }
        else {
            /* Connecting has a limit of its own, so only silence after that counts. */
            long limit = SILENCE_MS + (r->heard ? 0 : r->s->connect_ms);
            if (ms() - since > limit) { r->done = 1; r->result = CURLE_OPERATION_TIMEDOUT; break; }
        }
        c_multi_poll(r->line->m, NULL, 0, 250, NULL);
    }
}

int32_t WinHttpReceiveResponse(uint64_t h, uint64_t reserved) {
    (void)reserved;
    Request *r = (Request *)(uintptr_t)h;
    if (!r || r->kind != IS_REQUEST) return 0;
    pump(r, 1);
    if (r->ready) return 1;
    long code = 0;
    /* The proxy refused to connect, or our own relay could not reach it. Its answer tells more. */
    c_easy_getinfo(r->e, CURLINFO_HTTP_CONNECTCODE, &code);
    if (code < 300) return 0;
    forget_headers(r);
    r->status = (int)code;
    r->result = CURLE_OK;
    return 1;
}

static size_t widen(const char *in, uint16_t *out, size_t cap) {
    size_t n = 0;
    int proper = 1;
    for (const unsigned char *p = (const unsigned char *)in; *p && proper;) {
        int more = *p < 0x80 ? 0 : *p >= 0xC2 && *p < 0xE0 ? 1 : *p >= 0xE0 && *p < 0xF0 ? 2 : *p >= 0xF0 && *p < 0xF5 ? 3 : -1;
        proper = more >= 0;
        for (p++; proper && more > 0; more--) proper = (*p++ & 0xC0) == 0x80;
    }
    for (const unsigned char *p = (const unsigned char *)in; *p;) {
        uint32_t c = *p++;
        /* Text that is not UTF-8 is most likely Latin-1, where each byte is a character. */
        if (proper && c >= 0x80) {
            int more = c < 0xE0 ? 1 : c < 0xF0 ? 2 : 3;
            c &= 0x3F >> more;
            while (more--) c = c << 6 | (*p++ & 0x3F);
        }
        if (n + 2 > cap) return (size_t)-1;
        if (c >= 0x10000) { out[n++] = (uint16_t)(0xD800 + ((c - 0x10000) >> 10)); out[n++] = (uint16_t)(0xDC00 + ((c - 0x10000) & 0x3FF)); }
        else out[n++] = (uint16_t)c;
    }
    return n;
}

int32_t WinHttpQueryHeaders(uint64_t h, uint32_t level, uint64_t name, uint16_t *out, uint32_t *len, uint64_t index) {
    (void)name; (void)index;
    Request *r = (Request *)(uintptr_t)h;
    static const struct { uint32_t level; const char *name; } known[] = {
        { 1, "Content-Type" }, { 5, "Content-Length" }, { 11, "Last-Modified" }, { 33, "Location" }, { 36, "Retry-After" },
        { 47, "Content-Disposition" }, { 53, "Content-Range" }, { 54, "ETag" },
    };
    char number[16];
    const char *value = NULL;
    if (!r || r->kind != IS_REQUEST) return 0;
    if (level == 19) { snprintf(number, sizeof number, "%d", r->status); value = number; }
    for (size_t k = 0; k < sizeof known / sizeof *known; k++) {
        if (known[k].level != level) continue;
        for (int i = 0; i < r->count && !value; i++) if (!strcasecmp(r->names[i], known[k].name)) value = r->values[i];
    }
    if (!value) return 0;
    size_t n = widen(value, out, *len / 2);
    if (n == (size_t)-1) return 0;
    *len = (uint32_t)(n * 2);
    return 1;
}

int32_t WinHttpReadData(uint64_t h, unsigned char *buf, uint32_t want, uint32_t *got) {
    Request *r = (Request *)(uintptr_t)h;
    *got = 0;
    if (!r || r->kind != IS_REQUEST) return 0;
    if (!want) return 1;
    if (r->have == r->at) pump(r, 0);
    size_t n = r->have - r->at;
    if (!n) return r->result == CURLE_OK;
    if (n > want) n = want;
    memcpy(buf, r->buf + r->at, n);
    r->at += n;
    *got = (uint32_t)n;
    return 1;
}

int32_t WinHttpCloseHandle(uint64_t h) {
    int *kind = (int *)(uintptr_t)h;
    if (!kind) return 0;
    if (*kind == IS_SESSION) { drop_session((Session *)kind); return 1; }
    if (*kind == IS_PLACE) {
        Place *p = (Place *)kind;
        drop_session(p->s);
        free(p);
        return 1;
    }
    if (*kind != IS_REQUEST) return 0;
    Request *r = (Request *)kind;
    Session *s = r->s;
    int clean = r->done && r->result == CURLE_OK;
    c_multi_remove_handle(r->line->m, r->e);
    c_easy_cleanup(r->e);
    c_slist_free_all(r->lines);
    forget_headers(r);
    pthread_mutex_lock(&s->lock);
    int keep = clean && s->idle_count < MOST_IDLE;
    if (keep) { r->line->next = s->idle; s->idle = r->line; s->idle_count++; }
    pthread_mutex_unlock(&s->lock);
    if (!keep) { c_multi_cleanup(r->line->m); free(r->line); }
    free(r->buf);
    free(r);
    drop_session(s);
    return 1;
}
