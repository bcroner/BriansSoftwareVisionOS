/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* The headset's side of the link to BriansSoftwareWatchOS. */
#ifndef BV_WATCH_H
#define BV_WATCH_H

#include "shell.h"

void watch_start(void);
void watch_poll(void);                      /* every pass of the main loop */

void watch_draw(struct ui *u);
void watch_key(int key);
int watch_typing(void);
int watch_tick(void);

#endif
