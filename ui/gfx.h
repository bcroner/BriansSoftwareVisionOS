/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* 2D drawing into window surfaces. Pixels are premultiplied ARGB; colours
   passed in are ordinary (non-premultiplied) ARGB. */
#ifndef BV_GFX_H
#define BV_GFX_H

#include <stdint.h>

struct surface { uint32_t *px; int w, h; };
struct rect { int x, y, w, h; };

enum font { F_BODY, F_BOLD, F_TITLE, F_HUGE };

extern const uint8_t font_blob[];

void gfx_clip(struct rect r);               /* w == 0 removes the clip */
void gfx_clear(struct surface *s);
void gfx_rrect(struct surface *s, struct rect r, int radius, uint32_t argb);
void gfx_hole(struct surface *s, struct rect r, int radius);    /* cut to transparent */
int gfx_textn(struct surface *s, enum font f, int x, int y, const char *t, int n, uint32_t argb);
int gfx_text(struct surface *s, enum font f, int x, int y, const char *t, uint32_t argb);
int gfx_widthn(enum font f, const char *t, int n);
int gfx_width(enum font f, const char *t);
int gfx_height(enum font f);
int gfx_advance16(enum font f, char c);     /* in sixteenths of a pixel */

#endif
