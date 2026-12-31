/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include "gfx.h"
#include "klib.h"

struct glyph { uint8_t w, h; int8_t x, y; uint16_t adv, pad; uint32_t data; };
struct face { uint16_t height, ascent; uint32_t table; };

static struct rect clip;

void gfx_clip(struct rect r) { clip = r; }

static int bounds(const struct surface *s, struct rect r, int *x0, int *y0, int *x1, int *y1) {
    *x0 = r.x > 0 ? r.x : 0;
    *y0 = r.y > 0 ? r.y : 0;
    *x1 = r.x + r.w < s->w ? r.x + r.w : s->w;
    *y1 = r.y + r.h < s->h ? r.y + r.h : s->h;
    if (clip.w) {
        if (*x0 < clip.x) *x0 = clip.x;
        if (*y0 < clip.y) *y0 = clip.y;
        if (*x1 > clip.x + clip.w) *x1 = clip.x + clip.w;
        if (*y1 > clip.y + clip.h) *y1 = clip.y + clip.h;
    }
    return *x0 < *x1 && *y0 < *y1;
}

static inline uint32_t scale8(uint32_t c, uint32_t a) {     /* c * a / 255, per channel */
    uint32_t rb = (c & 0xff00ff) * a + 0x800080, ag = (c >> 8 & 0xff00ff) * a + 0x800080;
    rb = (rb + (rb >> 8 & 0xff00ff)) >> 8 & 0xff00ff;
    ag = (ag + (ag >> 8 & 0xff00ff)) & 0xff00ff00;
    return rb | ag;
}
static inline uint32_t premul(uint32_t argb) { return scale8(argb | 0xff000000u, argb >> 24); }
static inline uint32_t over(uint32_t src, uint32_t dst) { return src + scale8(dst, 255 - (src >> 24)); }

void gfx_clear(struct surface *s) { memset(s->px, 0, (size_t)(s->w * s->h) * 4); }

/* Coverage (0..255) of the pixel by a rounded rectangle. */
static uint32_t corner(struct rect r, int rad, int x, int y) {
    int cx = x < r.x + rad ? r.x + rad : x >= r.x + r.w - rad ? r.x + r.w - rad : -1;
    int cy = y < r.y + rad ? r.y + rad : y >= r.y + r.h - rad ? r.y + r.h - rad : -1;
    if (cx < 0 || cy < 0) return 255;
    float dx = (float)x + 0.5f - (float)cx, dy = (float)y + 0.5f - (float)cy;
    float c = (float)rad + 0.5f - k_sqrt(dx * dx + dy * dy);
    return (uint32_t)(k_clamp(c, 0, 1) * 255);
}

void gfx_rrect(struct surface *s, struct rect r, int rad, uint32_t argb) {
    int x0, y0, x1, y1;
    uint32_t p = premul(argb);
    if (!bounds(s, r, &x0, &y0, &x1, &y1)) return;
    if (rad * 2 > r.h) rad = r.h / 2;
    if (rad * 2 > r.w) rad = r.w / 2;
    for (int y = y0; y < y1; y++) {
        uint32_t *d = s->px + y * s->w;
        int edge = rad && (y < r.y + rad || y >= r.y + r.h - rad);
        for (int x = x0; x < x1; x++) {
            uint32_t c = edge ? corner(r, rad, x, y) : 255;
            if (c) d[x] = over(c == 255 ? p : scale8(p, c), d[x]);
        }
    }
}

void gfx_hole(struct surface *s, struct rect r, int rad) {
    int x0, y0, x1, y1;
    if (!bounds(s, r, &x0, &y0, &x1, &y1)) return;
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++) {
            uint32_t *d = s->px + y * s->w + x;
            *d = scale8(*d, 255 - corner(r, rad, x, y));
        }
}

static const struct face *face_of(enum font f) { return (const struct face *)(font_blob + 4) + f; }
static const struct glyph *glyph_of(enum font f, char c) {
    int i = c >= 32 && c < 127 ? c - 32 : '?' - 32;
    return (const struct glyph *)(font_blob + face_of(f)->table) + i;
}
int gfx_height(enum font f) { return face_of(f)->height; }
int gfx_advance16(enum font f, char c) { return glyph_of(f, c)->adv; }

int gfx_widthn(enum font f, const char *t, int n) {
    int w = 0;
    while (n-- > 0) w += glyph_of(f, *t++)->adv;
    return (w + 15) / 16;
}
int gfx_width(enum font f, const char *t) { return gfx_widthn(f, t, (int)strlen(t)); }

int gfx_textn(struct surface *s, enum font f, int x, int y, const char *t, int n, uint32_t argb) {
    uint32_t p = premul(argb);
    int pen = x * 16;
    while (n-- > 0) {
        const struct glyph *g = glyph_of(f, *t++);
        struct rect r = { (pen + 8) / 16 + g->x, y + g->y, g->w, g->h };
        int x0, y0, x1, y1;
        pen += g->adv;
        if (!g->w || !bounds(s, r, &x0, &y0, &x1, &y1)) continue;
        const uint8_t *cov = font_blob + g->data;
        for (int py = y0; py < y1; py++)
            for (int px = x0; px < x1; px++) {
                uint32_t a = cov[(py - r.y) * g->w + px - r.x];
                uint32_t *d = s->px + py * s->w + px;
                if (a) *d = over(scale8(p, a), *d);
            }
    }
    return (pen + 15) / 16;
}
int gfx_text(struct surface *s, enum font f, int x, int y, const char *t, uint32_t argb) {
    return gfx_textn(s, f, x, y, t, (int)strlen(t), argb);
}
