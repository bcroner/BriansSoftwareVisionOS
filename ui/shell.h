/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef BV_SHELL_H
#define BV_SHELL_H

#include "gfx.h"
#include "input.h"
#include "scene.h"

#define WIN_W 800
#define WIN_H 520
#define BAR_H 46                            /* title bar */

/* Colours */
#define C_TEXT   0xfff1f4f8
#define C_DIM    0xff9fb0c2
#define C_ACCENT 0xffffb454
#define C_INK    0xff1a1206                 /* text on the accent colour */
#define C_PANEL  0xe6121a24
#define C_FIELD  0xff0b1118
#define C_RAISED 0xff243140
#define C_HOT    0xff35485c

/* Immediate-mode UI: an app redraws its whole window, and each control reports
   whether it is looked at and whether it was pinched during this pass. */
#define UI_ZONES 96
struct ui {
    struct surface *s;
    int gx, gy;                             /* gaze in window pixels, or -1 */
    int pinch;                              /* cleared by the control that takes it */
    int nzones;
    struct rect zones[UI_ZONES];
};
enum { ZONE_HOT = 1, ZONE_PINCHED = 2 };
int ui_zone(struct ui *u, struct rect r);
int ui_button(struct ui *u, struct rect r, const char *label, int primary);
/* Name a control for the watch. zone is what ui_zone() returned for it. */
void ui_label(struct ui *u, int zone, const char *name);

enum app_id { APP_HOME, APP_WEB, APP_PHOTOS, APP_ENVIRONMENTS, APP_NOTES, APP_WATCH, APP_SETTINGS, APP_COUNT };

struct app {
    const char *name;
    void (*draw)(struct ui *u);
    void (*key)(int key);                   /* only while typing() is true */
    int (*typing)(void);
    void (*dial)(int detents);
    int (*tick)(void);                      /* 1 if the window needs redrawing */
};
extern const struct app apps[APP_COUNT];

void shell_init(void);
void shell_event(const struct input_event *ev);
void shell_tick(void);

/* For the apps */
void shell_open(enum app_id id);
void shell_redraw(enum app_id id);
void shell_set_immersion(int percent);
void shell_toggle_stereo(void);
void shell_recenter(void);
void shell_shutdown(void);
void shell_banner(const char *title, const char *body);     /* shown for a few seconds */
void shell_remote(const char *press);       /* from the watch */
void shell_looking_at(const char **window, const char **control);   /* "" if nothing */

/* Photos: the scene shown behind the window opening. */
#define PHOTO_LAYERS 3
extern const struct rect photo_opening;
struct texture *photos_layers(void);

#endif
