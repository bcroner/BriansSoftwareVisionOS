/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Pictures made of three layers that the compositor places at different depths
   behind the window. The scenes are painted here; there are no image files. */
#include "shell.h"
#include "environment.h"
#include "kernel.h"
#include "klib.h"

#define LW 640
#define LH 344
#define SCENES 4

const struct rect photo_opening = { 32, BAR_H + 14, WIN_W - 64, 372 };

static const char *const names[SCENES] = { "Lighthouse", "Red Canyon", "City at Night", "Pine Forest" };
static struct texture layer[PHOTO_LAYERS];
static int scene = 0, painted = -1;

static uint32_t blend(uint32_t a, uint32_t b, float t) {
    uint32_t f = (uint32_t)(k_clamp(t, 0, 1) * 256);
    return 0xff000000u | (((a & 0xff00ff) * (256 - f) + (b & 0xff00ff) * f) >> 8 & 0xff00ff)
         | (((a & 0xff00) * (256 - f) + (b & 0xff00) * f) >> 8 & 0xff00);
}
static float ridge(float x, float freq, uint32_t seed) {
    return noise1(x * freq, 4096, seed) * 0.5f + noise1(x * freq * 2.1f, 4096, seed + 1) * 0.28f
         + noise1(x * freq * 4.3f, 4096, seed + 2) * 0.14f + noise1(x * freq * 9.1f, 4096, seed + 3) * 0.08f;
}
/* A conifer whose tip is at height top; returns 1 inside. */
static int conifer(float dx, float y, float top, float w) {
    float d = y - top;
    if (d < 0) return 0;
    float tier = d * 18, f = tier - (float)(int)tier;
    return k_abs(dx) < w * (d * 0.75f + 0.05f * f);
}

/* x and y run 0..1 across a layer, y downwards; 0 means see-through. The
   opening shows roughly the middle three quarters of each layer. */
static uint32_t paint(int s, int l, float x, float y) {
    float ax = (x - 0.5f) * 1.86f;          /* same scale as y */
    switch (s) {
    case 0:
        if (l == 0) {
            float d = k_sqrt((ax - 0.35f) * (ax - 0.35f) + (y - 0.40f) * (y - 0.40f));
            uint32_t c = blend(0xff27406e, 0xfff2a27c, y * 1.9f);
            if (y > 0.55f) {
                float w = noise2(x * 60, y * 240, 4096, 3), path = 1 - k_abs(ax - 0.35f) / (0.05f + (y - 0.55f) * 0.4f);
                return blend(blend(0xffb67f7c, 0xff1d3157, (y - 0.55f) * 3), 0xffffd9a8, k_clamp(path, 0, 1) * k_clamp((w - 0.35f) * 2, 0, 0.9f));
            }
            c = blend(c, 0xffffd2a0, 0.5f * k_clamp(1 - d * 2.2f, 0, 1));
            return blend(c, 0xfffff0d0, (0.075f - d) * 200);
        }
        if (l == 1) {
            float land = 0.66f - 0.20f * k_clamp(1 - k_abs(ax + 0.30f) * 2.0f, 0, 1) - 0.07f * ridge(x, 14, 5);
            float t = ax + 0.30f;
            if (y > 0.20f && y < 0.56f && k_abs(t) < 0.026f + (y - 0.2f) * 0.045f)
                return (int)((y - 0.2f) / 0.06f) & 1 ? (t < 0 ? 0xffb8503f : 0xff8e3a30) : t < 0 ? 0xfff3ece0 : 0xffc9beb4;
            if (y > 0.155f && y <= 0.20f && k_abs(t) < 0.022f) return 0xffffe08a;
            if (y > 0.115f && y <= 0.155f && k_abs(t) < 0.03f * (y - 0.105f) / 0.05f) return 0xff5b2a26;
            if (y > land && y < 0.80f - 0.25f * k_clamp(ax - 0.1f, 0, 1)) return blend(0xff5a5348, 0xff29323a, (y - land) * 5 + 0.3f * noise2(x * 50, y * 60, 4096, 8));
            return 0;
        }
        return y > 0.86f - 0.12f * ridge(x, 7, 12) - 0.16f * k_clamp(k_abs(ax) - 0.35f, 0, 1)
             ? blend(0xff1c2a24, 0xff0c1414, (y - 0.7f) * 3 + 0.4f * noise2(x * 140, y * 30, 4096, 13)) : 0;
    case 1:
        if (l == 0) {
            float mesa = 0.52f - 0.10f * (float)(int)(ridge(x, 5, 20) * 4) / 3;
            if (y < mesa) return blend(0xff4f93cf, 0xfff4e3c4, y * 1.9f);
            return blend(0xffc78a72, 0xffb06a50, (float)((int)(y * 60) % 5) * 0.25f);
        }
        {
            /* walls on both sides, leaning towards the viewer in the near layer */
            float gap = l == 1 ? 0.36f + 0.10f * ridge(y, 5, 24) - y * 0.14f : 0.62f + 0.10f * ridge(y, 7, 28) - y * 0.10f;
            float side = ax < 0 ? 0 : 40;
            float top = (l == 1 ? 0.20f : 0.06f) + 0.12f * ridge(x, 9, 30);
            if (y > top && k_abs(ax) > gap + 0.05f * noise1(y * 22 + side, 4096, 26)) {
                float strata = noise1(y * 34 + x * 3 + side, 4096, 27);
                uint32_t c = l == 1 ? blend(0xffc5603a, 0xff8c3a26, strata) : blend(0xff8a3b24, 0xff4a1d16, strata);
                return blend(c, l == 1 ? 0xffe99a62 : 0xffb8583a, ax > 0 ? 0.35f * noise2(x * 40, y * 12, 4096, 29) : 0);
            }
            float floor_y = l == 1 ? 0.78f - 0.04f * ridge(x, 8, 31) : 0.92f - 0.05f * ridge(x, 10, 32);
            return y > floor_y ? blend(l == 1 ? 0xffd08a5c : 0xff7a4630, 0xff4a2a20, (y - floor_y) * 4) : 0;
        }
    case 2:
        if (l == 0) {
            float d = k_sqrt((ax + 0.42f) * (ax + 0.42f) + (y - 0.26f) * (y - 0.26f));
            uint32_t c = blend(0xff0b1030, 0xff4a3868, y * 1.4f);
            c = blend(c, 0xff8a86b8, 0.35f * k_clamp(1 - d * 3, 0, 1));
            return blend(c, 0xfff6f0dc, (0.06f - d) * 200);
        }
        {
            float cell = l == 1 ? 15 : 9, p = x * cell;
            int b = (int)p;
            float f = p - (float)b, hgt = noise1((float)b, 4096, 40 + (uint32_t)l), roof = l == 1 ? 0.62f - 0.36f * hgt : 0.88f - 0.36f * hgt;
            if (f < 0.05f || y < roof) return 0;
            uint32_t wall = l == 1 ? blend(0xff2a2c52, 0xff1a1c38, hgt) : 0xff0d0f1e;
            float wx = f * (l == 1 ? 7 : 9), wy = (y - roof) * (l == 1 ? 34 : 26);
            int ix = (int)wx, iy = (int)wy;
            if (wx - (float)ix > 0.35f && wy - (float)iy > 0.4f && wx - (float)ix < 0.85f && wy - (float)iy < 0.85f && iy > 0 &&
                noise1((float)(ix + iy * 31 + b * 977), 65536, 44) > (l == 1 ? 0.55f : 0.62f))
                return noise1((float)(ix * 7 + iy * 13 + b), 4096, 45) > 0.7f ? 0xff9fd0ff : 0xffffcf7a;
            return wall;
        }
    default:
        if (l == 0) {
            float m = 0.50f - 0.20f * ridge(x, 6, 60);
            if (y < m) return blend(0xff8fb8c6, 0xfff0ead2, y * 2.2f);
            return blend(0xff7fa3a4, 0xffcfd9cc, (y - m) * 2.4f);
        }
        {
            int n = l == 1 ? 26 : 9;
            float p = x * (float)n, w = l == 1 ? 0.22f : 0.30f;
            uint32_t near = l == 1 ? 0xff3f6b62 : 0xff16302c;
            for (int k = -2; k <= 2; k++) {
                int i = (int)p + k;
                float r = noise1((float)(i + 50), 4096, 61 + (uint32_t)l), cx = ((float)i + 0.2f + 0.6f * r) / (float)n;
                if (l == 2 && k_abs(cx - 0.5f) < 0.17f) continue;       /* a clearing */
                float top = l == 1 ? 0.36f + 0.20f * r : 0.08f + 0.26f * r;
                if (conifer((x - cx) * 1.86f, y, top, w)) return blend(near, l == 1 ? 0xff7fa39a : 0xff24463c, (y - top) * (l == 1 ? 1.4f : 0.6f));
            }
            float ground = l == 1 ? 0.78f : 0.90f;
            return y > ground - 0.05f * ridge(x, 9, 66) ? blend(l == 1 ? 0xff86a58a : 0xff28483a, 0xff14281f, (y - ground) * 5) : 0;
        }
    }
}

/* Average four samples, premultiplied. */
static uint32_t soft(int l, int x, int y) {
    uint32_t rb = 0, g = 0, a = 0;
    for (int i = 0; i < 4; i++) {
        uint32_t c = paint(scene, l, ((float)x + (i & 1 ? 0.75f : 0.25f)) / LW, ((float)y + (i & 2 ? 0.75f : 0.25f)) / LH);
        if (!c) continue;
        rb += c & 0xff00ff;
        g += c >> 8 & 0xff;
        a += 255;
    }
    return a / 4 << 24 | (rb >> 2 & 0xff00ff) | g / 4 << 8;
}

static int far_apart(uint32_t a, uint32_t b) {
    int d = 0;
    for (int s = 0; s < 32; s += 8) {
        int c = (int)(a >> s & 255) - (int)(b >> s & 255);
        d += c < 0 ? -c : c;
    }
    return d > 60;
}

static void paint_layer(int l, uint32_t *px) {
    for (int y = 0; y < LH; y++)
        for (int x = 0; x < LW; x++) px[y * LW + x] = paint(scene, l, ((float)x + 0.5f) / LW, ((float)y + 0.5f) / LH);
    /* Four samples cost four times as much, so only outlines get them. */
    for (int y = 0; y + 1 < LH; y++)
        for (int x = 0; x + 1 < LW; x++) {
            uint32_t *p = px + y * LW + x;
            if (far_apart(p[0], p[1]) || far_apart(p[0], p[LW])) *p = soft(l, x, y);
        }
}

struct texture *photos_layers(void) {
    if (painted == scene) return layer;
    painted = scene;
    for (int l = 0; l < PHOTO_LAYERS; l++) {
        if (!layer[l].full.px) {
            layer[l].full = (struct surface){ kalloc(LW * LH * 4), LW, LH };
            layer[l].half = (struct surface){ kalloc(LW * LH), LW / 2, LH / 2 };
        }
        paint_layer(l, layer[l].full.px);
        texture_halve(&layer[l]);
    }
    return layer;
}

void photos_draw(struct ui *u) {
    char t[40];
    gfx_hole(u->s, photo_opening, 14);
    if (ui_button(u, (struct rect){ 32, WIN_H - 70, 130, 46 }, "Previous", 0)) scene = (scene + SCENES - 1) % SCENES;
    if (ui_button(u, (struct rect){ 174, WIN_H - 70, 130, 46 }, "Next", 0)) scene = (scene + 1) % SCENES;
    gfx_text(u->s, F_BOLD, 328, WIN_H - 58, names[scene], C_TEXT);
    kfmt(t, sizeof t, "%d of %d", scene + 1, SCENES);
    gfx_text(u->s, F_BODY, WIN_W - 32 - gfx_width(F_BODY, t), WIN_H - 58, t, C_DIM);
}
