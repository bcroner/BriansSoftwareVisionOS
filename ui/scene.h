/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* The 3D part of the compositor. World units are metres; x is right, y is up
   and z is forward. */
#ifndef BV_SCENE_H
#define BV_SCENE_H

#include "gfx.h"

struct vec3 { float x, y, z; };
static inline struct vec3 v3(float x, float y, float z) { return (struct vec3){ x, y, z }; }
static inline struct vec3 v3_add(struct vec3 a, struct vec3 b) { return v3(a.x + b.x, a.y + b.y, a.z + b.z); }
static inline struct vec3 v3_sub(struct vec3 a, struct vec3 b) { return v3(a.x - b.x, a.y - b.y, a.z - b.z); }
static inline struct vec3 v3_mul(struct vec3 a, float k) { return v3(a.x * k, a.y * k, a.z * k); }
static inline float v3_dot(struct vec3 a, struct vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static inline struct vec3 v3_cross(struct vec3 a, struct vec3 b) {
    return v3(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
}
struct vec3 v3_norm(struct vec3 a);
struct vec3 dir_from(float yaw, float pitch);

struct quad { struct vec3 c, u, v; };       /* centre and half-extents */
struct quad quad_facing(struct vec3 eye, struct vec3 centre, float half_w, float half_h);

struct view {                               /* one eye */
    uint32_t *fb; int stride, x0, w, h;
    float focal, yaw, pitch;
    struct vec3 eye, right, up, fwd;
};
void view_setup(struct view *v, struct vec3 head, float yaw, float pitch, float eye_offset);
struct vec3 view_ray(const struct view *v, float px, float py);     /* not normalised */
int view_project(const struct view *v, struct vec3 p, float *px, float *py);

/* Ray against quad: 1 if hit, with a and b in -1..1 and t along the ray. */
int quad_hit(const struct quad *q, struct vec3 eye, struct vec3 dir, float *a, float *b, float *t);

struct texture { struct surface full, half; };
void texture_halve(struct texture *t);      /* rebuild the half-size level */

/* Draw a textured quad. If window is given, only pixels seen through it. */
void draw_quad(const struct view *v, const struct quad *q, const struct texture *t,
               const struct quad *window);
void draw_dot(const struct view *v, struct vec3 p, float radius_px, uint32_t rgb, int filled);

#endif
