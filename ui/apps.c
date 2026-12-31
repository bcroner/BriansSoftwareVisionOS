/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Home, Environments, Notes and Settings. Web and Photos have their own files. */
#include "shell.h"
#include "bs_net.h"
#include "environment.h"
#include "kernel.h"
#include "klib.h"
#include "netstack.h"
#include "store.h"
#include "watch.h"

#define LEFT 32
#define TOP (BAR_H + 14)

extern void web_draw(struct ui *u);
extern void web_key(int key);
extern int web_typing(void);
extern void web_dial(int n);
extern int web_tick(void);
extern void photos_draw(struct ui *u);

/* ---- Home --------------------------------------------------------------- */

static int now_minutes = -1;

/* PL031 real-time clock; QEMU keeps it at the host's UTC time. */
static uint32_t unix_time(void) { return mmio_r32(0x09010000UL); }

static int clock_tick(void) {
    int m = (int)(unix_time() / 60 % 1440);
    if (m == now_minutes) return 0;
    now_minutes = m;
    return 1;
}

static void home_draw(struct ui *u) {
    static const char *const about[APP_COUNT] = {
        "", "Read pages over HTTP", "Pictures with real depth", "Choose what surrounds you",
        "Write something down", "Heart rate, messages, timer", "Display, network, power"
    };
    static const uint32_t tint[APP_COUNT] = { 0, 0xff4fb3a5, 0xffe0765a, 0xff7c8be0, 0xffe3b341, 0xffc98bd0, 0xff8fa3b5 };
    static const char *const month[] = { "January", "February", "March", "April", "May", "June", "July",
                                         "August", "September", "October", "November", "December" };
    int y, mo, d, h, mi;
    char t[64];
    /* The watch knows the time zone; until one has said, this is UTC. */
    utc_from_unix(unix_time() + (uint32_t)(saved.zone_minutes * 60), &y, &mo, &d, &h, &mi);
    kfmt(t, sizeof t, "%02d:%02d", h, mi);
    int x = gfx_text(u->s, F_HUGE, LEFT, TOP, t, C_TEXT);
    if (!saved.zone_known) gfx_text(u->s, F_BODY, x + 12, TOP + 24, "UTC", C_DIM);
    kfmt(t, sizeof t, "%d %s %d", d, month[mo - 1], y);
    gfx_text(u->s, F_BODY, WIN_W - LEFT - gfx_width(F_BODY, t), TOP + 24, t, C_DIM);

    for (int i = APP_WEB; i < APP_COUNT; i++) {
        struct rect r = { LEFT, TOP + 66 + (i - 1) * 61, WIN_W - 2 * LEFT, 54 };
        int z = ui_zone(u, r);
        ui_label(u, z, apps[i].name);
        gfx_rrect(u->s, r, 14, z ? C_HOT : C_RAISED);
        gfx_rrect(u->s, (struct rect){ r.x + 14, r.y + 10, 34, 34 }, 17, tint[i]);
        char initial[2] = { apps[i].name[0], 0 };
        gfx_text(u->s, F_BOLD, r.x + 31 - gfx_width(F_BOLD, initial) / 2, r.y + 16, initial, C_INK);
        gfx_text(u->s, F_TITLE, r.x + 64, r.y + 11, apps[i].name, C_TEXT);
        gfx_text(u->s, F_BODY, r.x + r.w - 20 - gfx_width(F_BODY, about[i]), r.y + 16, about[i], C_DIM);
        if (z & ZONE_PINCHED) shell_open((enum app_id)i);
    }
}

/* ---- Environments ------------------------------------------------------- */

static void level_bar(struct ui *u, int x, int y, int w, int percent) {
    gfx_rrect(u->s, (struct rect){ x, y, w, 10 }, 5, C_FIELD);
    if (percent) gfx_rrect(u->s, (struct rect){ x, y, i_clamp(w * percent / 100, 10, w), 10 }, 5, C_ACCENT);
}

static void immersion_row(struct ui *u, int y) {
    char t[24];
    gfx_text(u->s, F_BOLD, LEFT, y + 10, "Immersion", C_TEXT);
    if (ui_button(u, (struct rect){ 190, y, 52, 44 }, "-", 0)) shell_set_immersion((int)saved.immersion - 10);
    level_bar(u, 262, y + 17, 330, (int)saved.immersion);
    if (ui_button(u, (struct rect){ 612, y, 52, 44 }, "+", 0)) shell_set_immersion((int)saved.immersion + 10);
    kfmt(t, sizeof t, "%u%%", saved.immersion);
    gfx_text(u->s, F_BODY, WIN_W - LEFT - gfx_width(F_BODY, t), y + 10, t, C_DIM);
}

#define THUMB_W 358
#define THUMB_H 124

static void environments_draw(struct ui *u) {
    static uint32_t *thumb;
    if (!thumb) {
        thumb = kalloc(ENV_COUNT * THUMB_W * THUMB_H * 4);
        for (int i = 0; i < ENV_COUNT; i++)
            for (int x = 0; x < THUMB_W; x++)
                for (int y = 0; y < THUMB_H; y++)
                    thumb[(i * THUMB_H + y) * THUMB_W + x] =
                        env_pixel(i, ((float)x / THUMB_W - 0.5f) * 1.9f, 0.52f - (float)y / THUMB_H * 0.64f);
    }
    for (int i = 0; i < ENV_COUNT; i++) {
        struct rect r = { LEFT + (i & 1) * (THUMB_W + 20), TOP + (i / 2) * (THUMB_H + 56), THUMB_W, THUMB_H };
        struct rect whole = { r.x, r.y, r.w, r.h + 36 };
        int z = ui_zone(u, whole), on = (int)saved.environment == i;
        ui_label(u, z, env_names[i]);
        if (z || on) gfx_rrect(u->s, (struct rect){ r.x - 4, r.y - 4, r.w + 8, r.h + 8 }, 6, on ? C_ACCENT : C_TEXT);
        for (int y = 0; y < r.h; y++)
            memcpy(u->s->px + (r.y + y) * u->s->w + r.x, thumb + (i * THUMB_H + y) * THUMB_W, THUMB_W * 4);
        gfx_text(u->s, on ? F_BOLD : F_BODY, r.x, r.y + r.h + 9, env_names[i], on ? C_ACCENT : C_TEXT);
        if (z & ZONE_PINCHED) {
            saved.environment = (uint32_t)i;
            env_select(i);
            if (!saved.immersion) shell_set_immersion(100);
            store_touch();
        }
    }
    immersion_row(u, WIN_H - 78);
}

/* ---- Notes -------------------------------------------------------------- */

#define NOTE_X (LEFT + 16)
#define NOTE_W (WIN_W - 2 * LEFT - 32)
#define NOTE_Y (TOP + 12)
#define NOTE_LINE 27
#define NOTE_ROWS 12

static int note_editing = 1, note_caret = -1, note_top, note_follow = 1;

static int note_typing(void) { return note_editing; }

/* Length of the wrapped line starting at i; *next is where the following starts. */
static int note_wrap(int i, int *next) {
    int w = 0, space = -1, n = (int)saved.note_len, j = i;
    for (; j < n; j++) {
        char c = saved.note[j];
        if (c == '\n') { *next = j + 1; return j - i; }
        if (c == ' ') space = j;
        w += gfx_advance16(F_BODY, c);
        if (w > NOTE_W * 16 && j > i) {
            if (space > i) { *next = space + 1; return space - i; }
            *next = j;
            return j - i;
        }
    }
    *next = n + 1;                          /* past the end: no more lines */
    return n - i;
}

/* Find the wrapped row holding the caret, and that row's start. */
static int note_row_of(int caret, int *start) {
    int i = 0, row = 0, next;
    for (;;) {
        note_wrap(i, &next);
        if (caret < next || next > (int)saved.note_len) { if (start) *start = i; return row; }
        i = next;
        row++;
    }
}

static void note_key(int k) {
    int n = (int)saved.note_len;
    if (note_caret < 0) note_caret = n;
    note_follow = 1;
    if (k == KEY_ESC) { note_editing = 0; return; }
    if (k == KEY_LEFT) { if (note_caret) note_caret--; return; }
    if (k == KEY_RIGHT) { if (note_caret < n) note_caret++; return; }
    if (k == KEY_UP || k == KEY_DOWN) {
        int start, next, len, at;
        note_row_of(note_caret, &start);
        int col = note_caret - start;
        if (k == KEY_UP) { if (!start) return; note_row_of(start - 1, &at); }
        else { note_wrap(start, &at); if (at > n) return; }
        len = note_wrap(at, &next);
        note_caret = at + (col < len ? col : len);
        return;
    }
    if (k == '\r') k = '\n';
    if (k == KEY_BKSP) {
        if (!note_caret) return;
        memmove(saved.note + note_caret - 1, saved.note + note_caret, (size_t)(n - note_caret));
        note_caret--;
        saved.note_len--;
    } else if ((k == '\n' || (k >= 32 && k < 127)) && n < NOTE_MAX) {
        memmove(saved.note + note_caret + 1, saved.note + note_caret, (size_t)(n - note_caret));
        saved.note[note_caret++] = (char)k;
        saved.note_len++;
    } else return;
    store_touch();
}

static void note_dial(int d) { note_top -= d; note_follow = 0; }

static void notes_draw(struct ui *u) {
    static const char *const where[] = {
        "Kept until shutdown (no disk attached)", "Saved to disk",
        "Kept until shutdown (the disk holds other data)", "Kept until shutdown (disk error)"
    };
    struct rect paper = { LEFT, TOP, WIN_W - 2 * LEFT, NOTE_ROWS * NOTE_LINE + 24 };
    if (note_caret < 0 || note_caret > (int)saved.note_len) note_caret = (int)saved.note_len;
    int z = ui_zone(u, paper);
    ui_label(u, z, "Note");
    gfx_rrect(u->s, paper, 12, note_editing ? C_ACCENT : z ? C_HOT : C_RAISED);
    gfx_rrect(u->s, (struct rect){ paper.x + 2, paper.y + 2, paper.w - 4, paper.h - 4 }, 11, C_FIELD);

    int total = note_row_of((int)saved.note_len, 0) + 1;
    int crow = note_row_of(note_caret, 0);
    if (note_follow) {
        if (crow < note_top) note_top = crow;
        if (crow >= note_top + NOTE_ROWS) note_top = crow - NOTE_ROWS + 1;
    }
    note_top = i_clamp(note_top, 0, total > NOTE_ROWS ? total - NOTE_ROWS : 0);
    int i = 0, next;
    for (int row = 0; row < note_top + NOTE_ROWS && i <= (int)saved.note_len; row++, i = next) {
        int len = note_wrap(i, &next), y = NOTE_Y + (row - note_top) * NOTE_LINE;
        if (row < note_top) continue;
        gfx_textn(u->s, F_BODY, NOTE_X, y, saved.note + i, len, C_TEXT);
        if ((z & ZONE_PINCHED) && u->gy >= y && (u->gy < y + NOTE_LINE || next > (int)saved.note_len)) {
            int c = 0;
            while (c < len && NOTE_X + gfx_widthn(F_BODY, saved.note + i, c + 1) <= u->gx + 4) c++;
            note_caret = i + c;
            shell_redraw(APP_NOTES);
        }
        if (note_editing && row == crow)
            gfx_rrect(u->s, (struct rect){ NOTE_X + gfx_widthn(F_BODY, saved.note + i, i_clamp(note_caret - i, 0, len)), y, 2, 23 }, 0, C_ACCENT);
    }
    if (!saved.note_len) gfx_text(u->s, F_BODY, NOTE_X + 6, NOTE_Y, "Start typing", 0xff66788a);
    if (z & ZONE_PINCHED) note_editing = 1;

    if (ui_button(u, (struct rect){ WIN_W - LEFT - 120, WIN_H - 70, 120, 44 }, note_editing ? "Done" : "Write", note_editing))
        note_editing = !note_editing;
    gfx_text(u->s, F_BODY, LEFT, WIN_H - 60, where[store_status()], C_DIM);
}

/* ---- Settings ----------------------------------------------------------- */

static int off_armed;

static void fact(struct ui *u, int y, const char *label, const char *value) {
    gfx_text(u->s, F_BOLD, LEFT, y, label, C_TEXT);
    gfx_text(u->s, F_BODY, 190, y, value, C_DIM);
}

static void settings_draw(struct ui *u) {
    static const char *const disk[] = { "None attached", "Attached, saving settings and notes",
                                        "Attached, but holds other data: not used", "Error: not used" };
    char ip[20], t[64];
    immersion_row(u, TOP);

    gfx_text(u->s, F_BOLD, LEFT, TOP + 70, "Stereo", C_TEXT);
    if (ui_button(u, (struct rect){ 190, TOP + 60, 130, 44 }, saved.stereo ? "On" : "Off", (int)saved.stereo)) shell_toggle_stereo();
    gfx_text(u->s, F_BODY, 340, TOP + 70, "Side by side, one picture per eye", C_DIM);

    gfx_text(u->s, F_BOLD, LEFT, TOP + 130, "Position", C_TEXT);
    if (ui_button(u, (struct rect){ 190, TOP + 120, 130, 44 }, "Recenter", 0)) shell_recenter();
    gfx_text(u->s, F_BODY, 340, TOP + 130, "Bring your windows back in front", C_DIM);

    if (net_is_up()) { net_address(ip); kfmt(t, sizeof t, "Connected, %s", ip); }
    else str_copy(t, "Not connected", sizeof t);
    fact(u, TOP + 196, "Network", t);
    fact(u, TOP + 236, "Disk", disk[store_status()]);
    fact(u, TOP + 276, "Version", "BriansSoftwareVisionOS " BV_VERSION ", AGPL-3.0-or-later");

    if (ui_button(u, (struct rect){ LEFT, WIN_H - 78, 250, 44 }, off_armed ? "Pinch again to shut down" : "Shut down", off_armed)) {
        if (off_armed) shell_shutdown();
        off_armed = 1;
    } else if (u->gx >= 0 && u->gy < WIN_H - 78) off_armed = 0;
}

const struct app apps[APP_COUNT] = {
    [APP_HOME]         = { "Home", home_draw, 0, 0, 0, clock_tick },
    [APP_WEB]          = { "Web", web_draw, web_key, web_typing, web_dial, web_tick },
    [APP_PHOTOS]       = { "Photos", photos_draw, 0, 0, 0, 0 },
    [APP_ENVIRONMENTS] = { "Environments", environments_draw, 0, 0, 0, 0 },
    [APP_NOTES]        = { "Notes", notes_draw, note_key, note_typing, note_dial, 0 },
    [APP_WATCH]        = { "Watch", watch_draw, watch_key, watch_typing, 0, watch_tick },
    [APP_SETTINGS]     = { "Settings", settings_draw, 0, 0, 0, 0 },
};
