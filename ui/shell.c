/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Window management, head and gaze tracking, and the frame loop. */
#include "shell.h"
#include "display.h"
#include "environment.h"
#include "kernel.h"
#include "klib.h"
#include "store.h"
#include "uart.h"
#include "watch.h"

#define HALF_IPD 0.0315f                    /* 63 mm between the eyes */
#define WIN_DIST 1.6f
#define PX_PER_M 470.0f                     /* close to 1:1 at WIN_DIST */
#define PITCH_MAX DEG(40)

struct window {
    int open, dirty, order;
    float yaw, pitch, dist;                 /* around anchor */
    struct vec3 anchor;
    struct quad quad;
    struct texture tex;
    struct ui ui;
    int hot;
};

static struct window win[APP_COUNT];
static int active = -1, order_seq;
static int have_display, frame_dirty = 1;

static struct vec3 head;
static float yaw, pitch, yaw_goal, pitch_goal;
static float gaze_x, gaze_y;                /* pixels within one eye's view */
static int gaze_shown;
static int pinned;                          /* gaze is held on a world point (keyboard) */
static struct vec3 pin;

static int gaze_win = -1;                   /* window under the gaze */
static struct vec3 gaze_point;
static enum { DRAG_NONE, DRAG_WINDOW, DRAG_HEAD } drag;
static int drag_win;

static char label[44];                      /* the control under the gaze */
static int label_win = -1;

#define BANNER_W 620
#define BANNER_H 84
static struct surface banner;
static uint64_t banner_until;
static float drag_yaw, drag_pitch, last_x, last_y;

/* ---- Views -------------------------------------------------------------- */

static struct view eye_view(int eye) {      /* -1 left, 0 between, 1 right */
    struct view v;
    v.fb = display_backbuffer();
    v.stride = DISPLAY_W;
    v.w = saved.stereo ? DISPLAY_W / 2 : DISPLAY_W;
    v.h = DISPLAY_H;
    v.x0 = eye > 0 ? DISPLAY_W / 2 : 0;
    view_setup(&v, head, yaw, pitch, (float)eye * HALF_IPD);
    return v;
}

static void place(struct window *w) {
    struct vec3 c = v3_add(w->anchor, v3_mul(dir_from(w->yaw, w->pitch), w->dist));
    w->quad = quad_facing(w->anchor, c, WIN_W * 0.5f / PX_PER_M, WIN_H * 0.5f / PX_PER_M);
}

static struct vec3 window_point(const struct window *w, float x, float y) {
    float a = x / WIN_W * 2 - 1, b = 1 - y / WIN_H * 2;
    return v3_add(w->quad.c, v3_add(v3_mul(w->quad.u, a), v3_mul(w->quad.v, b)));
}

/* Windows from back to front: far ones first, then by when they were last used. */
static int stacking(int out[APP_COUNT]) {
    int n = 0;
    for (int i = 0; i < APP_COUNT; i++) {
        if (!win[i].open) continue;
        int j = n++;
        for (; j > 0; j--) {
            const struct window *a = &win[out[j - 1]], *b = &win[i];
            float d = a->dist - b->dist;
            if (d > 0.02f || (d > -0.02f && a->order < b->order)) break;
            out[j] = out[j - 1];
        }
        out[j] = i;
    }
    return n;
}

static float angle_diff(float a, float b) {
    float d = a - b;
    while (d > K_PI) d -= 2 * K_PI;
    while (d < -K_PI) d += 2 * K_PI;
    return d;
}

/* ---- Gaze --------------------------------------------------------------- */

static int zone_at(const struct ui *u, int x, int y) {
    for (int i = u->nzones - 1; i >= 0; i--) {
        const struct rect *r = &u->zones[i];
        if (x >= r->x && x < r->x + r->w && y >= r->y && y < r->y + r->h) return i;
    }
    return -1;
}

static void update_gaze(void) {
    struct view v = eye_view(0);
    if (pinned) view_project(&v, pin, &gaze_x, &gaze_y);
    gaze_x = k_clamp(gaze_x, 0, (float)v.w - 1);
    gaze_y = k_clamp(gaze_y, 0, (float)v.h - 1);
    /* A pinned gaze holds even while the head is still turning towards it. */
    struct vec3 ray = pinned ? v3_sub(pin, v.eye) : view_ray(&v, gaze_x, gaze_y);

    int order[APP_COUNT], n = stacking(order), found = -1, wx = -1, wy = -1;
    gaze_point = v3_add(v.eye, v3_mul(ray, 3));
    for (int i = n - 1; i >= 0 && gaze_shown; i--) {
        float a, b, t;
        if (!quad_hit(&win[order[i]].quad, v.eye, ray, &a, &b, &t)) continue;
        found = order[i];
        gaze_point = v3_add(v.eye, v3_mul(ray, t));
        wx = (int)((a + 1) * 0.5f * WIN_W);
        wy = (int)((1 - b) * 0.5f * WIN_H);
        break;
    }
    gaze_win = found;
    for (int i = 0; i < APP_COUNT; i++) {
        struct window *w = &win[i];
        if (!w->open) continue;
        w->ui.gx = i == found ? wx : -1;
        w->ui.gy = i == found ? wy : -1;
        int hot = zone_at(&w->ui, w->ui.gx, w->ui.gy);
        if (hot != w->hot) w->dirty = 1;
    }
}

int ui_zone(struct ui *u, struct rect r) {
    if (u->nzones < UI_ZONES) u->zones[u->nzones++] = r;
    if (u->gx < r.x || u->gx >= r.x + r.w || u->gy < r.y || u->gy >= r.y + r.h) return 0;
    if (!u->pinch) return ZONE_HOT;
    u->pinch = 0;
    return ZONE_HOT | ZONE_PINCHED;
}

void ui_label(struct ui *u, int zone, const char *name) {
    if (!zone) return;
    int n = 0;
    for (; name[n] && n < (int)sizeof label - 1; n++) label[n] = name[n] == '|' ? '/' : name[n];
    label[n] = 0;
    label_win = (int)((struct window *)((char *)u - offsetof(struct window, ui)) - win);
}

int ui_button(struct ui *u, struct rect r, const char *label, int primary) {
    int z = ui_zone(u, r);
    gfx_rrect(u->s, r, 10, primary ? (z ? 0xffffcb85 : C_ACCENT) : z ? C_HOT : C_RAISED);
    ui_label(u, z, label);
    int w = gfx_width(F_BOLD, label);
    gfx_text(u->s, F_BOLD, r.x + (r.w - w) / 2, r.y + (r.h - gfx_height(F_BOLD)) / 2, label, primary ? C_INK : C_TEXT);
    return z & ZONE_PINCHED;
}

/* ---- Windows ------------------------------------------------------------ */

static const struct rect close_box = { WIN_W - 46, 9, 32, 32 };

/* Keyboard users start afresh in each window; a pointer stays where it is. */
static void unpin(void) {
    if (pinned) gaze_shown = 0;
    pinned = 0;
}

static void close_window(int id) {
    win[id].open = 0;
    if (active == id) {
        active = -1;
        for (int i = 0; i < APP_COUNT; i++)
            if (win[i].open && (active < 0 || win[i].order > win[active].order)) active = i;
        if (active >= 0) win[active].dirty = 1;
    }
    unpin();
    frame_dirty = 1;
}

static void draw_window(int id) {
    struct window *w = &win[id];
    struct ui *u = &w->ui;
    u->s = &w->tex.full;
    for (int pass = 0; pass < 3 && w->open; pass++) {
        int pinch = u->pinch;
        w->dirty = 0;
        u->nzones = 0;
        if (label_win == id) { label[0] = 0; label_win = -1; }
        gfx_clip((struct rect){ 0, 0, 0, 0 });
        gfx_clear(u->s);
        int on = id == active;
        gfx_rrect(u->s, (struct rect){ 2, 2, WIN_W - 4, WIN_H - 4 }, 20, on ? 0xff5d6f82 : 0xff344250);
        gfx_hole(u->s, (struct rect){ 4, 4, WIN_W - 8, WIN_H - 8 }, 18);
        gfx_rrect(u->s, (struct rect){ 4, 4, WIN_W - 8, WIN_H - 8 }, 18, C_PANEL);
        gfx_text(u->s, F_BOLD, 24, 13, apps[id].name, on ? C_TEXT : C_DIM);
        /* grip */
        for (int i = 0; i < 3; i++) gfx_rrect(u->s, (struct rect){ WIN_W / 2 - 14 + i * 12, 22, 5, 5 }, 2, C_DIM);
        int z = ui_zone(u, close_box);
        ui_label(u, z, "Close");
        if (z) gfx_rrect(u->s, close_box, 16, C_HOT);
        gfx_text(u->s, F_BOLD, close_box.x + 11, close_box.y + 4, "x", z ? C_TEXT : C_DIM);
        if (z & ZONE_PINCHED) { close_window(id); return; }
        apps[id].draw(u);
        gfx_clip((struct rect){ 0, 0, 0, 0 });
        w->hot = zone_at(u, u->gx, u->gy);
        /* a pinch changed something: draw the result as well */
        if (!pinch && !w->dirty) break;
        u->pinch = 0;
    }
    texture_halve(&w->tex);
    frame_dirty = 1;
}

void shell_redraw(enum app_id id) { win[id].dirty = 1; }

static void focus(int id) {
    if (active != id) {
        if (active >= 0) win[active].dirty = 1;
        win[id].dirty = 1;
        active = id;
    }
    win[id].order = ++order_seq;
    frame_dirty = 1;
}

void shell_open(enum app_id id) {
    struct window *w = &win[id];
    if (!w->open) {
        /* Nearest free spot around the direction the user is facing. */
        static const float spots[] = { 0, 1.12f, -1.12f, 2.24f, -2.24f, 3.14f };
        unsigned i = 0;
        for (; i < sizeof spots / sizeof *spots - 1; i++) {
            int taken = 0;
            for (int o = 0; o < APP_COUNT; o++)
                if (win[o].open && k_abs(angle_diff(win[o].yaw, yaw_goal + spots[i])) < 0.95f) taken = 1;
            if (!taken) break;
        }
        w->anchor = head;
        w->yaw = angle_diff(yaw_goal + spots[i], 0);
        w->pitch = 0;
        w->dist = WIN_DIST;
        w->open = 1;
        w->hot = -1;
        w->ui.gx = w->ui.gy = -1;
        w->ui.pinch = 0;
        w->dirty = 1;
        place(w);
        char msg[64];
        kfmt(msg, sizeof msg, "[shell] open %s\n", apps[id].name);
        uart_puts(msg);
    }
    focus(id);
    /* Turn towards it, the short way round. */
    yaw_goal = yaw + angle_diff(w->yaw, yaw);
    pitch_goal = k_clamp(w->pitch, -PITCH_MAX, PITCH_MAX);
    unpin();
}

/* ---- Commands ----------------------------------------------------------- */

static void turn(float dy, float dp) {
    yaw_goal += dy;
    pitch_goal = k_clamp(pitch_goal + dp, -PITCH_MAX, PITCH_MAX);
}

static void lean(float right, float forward) {
    struct vec3 r = v3(k_cos(yaw), 0, -k_sin(yaw)), f = v3(k_sin(yaw), 0, k_cos(yaw));
    head = v3_add(head, v3_add(v3_mul(r, right), v3_mul(f, forward)));
    head.x = k_clamp(head.x, -0.5f, 0.5f);
    head.z = k_clamp(head.z, -0.5f, 0.5f);
    frame_dirty = 1;
}

void shell_set_immersion(int pc) {
    saved.immersion = (uint32_t)i_clamp(pc, 0, 100);
    store_touch();
    if (win[APP_ENVIRONMENTS].open) win[APP_ENVIRONMENTS].dirty = 1;
    frame_dirty = 1;
}

void shell_toggle_stereo(void) {
    float k = saved.stereo ? 2.0f : 0.5f;
    saved.stereo = !saved.stereo;
    gaze_x *= k;
    store_touch();
    uart_puts(saved.stereo ? "[shell] stereo on\n" : "[shell] stereo off\n");
    if (win[APP_SETTINGS].open) win[APP_SETTINGS].dirty = 1;
    frame_dirty = 1;
}

/* Bring every window along so the last one used is straight ahead. */
void shell_recenter(void) {
    float from = active >= 0 ? win[active].yaw : yaw;
    head = v3(0, 0, 0);
    yaw = yaw_goal = pitch = pitch_goal = 0;
    for (int i = 0; i < APP_COUNT; i++) {
        struct window *w = &win[i];
        w->anchor = head;
        w->yaw = angle_diff(w->yaw, from);
        if (i == active) { w->pitch = 0; w->dist = WIN_DIST; }
        if (w->open) place(w);
    }
    pinned = 0;
    frame_dirty = 1;
}

void shell_shutdown(void) {
    store_flush();
    uart_puts("[shell] shutting down\n");
    system_off();
}

/* ---- The watch ---------------------------------------------------------- */

void shell_banner(const char *title, const char *body) {
    struct rect all = { 0, 0, BANNER_W, BANNER_H }, in = { 2, 2, BANNER_W - 4, BANNER_H - 4 };
    uart_puts("[shell] banner: ");
    uart_puts(title);
    uart_puts("\n");
    if (!have_display) return;
    gfx_clip((struct rect){ 0, 0, 0, 0 });
    gfx_clear(&banner);
    gfx_rrect(&banner, all, 22, C_ACCENT);
    gfx_rrect(&banner, in, 20, 0xff121a24);
    gfx_clip((struct rect){ 24, 0, BANNER_W - 48, BANNER_H });
    gfx_text(&banner, F_BOLD, 24, 14, title, C_ACCENT);
    gfx_text(&banner, F_BODY, 24, 43, body, C_TEXT);
    gfx_clip((struct rect){ 0, 0, 0, 0 });
    banner_until = time_ms() + 5000;
    frame_dirty = 1;
}

void shell_looking_at(const char **window, const char **control) {
    *window = active >= 0 ? apps[active].name : "";
    *control = label_win >= 0 && win[label_win].open && gaze_win == label_win ? label : "";
}

static void step_zone(int dir) {
    if (active < 0) { shell_open(APP_HOME); return; }
    struct window *w = &win[active];
    if (w->dirty) draw_window(active);
    if (active < 0 || !w->ui.nzones) return;
    int n = w->ui.nzones, z = pinned || w->ui.gx >= 0 ? w->hot : -1;
    /* zone 0 is the close box: visit it last */
    if (z < 0) z = dir > 0 ? (n > 1 ? 1 : 0) : 0;
    else z = (z + dir + n) % n;
    struct rect r = w->ui.zones[z];
    pin = window_point(w, (float)r.x + (float)r.w * 0.5f, (float)r.y + (float)r.h * 0.5f);
    pinned = gaze_shown = 1;
    struct vec3 d = v3_sub(pin, head);
    float py = k_atan2(d.x, d.z), pp = k_atan2(d.y, k_sqrt(d.x * d.x + d.z * d.z));
    if (k_abs(angle_diff(py, yaw)) > DEG(32) || k_abs(pp - pitch) > DEG(20)) {
        yaw_goal = yaw + angle_diff(w->yaw, yaw);
        pitch_goal = k_clamp(w->pitch, -PITCH_MAX, PITCH_MAX);
    }
    update_gaze();
    if (w->dirty) draw_window(active);      /* so the next key sees this one's effect */
    frame_dirty = 1;
}

static void pinch_down(void) {
    update_gaze();
    last_x = gaze_x;
    last_y = gaze_y;
    if (gaze_win < 0) { drag = DRAG_HEAD; return; }
    struct window *w = &win[gaze_win];
    focus(gaze_win);
    if (w->ui.gy < BAR_H && zone_at(&w->ui, w->ui.gx, w->ui.gy) < 0) {
        struct view v = eye_view(0);
        struct vec3 d = view_ray(&v, gaze_x, gaze_y);
        drag = DRAG_WINDOW;
        drag_win = gaze_win;
        w->anchor = head;
        struct vec3 c = v3_sub(w->quad.c, head);
        w->dist = k_sqrt(v3_dot(c, c));
        w->yaw = k_atan2(c.x, c.z);
        w->pitch = k_atan2(c.y, k_sqrt(c.x * c.x + c.z * c.z));
        drag_yaw = w->yaw - k_atan2(d.x, d.z);
        drag_pitch = w->pitch - k_atan2(d.y, k_sqrt(d.x * d.x + d.z * d.z));
        return;
    }
    w->ui.pinch = 1;
    w->dirty = 1;
}

static void pinch_once(void) {
    pinch_down();
    drag = DRAG_NONE;
    if (gaze_win >= 0 && win[gaze_win].dirty) draw_window(gaze_win);
}

static void gaze_moved(void) {
    gaze_shown = 1;
    pinned = 0;
    frame_dirty = 1;
    if (drag == DRAG_HEAD) {
        float k = DEG(80) / (float)(saved.stereo ? DISPLAY_W / 2 : DISPLAY_W);
        turn(-(gaze_x - last_x) * k * 1.5f, (gaze_y - last_y) * k * 1.5f);
        yaw = yaw_goal;
        pitch = pitch_goal;
    } else if (drag == DRAG_WINDOW) {
        struct view v = eye_view(0);
        struct vec3 d = view_ray(&v, gaze_x, gaze_y);
        struct window *w = &win[drag_win];
        w->yaw = angle_diff(k_atan2(d.x, d.z) + drag_yaw, 0);
        w->pitch = k_clamp(k_atan2(d.y, k_sqrt(d.x * d.x + d.z * d.z)) + drag_pitch, DEG(-50), DEG(50));
        place(w);
    }
    last_x = gaze_x;
    last_y = gaze_y;
}

static void dial(int n) {
    /* A pushed window shrinks away from under the gaze, so one scrolling motion
       stays with whatever it started on. */
    enum { ON_SCENERY, ON_BAR, ON_APP };
    static int target, id;
    static uint64_t last;
    uint64_t now = time_ms();
    if (now - last > 600 || drag == DRAG_WINDOW || (target != ON_SCENERY && !win[id].open)) {
        id = drag == DRAG_WINDOW ? drag_win : gaze_win;
        target = id < 0 ? ON_SCENERY : drag == DRAG_WINDOW || win[id].ui.gy < BAR_H ? ON_BAR
               : apps[id].dial ? ON_APP : ON_SCENERY;
    }
    last = now;
    if (target == ON_BAR) {
        struct window *w = &win[id];
        w->dist = k_clamp(w->dist + 0.1f * (float)n, 0.8f, 4);
        place(w);
        frame_dirty = 1;
    } else if (target == ON_APP) {
        apps[id].dial(n);
        win[id].dirty = 1;
    } else shell_set_immersion((int)saved.immersion + 5 * n);
}

static void key(int k) {
    if (active >= 0 && apps[active].typing && apps[active].typing()) {
        apps[active].key(k);
        win[active].dirty = 1;
        return;
    }
    switch (k >= 'A' && k <= 'Z' ? k + 32 : k) {
    case KEY_LEFT:  turn(DEG(-10), 0); break;
    case KEY_RIGHT: turn(DEG(10), 0); break;
    case KEY_UP:    turn(0, DEG(6)); break;
    case KEY_DOWN:  turn(0, DEG(-6)); break;
    case 'a': lean(-0.05f, 0); break;
    case 'd': lean(0.05f, 0); break;
    case 'e': lean(0, 0.05f); break;
    case 'c': lean(0, -0.05f); break;
    case '\t': case 's': case 'j': step_zone(1); break;
    case 'w': case 'k': step_zone(-1); break;
    case '\r':
        pinch_once();
        break;
    case ' ': shell_set_immersion(saved.immersion ? 0 : 100); break;
    case '-': shell_set_immersion((int)saved.immersion - 10); break;
    case '=': case '+': shell_set_immersion((int)saved.immersion + 10); break;
    case 'v': shell_toggle_stereo(); break;
    case 'r': shell_recenter(); break;
    case 'h': case KEY_HOME: case KEY_ESC: shell_open(APP_HOME); break;
    case 'x': if (active >= 0) close_window(active); break;
    case 'q': shell_shutdown(); break;
    case KEY_PGUP: case KEY_PGDN:
        if (active >= 0 && apps[active].dial) {
            apps[active].dial(k == KEY_PGUP ? 5 : -5);
            win[active].dirty = 1;
        }
        break;
    default:
        if (k >= '1' && k < '1' + APP_COUNT) shell_open((enum app_id)(k - '1'));
    }
}

void shell_event(const struct input_event *ev) {
    int vw = saved.stereo ? DISPLAY_W / 2 : DISPLAY_W;
    switch (ev->kind) {
    case IN_KEY: key(ev->a); break;
    case IN_POINT: {
        /* In stereo either half of the picture works as the pointing area. */
        int x = ev->a * DISPLAY_W / 32768;
        gaze_x = (float)(x % vw);
        gaze_y = (float)(ev->b * DISPLAY_H / 32768);
        gaze_moved();
        break;
    }
    case IN_MOVE:
        gaze_x = k_clamp(gaze_x + (float)ev->a, 0, (float)vw - 1);
        gaze_y = k_clamp(gaze_y + (float)ev->b, 0, DISPLAY_H - 1);
        gaze_moved();
        break;
    case IN_PINCH:
        if (ev->a) pinch_down(); else drag = DRAG_NONE;
        break;
    case IN_DIAL: update_gaze(); dial(ev->a); break;
    }
}

void shell_remote(const char *k) {
    if (!strcmp(k, "NEXT")) step_zone(1);
    else if (!strcmp(k, "PREV")) step_zone(-1);
    else if (!strcmp(k, "PINCH")) { if (drag == DRAG_NONE) pinch_once(); }
    else if (!strcmp(k, "LEFT")) turn(DEG(-10), 0);
    else if (!strcmp(k, "RIGHT")) turn(DEG(10), 0);
    else if (!strcmp(k, "HOME")) shell_open(APP_HOME);
    else if (!strcmp(k, "CENTER")) shell_recenter();
    else if (!strcmp(k, "MORE")) shell_set_immersion((int)saved.immersion + 10);
    else if (!strcmp(k, "LESS")) shell_set_immersion((int)saved.immersion - 10);
    else if (!strcmp(k, "UP") || !strcmp(k, "DOWN")) {
        if (active < 0 || !apps[active].dial) return;
        apps[active].dial(k[0] == 'U' ? 2 : -2);
        win[active].dirty = 1;
    }
}

/* ---- Frames ------------------------------------------------------------- */

static void draw_photo_depth(const struct view *v, const struct window *w) {
    /* The picture layers hang in space behind the window and are seen through
       its opening, so leaning and stereo show real parallax. */
    static const float depth[PHOTO_LAYERS] = { 1.6f, 0.7f, 0.22f };
    const struct rect o = photo_opening;
    struct quad open = w->quad;
    open.c = window_point(w, (float)o.x + (float)o.w * 0.5f, (float)o.y + (float)o.h * 0.5f);
    open.u = v3_mul(w->quad.u, (float)o.w / WIN_W);
    open.v = v3_mul(w->quad.v, (float)o.h / WIN_H);
    struct vec3 away = v3_norm(v3_cross(open.u, open.v));
    struct texture *t = photos_layers();
    static uint32_t dark[16];
    if (!dark[0]) for (int i = 0; i < 16; i++) dark[i] = 0xff0b1118;
    struct texture backing = { { dark, 4, 4 }, { 0, 0, 0 } };
    draw_quad(v, &open, &backing, 0);
    for (int i = 0; i < PHOTO_LAYERS; i++) {
        float k = (w->dist + depth[i]) / w->dist * 1.3f;
        struct quad q = { v3_add(open.c, v3_mul(away, depth[i])), v3_mul(open.u, k), v3_mul(open.v, k) };
        draw_quad(v, &q, &t[i], &open);
    }
}

static void draw_eye(int eye) {
    struct view v = eye_view(eye);
    env_draw(&v, (int)saved.immersion);
    int order[APP_COUNT], n = stacking(order);
    for (int i = 0; i < n; i++) {
        const struct window *w = &win[order[i]];
        if (order[i] == APP_PHOTOS) draw_photo_depth(&v, w);
        draw_quad(&v, &w->quad, &w->tex, 0);
    }
    if (banner_until) {
        /* It moves with the head, in the strip above a window straight ahead. */
        struct vec3 c = v3_add(head, v3_add(v3_mul(v.fwd, 1.4f), v3_mul(v.up, 0.565f)));
        struct quad q = { c, v3_mul(v.right, BANNER_W * 0.42f / PX_PER_M), v3_mul(v.up, BANNER_H * 0.42f / PX_PER_M) };
        struct texture t = { banner, { 0, 0, 0 } };
        draw_quad(&v, &q, &t, 0);
    }
    if (gaze_shown) draw_dot(&v, gaze_point, drag != DRAG_NONE ? 5 : 7, gaze_win >= 0 ? 0xffb454 : 0xffffff, drag != DRAG_NONE);
}

void shell_init(void) {
    have_display = display_init() == 0;
    if (saved.environment >= ENV_COUNT) saved.environment = 0;
    if (saved.immersion > 100) saved.immersion = 100;
    saved.stereo = !!saved.stereo;
    if (have_display) env_init((int)saved.environment, (int)saved.immersion);
    for (int i = 0; i < APP_COUNT; i++) {
        struct texture *t = &win[i].tex;
        t->full = (struct surface){ kalloc(WIN_W * WIN_H * 4), WIN_W, WIN_H };
        t->half = (struct surface){ kalloc(WIN_W * WIN_H), WIN_W / 2, WIN_H / 2 };
    }
    banner = (struct surface){ kalloc(BANNER_W * BANNER_H * 4), BANNER_W, BANNER_H };
    gaze_x = DISPLAY_W / 2;
    gaze_y = DISPLAY_H / 2;
    shell_open(APP_HOME);
}

void shell_tick(void) {
    float dy = yaw_goal - yaw, dp = pitch_goal - pitch;
    if (k_abs(dy) > 0.002f || k_abs(dp) > 0.002f) {
        yaw += dy * 0.35f;
        pitch += dp * 0.35f;
        frame_dirty = 1;
    } else if (dy != 0 || dp != 0) {
        yaw = yaw_goal = angle_diff(yaw_goal, 0);
        pitch = pitch_goal;
        frame_dirty = 1;
    }
    for (int i = 0; i < APP_COUNT; i++)
        if (win[i].open && apps[i].tick && apps[i].tick()) win[i].dirty = 1;
    if (banner_until && time_ms() > banner_until) { banner_until = 0; frame_dirty = 1; }
    if (have_display && env_work(18)) frame_dirty = 1;

    update_gaze();
    for (int i = 0; i < APP_COUNT; i++)
        if (win[i].open && win[i].dirty) draw_window(i);
    if (!frame_dirty) return;
    frame_dirty = 0;
    if (!have_display) return;
    update_gaze();
    if (saved.stereo) { draw_eye(-1); draw_eye(1); }
    else draw_eye(0);
    display_present();
}
