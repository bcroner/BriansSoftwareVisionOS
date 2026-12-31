/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Freestanding helpers. Everything in lib/ and most of net/ also builds on the
   host, which is how tests/unit_tests.c exercises it. */
#ifndef BV_KLIB_H
#define BV_KLIB_H

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

void *memcpy(void *d, const void *s, size_t n);
void *memmove(void *d, const void *s, size_t n);
void *memset(void *d, int c, size_t n);
int memcmp(const void *a, const void *b, size_t n);
size_t strlen(const char *s);
int strcmp(const char *a, const char *b);

int str_ieq_n(const char *a, const char *b, size_t n);  /* ASCII, ignoring case */
void str_copy(char *dst, const char *src, size_t cap);
/* %s %d %u %x %c %%, with optional 0 flag and width. Always terminates. */
int kfmt(char *out, size_t cap, const char *fmt, ...) __attribute__((format(printf, 3, 4)));

uint32_t fnv1a(const void *data, size_t n);
void utc_from_unix(uint32_t t, int *y, int *mo, int *d, int *h, int *mi);

float k_sin(float x);
float k_cos(float x);
float k_atan2(float y, float x);
float k_sqrt(float x);
static inline float k_abs(float x) { return x < 0 ? -x : x; }
static inline float k_clamp(float x, float lo, float hi) { return x < lo ? lo : x > hi ? hi : x; }
static inline int i_clamp(int x, int lo, int hi) { return x < lo ? lo : x > hi ? hi : x; }

#define K_PI 3.14159265358979f
#define DEG(x) ((x) * (K_PI / 180.0f))

#endif
