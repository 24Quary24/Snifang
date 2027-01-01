/* What the Linux functions share. Text arrives as UTF-16 that ends with a zero, as on Windows. */
#pragma once
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { PATHS = 4096 };

static inline int testing(void) { return getenv("SNIFANG_TEST") != NULL; }

/* Returns 0 when it does not fit, so nothing is ever done with half a path. */
static inline int narrow(const uint16_t *in, char *out, size_t cap) {
    size_t n = 0;
    while (*in) {
        uint32_t c = *in++;
        if (c >= 0xD800 && c < 0xDC00 && *in >= 0xDC00 && *in < 0xE000) c = 0x10000 + ((c - 0xD800) << 10) + (*in++ - 0xDC00);
        size_t need = c < 0x80 ? 1 : c < 0x800 ? 2 : c < 0x10000 ? 3 : 4;
        if (n + need >= cap) { *out = 0; return 0; }
        if (need == 1) out[n++] = (char)c;
        else {
            static const unsigned char first[] = { 0, 0, 0xC0, 0xE0, 0xF0 };
            out[n++] = (char)(first[need] | c >> (6 * (need - 1)));
            for (size_t i = need - 1; i-- > 0;) out[n++] = (char)(0x80 | (c >> (6 * i) & 63));
        }
    }
    out[n] = 0;
    return 1;
}

/* $XDG_NAME, or its usual place in the home folder. */
static inline int xdg(const char *name, const char *usual, char *out, size_t cap) {
    const char *set = getenv(name), *home = getenv("HOME");
    int n = set && *set == '/' ? snprintf(out, cap, "%s", set) : home && *home ? snprintf(out, cap, "%s/%s", home, usual) : -1;
    return n > 0 && (size_t)n < cap;
}

/* The same folder as `app_dir` in src/platform.blood. */
static inline int app_folder(char *out, size_t cap) {
    return xdg("XDG_DATA_HOME", ".local/share", out, cap - 9) && strcat(out, "/snifang") != NULL;
}

int snifang_make_parents(const char *path);
int snifang_put(const char *path, const void *data, size_t size, unsigned mode);
/* Starts a program that outlives this one. */
int snifang_detach(char *const args[]);
/* Runs a program and waits. Returns its exit code, or -1. */
int snifang_run(char *const args[]);
int snifang_exe(char *out, size_t cap);
