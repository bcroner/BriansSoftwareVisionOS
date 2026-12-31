/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* What surrounds the windows: a simulated passthrough room, and procedurally
   painted environments that cover it as immersion goes up. */
#ifndef BV_ENVIRONMENT_H
#define BV_ENVIRONMENT_H

#include "scene.h"

#define ENV_COUNT 4
extern const char *const env_names[ENV_COUNT];

void env_init(int id, int immersion_percent);
void env_select(int id);
/* Paint more of the panoramas for up to budget_ms and advance the cross-fade.
   Returns 1 if the picture changed. */
int env_work(int budget_ms);
void env_draw(const struct view *v, int immersion_percent);
uint32_t env_pixel(int id, float yaw, float pitch);     /* for previews */

/* Shared by the photo generator. Both return 0..1. */
float noise1(float x, int period, uint32_t seed);
float noise2(float x, float y, int period, uint32_t seed);

#endif
