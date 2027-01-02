#include "base.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/random.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define PATH_CHAR char
#define OPEN(path, mode) fopen(path, mode "e")
#include "../unmask.h"

/* Linux leaves gaps in files by itself, and has no mark for downloaded ones: they cannot be run
   before the user allows it. */
int snifang_mark_sparse(const uint16_t *path) { (void)path; return 1; }
int snifang_mark_downloaded(const uint16_t *stream) { (void)stream; return 1; }
int snifang_register(const uint16_t *key, const uint16_t *value) { (void)key; (void)value; return 0; }
int snifang_front(void) { return 1; }

int snifang_unmask(const uint16_t *from, const uint16_t *to) {
    char a[PATHS], b[PATHS];
    return narrow(from, a, sizeof a) && narrow(to, b, sizeof b) ? unmask(a, b) : -1;
}

/* Runs before anything else. Connections mostly wait, so they need more threads than there are
   processors, and more open files than the usual 1024. */
int snifang_prepare(void) {
    struct rlimit r;
    setenv("BLOOD_THREADS", "700", 1);
    if (!getrlimit(RLIMIT_NOFILE, &r) && r.rlim_cur < 16384) {
        r.rlim_cur = r.rlim_max == RLIM_INFINITY || r.rlim_max > 16384 ? 16384 : r.rlim_max;
        setrlimit(RLIMIT_NOFILE, &r);
    }
    /* Without this, GNOME shows windows without a title bar, as Blood leaves drawing one to the
       desktop. Through X11 every desktop draws it. */
    if (getenv("DISPLAY") && *getenv("DISPLAY") && getenv("WAYLAND_DISPLAY") && !getenv("SNIFANG_WAYLAND")) {
        setenv("SNIFANG_WAYLAND_DISPLAY", getenv("WAYLAND_DISPLAY"), 1);
        unsetenv("WAYLAND_DISPLAY");
    }
    return 1;
}

int snifang_make_parents(const char *path) {
    char part[PATHS];
    if (strlen(path) >= sizeof part) return 0;
    strcpy(part, path);
    for (char *p = part + 1; *p; p++) {
        if (*p != '/') continue;
        *p = 0;
        if (mkdir(part, 0755) && errno != EEXIST) return 0;
        *p = '/';
    }
    return 1;
}

static int holds(const char *path, const unsigned char *data, size_t size) {
    unsigned char part[65536];
    struct stat s;
    FILE *f = fopen(path, "rbe");
    if (!f) return 0;
    int same = !fstat(fileno(f), &s) && (size_t)s.st_size == size;
    for (size_t at = 0, n; same && at < size; at += n) {
        n = fread(part, 1, sizeof part, f);
        same = n && n <= size - at && !memcmp(part, data + at, n);
    }
    fclose(f);
    return same;
}

/* Puts a file at `path`, unless the same one is there. A program that runs from it is not disturbed. */
int snifang_put(const char *path, const void *data, size_t size, unsigned mode) {
    char fresh[PATHS];
    if (holds(path, data, size)) return chmod(path, mode) == 0;
    if (snprintf(fresh, sizeof fresh, "%s.%d.new", path, (int)getpid()) >= (int)sizeof fresh || !snifang_make_parents(path)) return 0;
    int fd = open(fresh, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC | O_NOFOLLOW, mode);
    if (fd < 0) return 0;
    const char *p = data;
    size_t left = size;
    while (left) {
        ssize_t n = write(fd, p, left);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        p += n; left -= (size_t)n;
    }
    int ok = !left && !fchmod(fd, mode);
    ok = !close(fd) && ok && !rename(fresh, path);
    if (!ok) unlink(fresh);
    return ok;
}

/* ChaCha20-Poly1305, as in RFC 8439. */
static uint32_t rd(const unsigned char *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static void wr(unsigned char *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (unsigned char)(v >> 8 * i); }

static void chacha(const unsigned char key[32], uint32_t count, const unsigned char nonce[12], unsigned char out[64]) {
    uint32_t s[16] = { 0x61707865, 0x3320646e, 0x79622d32, 0x6b206574 }, x[16];
    for (int i = 0; i < 8; i++) s[4 + i] = rd(key + 4 * i);
    s[12] = count;
    for (int i = 0; i < 3; i++) s[13 + i] = rd(nonce + 4 * i);
    memcpy(x, s, sizeof x);
#define ROT(v, n) ((v) << (n) | (v) >> (32 - (n)))
#define Q(a, b, c, d) x[a] += x[b]; x[d] = ROT(x[d] ^ x[a], 16); x[c] += x[d]; x[b] = ROT(x[b] ^ x[c], 12); \
                      x[a] += x[b]; x[d] = ROT(x[d] ^ x[a], 8); x[c] += x[d]; x[b] = ROT(x[b] ^ x[c], 7);
    for (int i = 0; i < 10; i++) {
        Q(0, 4, 8, 12) Q(1, 5, 9, 13) Q(2, 6, 10, 14) Q(3, 7, 11, 15)
        Q(0, 5, 10, 15) Q(1, 6, 11, 12) Q(2, 7, 8, 13) Q(3, 4, 9, 14)
    }
    for (int i = 0; i < 16; i++) wr(out + 4 * i, x[i] + s[i]);
}

static void poly(const unsigned char key[32], const unsigned char *in, size_t len, unsigned char tag[16]) {
    uint32_t r[5], h[5] = { 0 };
    r[0] = rd(key) & 0x3ffffff; r[1] = rd(key + 3) >> 2 & 0x3ffff03; r[2] = rd(key + 6) >> 4 & 0x3ffc0ff;
    r[3] = rd(key + 9) >> 6 & 0x3f03fff; r[4] = rd(key + 12) >> 8 & 0x00fffff;
    while (len) {
        unsigned char b[17] = { 0 };
        size_t n = len < 16 ? len : 16;
        memcpy(b, in, n); b[n] = 1; in += n; len -= n;
        h[0] += rd(b) & 0x3ffffff; h[1] += rd(b + 3) >> 2 & 0x3ffffff; h[2] += rd(b + 6) >> 4 & 0x3ffffff;
        h[3] += rd(b + 9) >> 6 & 0x3ffffff; h[4] += rd(b + 12) >> 8 | (uint32_t)b[16] << 24;
        uint64_t d[5], carry = 0;
        for (int i = 0; i < 5; i++) {
            d[i] = 0;
            for (int j = 0; j < 5; j++) d[i] += (uint64_t)h[j] * (i >= j ? r[i - j] : 5 * r[5 + i - j]);
        }
        for (int i = 0; i < 5; i++) { d[i] += carry; h[i] = (uint32_t)d[i] & 0x3ffffff; carry = d[i] >> 26; }
        h[0] += (uint32_t)carry * 5;
        h[1] += h[0] >> 26; h[0] &= 0x3ffffff;
    }
    uint32_t carry = 0, g[5];
    for (int k = 0; k < 2; k++) for (int i = 0; i < 5; i++) { h[i] += carry; carry = h[i] >> 26; h[i] &= 0x3ffffff; if (i == 4) { h[0] += carry * 5; carry = 0; } }
    h[1] += h[0] >> 26; h[0] &= 0x3ffffff;
    carry = 5;
    for (int i = 0; i < 5; i++) { g[i] = h[i] + carry; carry = g[i] >> 26; g[i] &= 0x3ffffff; }
    uint32_t pick = 0u - carry; /* all ones when h is not below the prime */
    for (int i = 0; i < 5; i++) h[i] = (h[i] & ~pick) | (g[i] & pick);
    uint32_t w[4] = { h[0] | h[1] << 26, h[1] >> 6 | h[2] << 20, h[2] >> 12 | h[3] << 14, h[3] >> 18 | h[4] << 8 };
    uint64_t sum = 0;
    for (int i = 0; i < 4; i++) { sum += (uint64_t)w[i] + rd(key + 16 + 4 * i); wr(tag + 4 * i, (uint32_t)sum); sum >>= 32; }
}

static void stream(const unsigned char key[32], const unsigned char nonce[12], const unsigned char *in, size_t len, unsigned char *out) {
    unsigned char block[64];
    for (size_t at = 0; at < len; at++) {
        if (at % 64 == 0) chacha(key, (uint32_t)(at / 64) + 1, nonce, block);
        out[at] = in[at] ^ block[at % 64];
    }
    explicit_bzero(block, sizeof block);
}

static int tag_of(const unsigned char key[32], const unsigned char nonce[12], const unsigned char *text, size_t len, unsigned char tag[16]) {
    unsigned char one[64];
    size_t padded = (len + 15) / 16 * 16;
    unsigned char *all = calloc(padded + 16, 1);
    if (!all) return 0;
    memcpy(all, text, len);
    for (int i = 0; i < 8; i++) all[padded + 8 + i] = (unsigned char)((uint64_t)len >> 8 * i);
    chacha(key, 0, nonce, one);
    poly(one, all, padded + 16, tag);
    explicit_bzero(one, sizeof one);
    free(all);
    return 1;
}

/* The key is made once, in a file that only this user can read. */
static int own_key(unsigned char key[32]) {
    char path[PATHS], fresh[PATHS + 16];
    if (!app_folder(path, sizeof path - 8)) return 0;
    strcat(path, "/key");
    for (int i = 0; i < 2; i++) {
        int fd = open(path, O_RDONLY | O_CLOEXEC);
        if (fd >= 0) {
            ssize_t n = read(fd, key, 32);
            close(fd);
            return n == 32;
        }
        if (errno != ENOENT || getrandom(key, 32, 0) != 32 || !snifang_make_parents(path)) return 0;
        snprintf(fresh, sizeof fresh, "%s.%d", path, (int)gettid());
        fd = open(fresh, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
        if (fd < 0) return 0;
        int ok = write(fd, key, 32) == 32 && !fsync(fd);
        ok = !close(fd) && ok;
        /* Another copy of the program may be quicker. Then its key counts, and is read above. */
        if (ok) ok = !link(fresh, path) || errno == EEXIST;
        unlink(fresh);
        if (!ok) return 0;
    }
    return 0;
}

/* Encrypts (open = 0) or decrypts (open = 1) with this user's key. Returns the length, or 0. */
unsigned snifang_seal(const unsigned char *in, unsigned len, unsigned char *out, unsigned cap, int open) {
    unsigned char key[32], tag[16];
    unsigned n = 0;
    if (!own_key(key)) return 0;
    if (!open && len <= cap && cap - len >= 28) {
        if (getrandom(out, 12, 0) == 12) {
            stream(key, out, in, len, out + 12);
            if (tag_of(key, out, out + 12, len, out + 12 + len)) n = len + 28;
        }
    } else if (open && len >= 28 && len - 28 <= cap && tag_of(key, in, in + 12, len - 28, tag)) {
        unsigned char differs = 0;
        for (int i = 0; i < 16; i++) differs |= tag[i] ^ in[len - 16 + (unsigned)i];
        if (!differs) { stream(key, in, in + 12, len - 28, out); n = len - 28; }
    }
    explicit_bzero(key, sizeof key);
    return n;
}

/* Puts a new program in place and lets it be run. One that is there already is kept as `old`. */
int snifang_swap(const uint16_t *exe, const uint16_t *fresh, const uint16_t *old) {
    char a[PATHS], b[PATHS], c[PATHS];
    if (!narrow(exe, a, sizeof a) || !narrow(fresh, b, sizeof b) || !narrow(old, c, sizeof c)) return 0;
    if (chmod(b, 0755) || (rename(a, c) && errno != ENOENT)) return 0;
    if (!rename(b, a)) return 1;
    rename(c, a);
    return 0;
}

static int erase(const char *path) {
    struct stat s;
    if (lstat(path, &s)) return errno == ENOENT;
    if (!S_ISDIR(s.st_mode)) return !unlink(path);
    DIR *d = opendir(path);
    if (!d) return 0;
    int ok = 1;
    for (struct dirent *e; (e = readdir(d));) {
        char inside[PATHS];
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        ok = snprintf(inside, sizeof inside, "%s/%s", path, e->d_name) < (int)sizeof inside && erase(inside) && ok;
    }
    closedir(d);
    return ok && !rmdir(path);
}

/* Moves a file or folder to the trash, as the freedesktop.org rules say. */
int snifang_recycle(const uint16_t *name) {
    char path[PATHS], bin[PATHS], to[PATHS + 300], info[PATHS + 300], when[32];
    struct stat s;
    if (!narrow(name, path, sizeof path) || *path != '/') return 0;
    if (lstat(path, &s)) return errno == ENOENT; /* already gone */
    /* Files of tests must not end up in the real trash. */
    if (testing()) return erase(path);
    if (!xdg("XDG_DATA_HOME", ".local/share", bin, sizeof bin - 16)) return 0;
    strcat(bin, "/Trash");
    const char *last = strrchr(path, '/') + 1;
    snprintf(info, sizeof info, "%s/info/x", bin);
    snprintf(to, sizeof to, "%s/files/x", bin);
    if (!snifang_make_parents(info) || !snifang_make_parents(to)) return 0;
    int fd = -1;
    for (int i = 1; i < 1000 && fd < 0; i++) {
        char more[16] = "";
        if (i > 1) snprintf(more, sizeof more, ".%d", i);
        snprintf(to, sizeof to, "%s/files/%.230s%s", bin, last, more);
        snprintf(info, sizeof info, "%s/info/%.230s%s.trashinfo", bin, last, more);
        if (!lstat(to, &s)) continue;
        fd = open(info, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
        if (fd < 0 && errno != EEXIST) return 0;
    }
    if (fd < 0) return 0;
    time_t now = time(NULL);
    struct tm t;
    strftime(when, sizeof when, "%Y-%m-%dT%H:%M:%S", localtime_r(&now, &t));
    FILE *f = fdopen(fd, "w");
    if (!f) { close(fd); unlink(info); return 0; }
    fputs("[Trash Info]\nPath=", f);
    for (const unsigned char *p = (unsigned char *)path; *p; p++)
        if ((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || strchr("/-_.~", *p)) fputc(*p, f); else fprintf(f, "%%%02X", *p);
    fprintf(f, "\nDeletionDate=%s\n", when);
    if (!fclose(f) && !rename(path, to)) return 1;
    unlink(info);
    /* Another disk has a trash of its own, which the desktop's tool knows how to find. */
    return snifang_run((char *[]){ "gio", "trash", "--", path, NULL }) == 0;
}

/* How much the user may still write to the disk of a folder, and what a file there takes up already.
   All ones when Linux does not say. */
uint64_t snifang_room(const uint16_t *folder, const uint16_t *part) {
    char path[PATHS];
    struct statvfs s;
    struct stat has;
    if (!narrow(folder, path, sizeof path) || statvfs(path, &s)) return ~0ull;
    uint64_t left = (uint64_t)s.f_bavail * s.f_frsize;
    return *part && narrow(part, path, sizeof path) && !stat(path, &has) ? left + (uint64_t)has.st_blocks * 512 : left;
}

/* Gives a file another name, but never takes the place of one that is there: 1 done, 2 taken, 0 failed. */
int snifang_move_new(const uint16_t *from, const uint16_t *to) {
    char a[PATHS], b[PATHS];
    struct stat s;
    if (!narrow(from, a, sizeof a) || !narrow(to, b, sizeof b)) return 0;
    if (!syscall(SYS_renameat2, AT_FDCWD, a, AT_FDCWD, b, 1u /* RENAME_NOREPLACE */)) return 1;
    if (errno == EEXIST) return 2;
    /* Some kinds of disks do not know that. */
    if (errno != EINVAL && errno != ENOSYS) return 0;
    if (!lstat(b, &s)) return 2;
    return errno == ENOENT && !rename(a, b);
}
