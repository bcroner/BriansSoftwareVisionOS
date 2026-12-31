/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include "environment.h"
#include "kernel.h"
#include "klib.h"
#include "uart.h"

/* Panoramas are equirectangular: 4096 texels around, and 67.5 degrees up and
   down at the same density. Beyond that the edge row repeats. */
#define PW 4096
#define PH 1536
#define TEXEL (2 * K_PI / PW)

const char *const env_names[ENV_COUNT] = { "Mount Hood", "Desert Night", "Ocean Morning", "Northern Lights" };

/* ---- Noise -------------------------------------------------------------- */

static float hash(int x, int y, uint32_t seed) {
    uint32_t h = (uint32_t)x * 374761393u + (uint32_t)y * 668265263u + seed * 2246822519u;
    h = (h ^ h >> 13) * 1274126177u;
    return (float)((h ^ h >> 16) & 0xffff) * (1.0f / 65535);
}
static int floor_i(float x) { int i = (int)x; return i - (x < (float)i); }
static float smooth(float t) { return t * t * (3 - 2 * t); }
static int wrap(int x, int n) { x %= n; return x < 0 ? x + n : x; }
static float mixf(float a, float b, float t) { return a + (b - a) * t; }

float noise1(float x, int period, uint32_t seed) {
    int i = floor_i(x);
    return mixf(hash(wrap(i, period), 0, seed), hash(wrap(i + 1, period), 0, seed), smooth(x - (float)i));
}
float noise2(float x, float y, int period, uint32_t seed) {
    int i = floor_i(x), j = floor_i(y), a = wrap(i, period), b = wrap(i + 1, period);
    float u = smooth(x - (float)i), v = smooth(y - (float)j);
    return mixf(mixf(hash(a, j, seed), hash(b, j, seed), u), mixf(hash(a, j + 1, seed), hash(b, j + 1, seed), u), v);
}
/* Fractal ridge line around the horizon; turns is yaw / 360 degrees. */
static float ridge(float turns, int base, int octaves, uint32_t seed) {
    float s = 0, a = 0.5f;
    for (int o = 0; o < octaves; o++, base *= 2, a *= 0.5f) s += a * noise1(turns * (float)base, base, seed + (uint32_t)o);
    return s;
}

/* ---- Colour ------------------------------------------------------------- */

struct rgb { float r, g, b; };
static struct rgb hex(uint32_t c) {
    return (struct rgb){ (float)(c >> 16 & 255), (float)(c >> 8 & 255), (float)(c & 255) };
}
static struct rgb mix(struct rgb a, struct rgb b, float t) {
    t = k_clamp(t, 0, 1);
    return (struct rgb){ mixf(a.r, b.r, t), mixf(a.g, b.g, t), mixf(a.b, b.b, t) };
}
static struct rgb gain(struct rgb a, float k) { return (struct rgb){ a.r * k, a.g * k, a.b * k }; }
static struct rgb plus(struct rgb a, struct rgb b) { return (struct rgb){ a.r + b.r, a.g + b.g, a.b + b.b }; }
static uint32_t pack(struct rgb c) {
    return 0xff000000u | (uint32_t)k_clamp(c.r, 0, 255) << 16 | (uint32_t)k_clamp(c.g, 0, 255) << 8
         | (uint32_t)k_clamp(c.b, 0, 255);
}

/* ---- Environments ------------------------------------------------------- */
/* Everything that depends only on the column is computed once per column. */

struct column { float yaw, turns, h[4], aux[2]; };

static void column_setup(int id, float yaw, struct column *c) {
    float t = yaw / (2 * K_PI) + 0.5f;
    c->yaw = yaw;
    c->turns = t;
    switch (id) {
    case 0: {
        float x = yaw + 0.12f, d = k_abs(x);
        float peak = 0.40f - d * 0.62f + (ridge(t, 96, 5, 3) - 0.5f) * 0.10f;
        float shoulder = 0.07f + 0.10f * ridge(t, 14, 6, 11);
        c->h[0] = peak > shoulder ? peak : shoulder;
        c->h[1] = 0.025f + 0.075f * ridge(t, 22, 6, 21);
        c->h[2] = 0.012f + 0.03f * ridge(t, 60, 3, 31) + 0.022f * k_abs(ridge(t, 900, 2, 33) - 0.4f);
        c->aux[0] = ridge(t, 180, 4, 41);
        c->aux[1] = x;
        break;
    }
    case 1:
        c->h[0] = 0.02f + 0.10f * ridge(t, 12, 3, 5);
        c->h[1] = -0.05f + 0.09f * ridge(t, 9, 3, 6);
        c->h[2] = -0.20f + 0.16f * ridge(t, 6, 3, 7);
        break;
    case 3:
        c->h[0] = 0.03f + 0.09f * ridge(t, 18, 6, 51);
        c->h[1] = -0.03f + 0.05f * ridge(t, 10, 4, 52);
        c->h[2] = 0.35f + 0.16f * ridge(t, 9, 3, 53);
        c->h[3] = 0.60f + 0.20f * ridge(t, 7, 3, 54);
        c->aux[0] = 0.35f + 0.65f * noise1(t * 260, 260, 55);
        c->aux[1] = 0.35f + 0.65f * noise1(t * 190, 190, 56);
        break;
    default: break;
    }
}

static float star(int x, int y, float density) {
    float n = hash(x, y, 77);
    return n > 1 - density ? 0.35f + 0.65f * hash(x, y, 78) : 0;
}

static struct rgb hood(const struct column *c, float p, float ripple) {
    int water = p < 0;
    if (water) p = -p * (1 + 0.10f * ripple) + 0.004f;
    struct rgb o;
    if (p < c->h[2]) o = hex(0x0d1a1c);
    else if (p < c->h[1]) o = mix(hex(0x1d3238), hex(0x34505a), p / 0.09f);
    else if (p < c->h[0]) {
        float t = c->turns, x = c->aux[1];
        /* gullies fan out from the summit */
        float n = noise2(t * 150 - p * 12 * k_clamp(x * 9, -1, 1), p * 15, 4096, 63) * 0.55f
                + noise2(t * 390 - p * 40 * k_clamp(x * 9, -1, 1), p * 70, 4096, 64) * 0.27f + noise2(t * 1100, p * 170, 1100, 65) * 0.18f;
        float snow = 0.10f + 0.10f * c->aux[0] + 0.07f * n;
        float lit = k_clamp(0.5f + x * 1.5f + (n - 0.5f) * 1.7f, 0, 1);
        struct rgb rock = mix(hex(0x3a4660), hex(0x7a6670), lit);
        struct rgb white = mix(hex(0x7f93bd), hex(0xffdcc0), lit);
        o = mix(rock, white, (p - snow) / 0.035f);
        o = mix(hex(0x8a7f98), o, 0.35f + p / 0.2f);            /* haze at the foot */
    } else {
        o = mix(hex(0xffb27a), hex(0xd98a9a), p / 0.16f);
        o = mix(o, hex(0x4c5c98), (p - 0.12f) / 0.35f);
        o = mix(o, hex(0x16224c), (p - 0.4f) / 0.7f);
        if (water) return mix(gain(o, 0.74f + 0.12f * ripple), hex(0x101d33), k_clamp(p * 0.9f, 0.08f, 0.8f));
        float cl = noise2(c->turns * 40, p * 34, 40, 61) * 0.65f + noise2(c->turns * 120, p * 80, 120, 62) * 0.35f;
        o = mix(o, hex(0xffc9a4), k_clamp((cl - 0.58f) * 3, 0, 0.55f) * k_clamp(1 - k_abs(p - 0.3f) / 0.28f, 0, 1));
    }
    if (water) o = mix(gain(o, 0.72f), hex(0x101d33), k_clamp(p * 0.9f, 0.08f, 0.8f));
    return o;
}

static struct rgb environment(int id, const struct column *c, float p, int sx, int sy) {
    struct rgb o;
    float t = c->turns;
    switch (id) {
    case 0: return hood(c, p, p < 0 ? noise2(t * 700, 9 / (0.02f - p), 700, 71) - 0.5f : 0);
    case 1: {
        if (p < c->h[2]) return mix(hex(0x141320), hex(0x2c2838), (p - c->h[2] + 0.5f) * 2);
        if (p < c->h[1]) return mix(hex(0x1c1a2a), hex(0x3b3448), 1 - (c->h[1] - p) * 7);
        if (p < c->h[0]) return mix(hex(0x1a1a30), hex(0x4a3f58), 1 - (c->h[0] - p) * 10);
        o = mix(hex(0x4a3a5c), hex(0x141a3a), p / 0.35f);
        o = mix(o, hex(0x060a1c), (p - 0.3f) / 0.6f);
        float band = p - 0.55f - 0.32f * k_sin(c->yaw + 0.5f);
        float dust = noise2(t * 48, p * 9, 48, 81) * 0.6f + noise2(t * 160, p * 28, 160, 82) * 0.4f;
        float glow = k_clamp(1 - band * band * 26, 0, 1) * dust;
        o = plus(o, gain(hex(0x6a6288), glow * 0.9f));
        o = plus(o, gain(hex(0xfff4e6), star(sx, sy, 0.0022f + glow * 0.006f)));
        return o;
    }
    case 2: {
        float dx = c->yaw - 0.45f, dy = p - 0.17f, d = k_sqrt(dx * dx + dy * dy);
        if (p < 0) {
            float far = 1 / (0.03f - p), w = noise2(t * 420, far * 1.7f, 420, 91), w2 = noise2(t * 90, far * 0.6f, 90, 92);
            float near = k_clamp((-p - 0.12f) * 4, 0, 1);           /* swell close by */
            w = mixf(w, noise2(t * 150, p * 90, 150, 96), near);
            w2 = mixf(w2, noise2(t * 40 + p * 5, p * 26, 4096, 97), near);
            o = mix(hex(0x9cc7d6), hex(0x145a78), k_clamp(-p * 4.5f, 0, 1) * 0.9f + 0.1f);
            o = mix(o, hex(0x0a3450), k_clamp(-p - 0.2f, 0, 1));
            o = gain(o, 0.84f + 0.32f * (w * 0.5f + w2 * 0.5f));
            float path = k_clamp(1 - k_abs(dx) / (0.07f - p * 0.35f), 0, 1);
            return plus(o, gain(hex(0xffe2b0), path * k_clamp((w - 0.5f) * 3, 0, 1) * 0.75f));
        }
        o = mix(hex(0xffe6c4), hex(0x9fd0ea), p / 0.28f);
        o = mix(o, hex(0x3f86c4), (p - 0.2f) / 0.9f);
        float cl = noise2(t * 26, p * 11, 26, 93) * 0.55f + noise2(t * 80, p * 32, 80, 94) * 0.3f + noise2(t * 240, p * 90, 240, 95) * 0.15f;
        o = mix(o, hex(0xffffff), k_clamp((cl - 0.52f) * 3.4f, 0, 0.88f) * k_clamp(p * 9, 0, 1));
        o = plus(o, gain(hex(0xffd9a0), 0.55f * k_clamp(1 - d / 0.6f, 0, 1) * k_clamp(1 - d / 0.6f, 0, 1)));
        return mix(o, hex(0xfffbef), k_clamp((0.045f - d) * 90, 0, 1));
    }
    default: {
        if (p < c->h[1]) {
            float drift = noise2(t * 60, p * 40, 60, 57) * 0.6f + noise2(t * 260, p * 160, 260, 58) * 0.4f;
            return mix(hex(0x8fb4c4), hex(0x27465c), k_clamp((c->h[1] - p) * 1.6f + (drift - 0.5f) * 0.28f, 0, 1));
        }
        if (p < c->h[0]) return mix(hex(0x14283a), hex(0x3c5f72), k_clamp((p - 0.06f) * 12, 0, 1));
        o = mix(hex(0x12384a), hex(0x04101f), p / 0.6f);
        o = plus(o, gain(hex(0xf2f8ff), star(sx, sy, 0.0018f)));
        for (int i = 0; i < 2; i++) {
            float up = p - c->h[2 + i] + 0.16f;
            if (up < 0) continue;
            float g = k_clamp(up * 14, 0, 1) * k_clamp(1 - up / (i ? 0.5f : 0.42f), 0, 1);
            g *= g * c->aux[i];
            o = plus(o, gain(mix(hex(0x3dffa0), i ? hex(0xa060ff) : hex(0x30c0d0), up * 2.6f), g * (i ? 0.6f : 0.85f)));
        }
        return o;
    }
    }
}

uint32_t env_pixel(int id, float yaw, float pitch) {
    struct column c;
    column_setup(id, yaw, &c);
    return pack(environment(id, &c, pitch, (int)(yaw * 400), (int)(pitch * 400)));
}

/* ---- Simulated passthrough ---------------------------------------------- */
/* There is no camera to read, so this draws a small room instead: 5.2 x 6.4 m,
   with the viewer's eyes 1.5 m above the floor. */

static int within(float x, float lo, float hi) { return x >= lo && x <= hi; }

static struct rgb room(float dx, float dy, float dz) {
    const float X = 2.6f, FLOOR = 1.5f, CEIL = 1.1f, Z = 3.2f;
    float tx = X / (k_abs(dx) + 1e-6f), tz = Z / (k_abs(dz) + 1e-6f);
    float ty = (dy < 0 ? FLOOR : CEIL) / (k_abs(dy) + 1e-6f);
    float t = tx < tz ? tx : tz;
    if (ty < t) t = ty;
    float x = dx * t, y = dy * t, z = dz * t;
    float ex = X - k_abs(x), ez = Z - k_abs(z), ey = y + FLOOR < CEIL - y ? y + FLOOR : CEIL - y;
    struct rgb o;
    float edge;                             /* distance to the nearest corner */

    if (t == ty && dy < 0) {
        int plank = floor_i(x / 0.16f + 100);
        float along = z + 1.3f * hash(plank, 1, 5);
        float tone = hash(plank, floor_i(along / 1.3f), 6), grain = noise2(x * 60, z * 3, 100000, 7);
        o = mix(hex(0x8a6a4c), hex(0xa98563), tone * 0.7f + grain * 0.3f);
        float gap = x / 0.16f + 100 - (float)plank;
        if (gap < 0.03f) o = gain(o, 0.7f);
        float r = k_sqrt(x * x + (z - 1.7f) * (z - 1.7f));
        if (r < 1.15f) o = r > 1.05f ? hex(0xd8cbb6) : mix(hex(0x5d7480), hex(0x6c8590), noise2(x * 40, z * 40, 100000, 8));
        edge = ex < ez ? ex : ez;
    } else if (t == ty) {
        o = hex(0xe6e2da);
        float r = k_sqrt(x * x + (z - 1) * (z - 1));
        if (r < 0.24f) return hex(0xfff8e8);
        o = plus(o, gain(hex(0x201c10), k_clamp(1.6f - r, 0, 1)));
        edge = ex < ez ? ex : ez;
    } else {
        int side = t == tx;                 /* side wall, else front or back */
        float a = side ? z : x;
        o = side ? hex(0xcfc9bd) : hex(0xd9d3c7);
        edge = side ? ez : ex;
        if (side && x < 0 && within(a, -0.2f, 2.0f) && within(y, -0.55f, 0.75f)) {
            /* daylight window */
            float m = k_abs(a - 0.9f);
            if (m > 1.03f || y < -0.48f || y > 0.68f || m < 0.03f) return hex(0xf4f1ea);
            return y < -0.12f + 0.12f * noise1(a * 5 + 20, 1000, 9) ? mix(hex(0x6d8f66), hex(0x8fae80), (y + 0.5f) * 2)
                                                                   : mix(hex(0xdcebf2), hex(0xa9cde4), y + 0.2f);
        }
        if (side && x > 0 && within(a, 1.0f, 1.95f) && y < 0.55f) {
            float d = k_abs(a - 1.475f);
            if (d > 0.41f || y > 0.49f) return hex(0xf0ece3);
            if (k_sqrt((a - 1.15f) * (a - 1.15f) + (y + 0.5f) * (y + 0.5f)) < 0.035f) return hex(0x6b6257);
            o = d > 0.28f || within(k_abs(y + 0.35f), 0, 0.05f) || y > 0.36f || y < -1.3f ? hex(0xb79a78) : hex(0xad8f6d);
            return o;
        }
        if (!side && z > 0) {
            if (within(k_abs(x - 1.3f), 0, 0.42f) && within(y, -0.1f, 0.5f)) {
                if (k_abs(x - 1.3f) > 0.39f || y < -0.07f || y > 0.47f) return hex(0x3a342e);
                float h = y + 0.07f, n = 0.16f + 0.18f * noise1(x * 6 + 50, 1000, 10);
                return h < n ? hex(0x2f5a66) : h < n + 0.09f ? hex(0xe08a5c) : hex(0xf3d9b0);
            }
            if (within(x, -1.9f, 1.9f) && within(y, -1.5f, -0.75f)) {   /* low cabinet */
                if (y > -0.79f) return hex(0x9c7450);
                float door = (x + 1.9f) / 0.76f, f = door - (float)floor_i(door);
                return f < 0.012f || f > 0.988f ? hex(0x55402e) : gain(hex(0x83603f), 0.95f + 0.1f * noise2(x * 4, y * 50, 100000, 11));
            }
        }
        if (y < -FLOOR + 0.1f) o = hex(0xf0ece3);
        if (ey < edge) edge = ey;
    }
    float light = 0.72f + 0.28f * k_clamp(edge / 0.9f, 0, 1);
    light *= 0.88f + 0.12f * k_clamp((2.6f - x) / 5.2f, 0, 1);      /* brighter by the window */
    return gain(o, light);
}

/* ---- Panorama painting -------------------------------------------------- */

static uint32_t *room_tex, *env_tex;
static float *sin_y, *cos_y;
static struct column *cols;
static int current, room_row, env_row;
static int fade;                            /* 0..256: how present the environment is */
static int room_first;                      /* paint first what will be seen first */
static int dawn;                            /* 0..256: brightness while starting up */
static uint64_t fade_at;

void env_init(int id, int immersion) {
    room_tex = kalloc(PW * PH * 4);
    env_tex = kalloc(PW * PH * 4);
    for (int i = 0; i < PW * PH; i++) room_tex[i] = 0xff0b1118;
    room_first = immersion < 100;
    sin_y = kalloc(PW * sizeof(float));
    cos_y = kalloc(PW * sizeof(float));
    cols = kalloc(PW * sizeof *cols);
    for (int x = 0; x < PW; x++) {
        float yaw = ((float)x + 0.5f) * TEXEL - K_PI;
        sin_y[x] = k_sin(yaw);
        cos_y[x] = k_cos(yaw);
    }
    room_row = 0;
    current = id;
    env_row = -1;
}

void env_select(int id) {
    if (id == current) return;
    current = id;
    env_row = PH + 1;                       /* fade out before repainting */
}

/* Rows are painted from the horizon outwards, where the user is looking. */
static int row_at(int i) { return i & 1 ? PH / 2 + i / 2 : PH / 2 - 1 - i / 2; }
static float row_pitch(int y) { return ((float)(PH / 2) - 0.5f - (float)y) * TEXEL; }

static int paint_room(uint64_t end) {
    while (room_row < PH && time_ms() < end) {
        int y = row_at(room_row++);
        float s = k_sin(row_pitch(y)), c = k_cos(row_pitch(y));
        uint32_t *o = room_tex + y * PW;
        for (int x = 0; x < PW; x++) o[x] = pack(room(sin_y[x] * c, s, cos_y[x] * c));
    }
    return room_row == PH;
}

static int paint_environment(uint64_t end) {
    if (env_row > PH) {                     /* the old one is still fading out */
        if (fade) return 0;
        env_row = -1;
    }
    if (env_row < 0) {
        for (int x = 0; x < PW; x++) column_setup(current, ((float)x + 0.5f) * TEXEL - K_PI, &cols[x]);
        env_row = 0;
    }
    if (env_row == PH) return 1;
    while (env_row < PH && time_ms() < end) {
        int y = row_at(env_row++);
        float p = row_pitch(y);
        uint32_t *o = env_tex + y * PW;
        for (int x = 0; x < PW; x++) o[x] = pack(environment(current, &cols[x], p, x, y));
    }
    if (env_row < PH) return 0;
    uart_puts("[env] ready: ");
    uart_puts(env_names[current]);
    uart_puts("\n");
    return 1;
}

int env_work(int budget_ms) {
    uint64_t now = time_ms(), end = now + (uint64_t)budget_ms;
    int step = i_clamp((int)(now - fade_at) * 256 / 500, 8, 64), changed = 0;
    fade_at = now;

    if (room_first && !paint_room(end)) return 0;
    int env_ready = paint_environment(end);
    if (!dawn && env_ready) fade = 256;     /* nothing on screen to fade from */
    if ((dawn || room_first || env_ready) && dawn < 256) { dawn = i_clamp(dawn + step, 0, 256); changed = 1; }

    int goal = env_ready ? 256 : 0;
    if (fade != goal) {
        fade = goal ? i_clamp(fade + step, 0, 256) : i_clamp(fade - step, 0, 256);
        changed = 1;
    }
    if (env_ready && room_row < PH && paint_room(end)) changed = 1;
    return changed;
}

/* ---- Drawing ------------------------------------------------------------ */

static inline uint32_t sample(const uint32_t *t, uint32_t u, int v) {
    uint32_t x = u >> 16 & (PW - 1), x1 = (x + 1) & (PW - 1), fu = u >> 8 & 255, fv = (uint32_t)v >> 8 & 255;
    const uint32_t *a = t + (v >> 16) * PW, *b = a + PW;
    uint32_t p = a[x], q = a[x1], r = b[x], s = b[x1];
    if (p == q && p == r && p == s) return p;
    uint32_t rb0 = ((p & 0xff00ff) * (256 - fu) + (q & 0xff00ff) * fu) >> 8 & 0xff00ff;
    uint32_t rb1 = ((r & 0xff00ff) * (256 - fu) + (s & 0xff00ff) * fu) >> 8 & 0xff00ff;
    uint32_t g0 = ((p & 0xff00) * (256 - fu) + (q & 0xff00) * fu) >> 8 & 0xff00;
    uint32_t g1 = ((r & 0xff00) * (256 - fu) + (s & 0xff00) * fu) >> 8 & 0xff00;
    return ((rb0 * (256 - fv) + rb1 * fv) >> 8 & 0xff00ff) | ((g0 * (256 - fv) + g1 * fv) >> 8 & 0xff00);
}

#define CELL 16
#define DISPLAY_NODES 82                    /* 1280 / CELL + 2 */
struct node { int32_t u, v, w; };           /* 16.16 texels, 16.16 weight * 256 */

static void node_at(const struct view *v, int x, int y, float limit, struct node *n) {
    struct vec3 d = view_ray(v, (float)x, (float)y);
    float yaw = k_atan2(d.x, d.z), pitch = k_atan2(d.y, k_sqrt(d.x * d.x + d.z * d.z));
    n->u = (int32_t)((yaw + K_PI) / TEXEL * 65536) - 32768;
    float row = k_clamp((float)(PH / 2) - pitch / TEXEL - 0.5f, 0, PH - 1.01f);
    n->v = (int32_t)(row * 65536);
    float w = k_clamp((limit - k_abs(yaw)) / DEG(20), 0, 1);
    n->w = (int32_t)(w * (float)fade * 65536);
}

void env_draw(const struct view *v, int immersion) {
    static struct node above[DISPLAY_NODES], below[DISPLAY_NODES];
    if (dawn == 0) {
        for (int y = 0; y < v->h; y++)
            for (int x = 0; x < v->w; x++) v->fb[y * v->stride + v->x0 + x] = 0x0b1118;
        return;
    }
    int cw = (v->w + CELL - 1) / CELL;
    float limit = DEG(200) * (float)immersion / 100;
    for (int i = 0; i <= cw; i++) node_at(v, i * CELL, 0, limit, &below[i]);

    for (int y0 = 0; y0 < v->h; y0 += CELL) {
        memcpy(above, below, sizeof above);
        for (int i = 0; i <= cw; i++) node_at(v, i * CELL, y0 + CELL, limit, &below[i]);
        for (int i = 0; i < cw; i++) {
            struct node a = above[i], b = above[i + 1], c = below[i], d = below[i + 1];
            /* unwrap around the back seam */
            const int32_t half = PW / 2 * 65536;
            #define NEAR(q) (int32_t)((q) - a.u > half ? (uint32_t)(q) - 2u * (uint32_t)half : a.u - (q) > half ? (uint32_t)(q) + 2u * (uint32_t)half : (uint32_t)(q))
            b.u = NEAR(b.u); c.u = NEAR(c.u); d.u = NEAR(d.u);
            #undef NEAR
            int xs = i * CELL, xe = xs + CELL < v->w ? xs + CELL : v->w;
            int ye = y0 + CELL < v->h ? CELL : v->h - y0;
            int none = !(a.w | b.w | c.w | d.w), all = a.w == 256 << 16 && b.w == a.w && c.w == a.w && d.w == a.w;
            for (int y = 0; y < ye; y++) {
                int32_t u = a.u + (c.u - a.u) / CELL * y, vv = a.v + (c.v - a.v) / CELL * y, w = a.w + (c.w - a.w) / CELL * y;
                int32_t ue = b.u + (d.u - b.u) / CELL * y, ve = b.v + (d.v - b.v) / CELL * y, we = b.w + (d.w - b.w) / CELL * y;
                int32_t du = (ue - u) / CELL, dv = (ve - vv) / CELL, dw = (we - w) / CELL;
                uint32_t *o = v->fb + (y0 + y) * v->stride + v->x0 + xs;
                for (int x = xs; x < xe; x++, u += du, vv += dv, w += dw, o++) {
                    if (all) { *o = sample(env_tex, (uint32_t)u, vv); continue; }
                    if (none) { *o = sample(room_tex, (uint32_t)u, vv); continue; }
                    uint32_t p = sample(room_tex, (uint32_t)u, vv), q = sample(env_tex, (uint32_t)u, vv), f = (uint32_t)w >> 16;
                    *o = (((p & 0xff00ff) * (256 - f) + (q & 0xff00ff) * f) >> 8 & 0xff00ff)
                       | (((p & 0xff00) * (256 - f) + (q & 0xff00) * f) >> 8 & 0xff00);
                }
            }
        }
    }
    for (int y = 0; dawn < 256 && y < v->h; y++)
        for (int x = 0; x < v->w; x++) {
            uint32_t *o = &v->fb[y * v->stride + v->x0 + x], f = (uint32_t)dawn, k = 256 - f;
            *o = (((*o & 0xff00ff) * f + 0x0b0018 * k) >> 8 & 0xff00ff) | (((*o & 0xff00) * f + 0x1100 * k) >> 8 & 0xff00);
        }
}
