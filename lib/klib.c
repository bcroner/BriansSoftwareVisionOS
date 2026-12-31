/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include "klib.h"

#ifndef BV_HOST_TEST
void *memcpy(void *restrict d, const void *restrict s, size_t n) {
    unsigned char *dp = d;
    const unsigned char *sp = s;
    while (n >= 8) {
        uint64_t v;
        __builtin_memcpy(&v, sp, 8);
        __builtin_memcpy(dp, &v, 8);
        dp += 8; sp += 8; n -= 8;
    }
    while (n--) *dp++ = *sp++;
    return d;
}
void *memmove(void *d, const void *s, size_t n) {
    unsigned char *dp = d;
    const unsigned char *sp = s;
    if (dp <= sp) while (n--) *dp++ = *sp++;
    else while (n--) dp[n] = sp[n];
    return d;
}
void *memset(void *d, int c, size_t n) {
    unsigned char *dp = d;
    while (n--) *dp++ = (unsigned char)c;
    return d;
}
int memcmp(const void *a, const void *b, size_t n) {
    const unsigned char *x = a, *y = b;
    for (; n--; x++, y++) if (*x != *y) return *x - *y;
    return 0;
}
size_t strlen(const char *s) { size_t n = 0; while (s[n]) n++; return n; }
int strcmp(const char *a, const char *b) {
    while (*a && *a == *b) { a++; b++; }
    return (unsigned char)*a - (unsigned char)*b;
}
#endif

static int lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

int str_ieq_n(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++) if (lower(a[i]) != lower(b[i])) return 0;
    return 1;
}

void str_copy(char *dst, const char *src, size_t cap) {
    size_t i = 0;
    if (!cap) return;
    for (; i + 1 < cap && src[i]; i++) dst[i] = src[i];
    dst[i] = 0;
}

int kfmt(char *out, size_t cap, const char *fmt, ...) {
    va_list ap;
    size_t n = 0;
    va_start(ap, fmt);
#define PUT(c) do { if (n + 1 < cap) out[n++] = (char)(c); } while (0)
    for (; *fmt; fmt++) {
        if (*fmt != '%') { PUT(*fmt); continue; }
        fmt++;
        int zero = 0, width = 0;
        if (*fmt == '0') { zero = 1; fmt++; }
        while (*fmt >= '0' && *fmt <= '9') width = width * 10 + (*fmt++ - '0');
        if (*fmt == 's') {
            const char *s = va_arg(ap, const char *);
            while (*s) { PUT(*s); s++; }
        } else if (*fmt == 'c') {
            PUT(va_arg(ap, int));
        } else if (*fmt == 'd' || *fmt == 'u' || *fmt == 'x') {
            char tmp[12];
            int len = 0, neg = 0;
            unsigned v, base = *fmt == 'x' ? 16 : 10;
            if (*fmt == 'd') {
                int i = va_arg(ap, int);
                neg = i < 0;
                v = neg ? 0u - (unsigned)i : (unsigned)i;
            } else v = va_arg(ap, unsigned);
            do { tmp[len++] = "0123456789abcdef"[v % base]; v /= base; } while (v);
            if (neg && zero) PUT('-');
            for (int i = len + neg; i < width; i++) PUT(zero ? '0' : ' ');
            if (neg && !zero) PUT('-');
            while (len) PUT(tmp[--len]);
        } else if (*fmt == '%') {
            PUT('%');
        } else break;
    }
#undef PUT
    va_end(ap);
    if (cap) out[n] = 0;
    return (int)n;
}

uint32_t fnv1a(const void *data, size_t n) {
    const uint8_t *p = data;
    uint32_t h = 2166136261u;
    while (n--) h = (h ^ *p++) * 16777619u;
    return h;
}

void utc_from_unix(uint32_t t, int *y, int *mo, int *d, int *h, int *mi) {
    uint32_t days = t / 86400u, sec = t % 86400u;
    *h = (int)(sec / 3600u);
    *mi = (int)(sec % 3600u / 60u);
    /* Civil-from-days on a calendar whose years start in March. */
    uint32_t z = days + 719468u, era = z / 146097u, doe = z % 146097u;
    uint32_t yoe = (doe - doe / 1460u + doe / 36524u - doe / 146096u) / 365u;
    uint32_t doy = doe - (365u * yoe + yoe / 4u - yoe / 100u);
    uint32_t mp = (5u * doy + 2u) / 153u;
    *d = (int)(doy - (153u * mp + 2u) / 5u + 1u);
    *mo = (int)(mp < 10 ? mp + 3 : mp - 9);
    *y = (int)(yoe + era * 400u + (*mo <= 2));
}

/* ---- Math --------------------------------------------------------------- */

float k_sqrt(float x) { return x <= 0 ? 0 : __builtin_sqrtf(x); }

float k_sin(float x) {
    float k = x * (1.0f / K_PI);
    int n = (int)(k + (k >= 0 ? 0.5f : -0.5f));
    float r = x - (float)n * K_PI, r2 = r * r;
    float s = r * (1 + r2 * (-1.6666667e-1f + r2 * (8.3333310e-3f + r2 * (-1.9840874e-4f + r2 * 2.7525562e-6f))));
    return n & 1 ? -s : s;
}
float k_cos(float x) { return k_sin(x + K_PI * 0.5f); }

float k_atan2(float y, float x) {
    float ax = k_abs(x), ay = k_abs(y);
    float hi = ax > ay ? ax : ay, lo = ax > ay ? ay : ax;
    if (hi == 0) return 0;
    float a = lo / hi, s = a * a;
    float r = ((((((-0.0040540580f * s + 0.0218612288f) * s - 0.0559098861f) * s + 0.0964200441f) * s
               - 0.1390853351f) * s + 0.1994653599f) * s - 0.3332985605f) * s * a + 0.9999993329f * a;
    if (ay > ax) r = K_PI * 0.5f - r;
    if (x < 0) r = K_PI - r;
    return y < 0 ? -r : r;
}
