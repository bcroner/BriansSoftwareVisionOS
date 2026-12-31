/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include "scene.h"
#include "klib.h"

struct vec3 v3_norm(struct vec3 a) {
    float l = k_sqrt(v3_dot(a, a));
    return l > 0 ? v3_mul(a, 1 / l) : v3(0, 0, 1);
}
struct vec3 dir_from(float yaw, float pitch) {
    float c = k_cos(pitch);
    return v3(k_sin(yaw) * c, k_sin(pitch), k_cos(yaw) * c);
}

struct quad quad_facing(struct vec3 eye, struct vec3 c, float hw, float hh) {
    struct vec3 f = v3_norm(v3_sub(c, eye));
    struct vec3 r = v3_norm(v3_cross(v3(0, 1, 0), f));
    return (struct quad){ c, v3_mul(r, hw), v3_mul(v3_cross(f, r), hh) };
}

void view_setup(struct view *v, struct vec3 head, float yaw, float pitch, float off) {
    v->yaw = yaw;
    v->pitch = pitch;
    v->fwd = dir_from(yaw, pitch);
    v->right = v3(k_cos(yaw), 0, -k_sin(yaw));
    v->up = v3_cross(v->fwd, v->right);
    v->eye = v3_add(head, v3_mul(v->right, off));
    v->focal = (float)v->w * 0.5f / 0.8390996f;             /* 80 degrees across */
}

struct vec3 view_ray(const struct view *v, float px, float py) {
    float x = (px - (float)v->w * 0.5f) / v->focal, y = ((float)v->h * 0.5f - py) / v->focal;
    return v3_add(v->fwd, v3_add(v3_mul(v->right, x), v3_mul(v->up, y)));
}

int view_project(const struct view *v, struct vec3 p, float *px, float *py) {
    struct vec3 d = v3_sub(p, v->eye);
    float z = v3_dot(d, v->fwd);
    if (z < 0.05f) return 0;
    *px = (float)v->w * 0.5f + v3_dot(d, v->right) / z * v->focal;
    *py = (float)v->h * 0.5f - v3_dot(d, v->up) / z * v->focal;
    return 1;
}

/* Rows of the inverse of [u v c-eye]. For a ray d they give (a/t, b/t, 1/t),
   which is linear in d and therefore linear across the screen. */
static int inverse(const struct quad *q, struct vec3 eye, struct vec3 r[3]) {
    struct vec3 c = v3_sub(q->c, eye);
    r[0] = v3_cross(q->v, c);
    r[1] = v3_cross(c, q->u);
    r[2] = v3_cross(q->u, q->v);
    float det = v3_dot(q->u, r[0]);
    if (k_abs(det) < 1e-7f) return 0;
    for (int i = 0; i < 3; i++) r[i] = v3_mul(r[i], 1 / det);
    return 1;
}

int quad_hit(const struct quad *q, struct vec3 eye, struct vec3 dir, float *a, float *b, float *t) {
    struct vec3 r[3];
    if (!inverse(q, eye, r)) return 0;
    float w = v3_dot(r[2], dir);
    if (w <= 1e-6f) return 0;
    *a = v3_dot(r[0], dir) / w;
    *b = v3_dot(r[1], dir) / w;
    *t = 1 / w;
    return k_abs(*a) <= 1 && k_abs(*b) <= 1;
}

void texture_halve(struct texture *t) {
    int w = t->half.w, h = t->half.h, s = t->full.w;
    for (int y = 0; y < h; y++) {
        const uint32_t *p = t->full.px + y * 2 * s;
        uint32_t *o = t->half.px + y * w;
        for (int x = 0; x < w; x++, p += 2) {
            uint32_t a = p[0], b = p[1], c = p[s], d = p[s + 1];
            uint32_t rb = ((a & 0xff00ff) + (b & 0xff00ff) + (c & 0xff00ff) + (d & 0xff00ff) + 0x20002) >> 2 & 0xff00ff;
            uint32_t ag = ((a >> 8 & 0xff00ff) + (b >> 8 & 0xff00ff) + (c >> 8 & 0xff00ff) + (d >> 8 & 0xff00ff) + 0x20002) >> 2 & 0xff00ff;
            o[x] = rb | ag << 8;
        }
    }
}

struct linear { float dx, dy, c; };         /* dx*px + dy*py + c */

static struct linear across(const struct view *v, struct vec3 r) {
    struct linear l;
    l.dx = v3_dot(r, v->right) / v->focal;
    l.dy = -v3_dot(r, v->up) / v->focal;
    /* sample at pixel centres */
    l.c = v3_dot(r, v->fwd) + l.dx * (0.5f - (float)v->w * 0.5f) + l.dy * (0.5f - (float)v->h * 0.5f);
    return l;
}

/* Narrow [lo, hi] to where k*x + c >= 0. */
static void narrow(float k, float c, float *lo, float *hi) {
    if (k > 1e-9f) { float x = -c / k; if (x > *lo) *lo = x; }
    else if (k < -1e-9f) { float x = -c / k; if (x < *hi) *hi = x; }
    else if (c < 0) *hi = *lo - 1;
}

static int edges(const struct view *v, const struct quad *q, struct linear e[5]) {
    struct vec3 r[3];
    if (!inverse(q, v->eye, r)) return 0;
    e[0] = across(v, v3_add(r[2], r[0]));
    e[1] = across(v, v3_sub(r[2], r[0]));
    e[2] = across(v, v3_add(r[2], r[1]));
    e[3] = across(v, v3_sub(r[2], r[1]));
    e[4] = across(v, r[2]);
    return 1;
}

static inline uint32_t lerp2(uint32_t a, uint32_t b, uint32_t f) {      /* f: 0..255 */
    uint32_t rb = ((a & 0xff00ff) * (256 - f) + (b & 0xff00ff) * f) >> 8 & 0xff00ff;
    uint32_t ag = ((a >> 8 & 0xff00ff) * (256 - f) + (b >> 8 & 0xff00ff) * f) & 0xff00ff00;
    return rb | ag;
}

#define STEP 16

void draw_quad(const struct view *v, const struct quad *q, const struct texture *t, const struct quad *win) {
    struct linear e[10];
    int n = 5;
    if (!edges(v, q, e)) return;
    if (win) { if (!edges(v, win, e + 5)) return; n = 10; }

    /* Vertical extent, when all four corners are safely in front. */
    float top = 0, bottom = (float)v->h;
    const struct quad *ext = win ? win : q;
    float lo = 1e9f, hi = -1e9f;
    int all = 1;
    for (int i = 0; i < 4; i++) {
        float px, py;
        struct vec3 p = v3_add(ext->c, v3_add(v3_mul(ext->u, i & 1 ? 1 : -1), v3_mul(ext->v, i & 2 ? 1 : -1)));
        if (!view_project(v, p, &px, &py)) { all = 0; break; }
        if (py < lo) lo = py;
        if (py > hi) hi = py;
    }
    if (all) { top = k_clamp(lo - 1, 0, bottom); bottom = k_clamp(hi + 1, 0, bottom); }

    /* Pick the texture level by how far apart samples land at the centre. */
    const struct surface *s = &t->full;
    float cx, cy;
    if (t->half.px && view_project(v, q->c, &cx, &cy)) {
        float d = v3_dot(v3_sub(q->c, v->eye), v->fwd), size = k_sqrt(v3_dot(q->u, q->u)) * 2 * v->focal / d;
        if ((float)t->full.w > size * 1.4f) s = &t->half;
    }
    /* texels / w = (1 + a) / 2 * size, and (1 - b) / 2 for rows from the top */
    float sw = (float)s->w * 0.5f * 65536, sh = (float)s->h * 0.5f * 65536;
    int umax = (s->w - 2) << 16 | 0xffff, vmax = (s->h - 2) << 16 | 0xffff;

    for (int y = (int)top; y < (int)bottom; y++) {
        float c[10], xl = 0, xh = (float)(v->w - 1);
        for (int i = 0; i < n; i++) {
            c[i] = e[i].dy * (float)y + e[i].c;
            narrow(e[i].dx, i % 5 == 4 ? c[i] - 1e-5f : c[i], &xl, &xh);
        }
        if (xl > xh) continue;
        int x = (int)xl + (xl > (float)(int)xl), end = (int)xh + 1;
        uint32_t *d = v->fb + y * v->stride + v->x0;

        #define AT(px, U, V) do { float iw = 1 / (e[4].dx * (px) + c[4]); \
            (U) = (int)((e[0].dx * (px) + c[0]) * iw * sw) - 32768; \
            (V) = (int)((e[3].dx * (px) + c[3]) * iw * sh) - 32768; } while (0)
        int U, V;
        if (x >= end) continue;
        AT((float)x, U, V);
        while (x < end) {
            int run = end - x < STEP ? end - x : STEP, U2 = U, V2 = V;
            if (run > 1) AT((float)(x + run - 1), U2, V2);
            int du = run > 1 ? (U2 - U) / (run - 1) : 0, dv = run > 1 ? (V2 - V) / (run - 1) : 0;
            for (int stop = x + run; x < stop; x++, U += du, V += dv) {
                int uu = i_clamp(U, 0, umax), vv = i_clamp(V, 0, vmax);
                const uint32_t *p = s->px + (vv >> 16) * s->w + (uu >> 16);
                uint32_t p0 = p[0], p1 = p[1], p2 = p[s->w], p3 = p[s->w + 1], src;
                if (p0 == p1 && p0 == p2 && p0 == p3) src = p0;
                else {
                    uint32_t fu = (uint32_t)uu >> 8 & 255;
                    src = lerp2(lerp2(p0, p1, fu), lerp2(p2, p3, fu), (uint32_t)vv >> 8 & 255);
                }
                uint32_t a = src >> 24;
                if (a == 255) d[x] = src;
                else if (a || src) {
                    uint32_t k = 256 - a, o = d[x];
                    d[x] = src + (((o & 0xff00ff) * k >> 8 & 0xff00ff) | ((o >> 8 & 0xff) * k & 0xff00));
                }
            }
            if (x < end) AT((float)x, U, V);
        }
        #undef AT
    }
}

void draw_dot(const struct view *v, struct vec3 p, float r, uint32_t rgb, int filled) {
    float cx, cy;
    if (!view_project(v, p, &cx, &cy)) return;
    int x0 = i_clamp((int)(cx - r - 3), 0, v->w), x1 = i_clamp((int)(cx + r + 4), 0, v->w);
    int y0 = i_clamp((int)(cy - r - 3), 0, v->h), y1 = i_clamp((int)(cy + r + 4), 0, v->h);
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++) {
            float dx = (float)x + 0.5f - cx, dy = (float)y + 0.5f - cy, d = k_sqrt(dx * dx + dy * dy);
            float ring = k_clamp(2.2f - k_abs(d - r), 0, 1);
            float cov = filled ? k_clamp(r + 0.5f - d, 0, 1) : k_clamp(1.4f - k_abs(d - r + 1), 0, 1);
            uint32_t *o = v->fb + y * v->stride + v->x0 + x;
            /* a dark halo keeps the dot visible on bright scenes */
            *o = lerp2(*o, 0xff000000, (uint32_t)(ring * 110));
            *o = lerp2(*o, rgb | 0xff000000, (uint32_t)(cov * 255));
        }
}
