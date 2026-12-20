// dsl_util.c - shared internal helpers for the loader core and UI.
#include "dsl_util.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

void dsl_util_jesc(char *out, size_t n, const char *s) {
    if (!n) return;
    size_t k = 0;
    for (; s && *s && k + 7 < n; s++) {
        if (*s == '"' || *s == '\\') { out[k++] = '\\'; out[k++] = *s; }
        else if ((unsigned char)*s < 0x20) k += (size_t)snprintf(out + k, n - k, "\\u%04x", (unsigned char)*s);
        else out[k++] = *s;
    }
    out[k] = 0;
}

char *dsl_util_slurp(const char *path, size_t max, size_t *got, int reject_oversize) {
    if (got) *got = 0;
    if (!path || !max) return NULL;
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    size_t cap = max;
    if (!fseek(f, 0, SEEK_END)) {
        long sz = ftell(f);
        if (fseek(f, 0, SEEK_SET) || sz < 0) { fclose(f); return NULL; }
        if (reject_oversize && (size_t)sz > max) { fclose(f); return NULL; }
        if ((size_t)sz < cap) cap = (size_t)sz;
    }
    char *b = malloc(cap + 1);
    if (!b) { fclose(f); return NULL; }
    size_t n = cap ? fread(b, 1, cap, f) : 0;
    fclose(f);
    b[n] = 0;
    if (got) *got = n;
    return b;
}

int dsl_util_put_file(const char *path, const void *data, size_t n, int do_fsync) {
    if (!path) return -1;
    char tmp[1536];
    int tn = snprintf(tmp, sizeof tmp, "%s.tmp-%d", path, (int)getpid());
    if (tn <= 0 || (size_t)tn >= sizeof tmp) return -1;
    FILE *f = fopen(tmp, "wb");
    if (!f) return -1;
    int bad = (n && fwrite(data, 1, n, f) != n);
    bad |= fflush(f) != 0;
    if (do_fsync && !bad) bad |= fsync(fileno(f)) != 0;
    bad |= fclose(f) != 0;
    if (bad || rename(tmp, path)) { remove(tmp); return -1; }
    return 0;
}

int dsl_util_put_text(const char *path, const char *text, int do_fsync) {
    if (!text) return -1;
    return dsl_util_put_file(path, text, strlen(text), do_fsync);
}

void dsl_util_stamp(char *out, size_t n) {
    if (!n) return;
    time_t t = time(NULL);
    struct tm tm;
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    strftime(out, n, "%Y%m%d-%H%M%S", &tm);
}

void dsl_util_utf8_of(const void *s, char *out, size_t cap) {
    if (!cap) return;
    out[0] = 0;
    if (!s) return;
    int32_t len = *(const int32_t *)((const char *)s + 0x10);
    const uint16_t *c = (const uint16_t *)((const char *)s + 0x14);
    size_t n = 0;
    for (int32_t i = 0; i < len; i++) {
        uint32_t u = c[i];
        if (u >= 0xD800 && u < 0xDC00 && i + 1 < len) {
            u = 0x10000 + ((u - 0xD800) << 10) + (c[i + 1] - 0xDC00);
            i++;
        }
        char b[4]; int k = 0;
        if (u < 0x80) b[k++] = (char)u;
        else if (u < 0x800) { b[k++] = (char)(0xC0 | (u >> 6)); b[k++] = (char)(0x80 | (u & 63)); }
        else if (u < 0x10000) { b[k++] = (char)(0xE0 | (u >> 12)); b[k++] = (char)(0x80 | ((u >> 6) & 63)); b[k++] = (char)(0x80 | (u & 63)); }
        else { b[k++] = (char)(0xF0 | (u >> 18)); b[k++] = (char)(0x80 | ((u >> 12) & 63)); b[k++] = (char)(0x80 | ((u >> 6) & 63)); b[k++] = (char)(0x80 | (u & 63)); }
        if (n + (size_t)k + 1 > cap) break;
        memcpy(out + n, b, (size_t)k);
        n += (size_t)k;
    }
    out[n] = 0;
}

void dsl_util_mkdirs(const char *path) {
    if (!path || !*path) return;
    char p[1400];
    snprintf(p, sizeof p, "%s", path);
    for (char *s = p + 1; *s; s++) {
        if (*s == '/' || *s == '\\') {
            char c = *s;
            *s = 0;
            mkdir(p, 0755);
            *s = c;
        }
    }
    mkdir(p, 0755);
}

double dsl_util_now_s(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}
