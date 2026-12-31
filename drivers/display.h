/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef BV_DISPLAY_H
#define BV_DISPLAY_H

#include <stdint.h>

#define DISPLAY_W 1280
#define DISPLAY_H 720

/* Returns 0 if a ramfb device is present. The OS still runs without one. */
int display_init(void);
uint32_t *display_backbuffer(void);
void display_present(void);

#endif
