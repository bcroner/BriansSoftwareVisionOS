/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef BV_INPUT_H
#define BV_INPUT_H

/* Keys above the ASCII range. */
enum {
    KEY_UP = 0x100, KEY_DOWN, KEY_LEFT, KEY_RIGHT, KEY_HOME, KEY_PGUP, KEY_PGDN
};
#define KEY_ESC 27
#define KEY_BKSP 8

enum input_kind {
    IN_KEY,         /* a: key */
    IN_POINT,       /* a, b: absolute position, 0..32767 */
    IN_MOVE,        /* a, b: relative motion */
    IN_PINCH,       /* a: 1 pressed, 0 released */
    IN_DIAL         /* a: detents, positive away from the user */
};
struct input_event { enum input_kind kind; int a, b; };

void input_init(void);
int input_poll(struct input_event *ev);     /* 1 if an event was returned */

#endif
