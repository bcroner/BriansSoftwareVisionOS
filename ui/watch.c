/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* The Watch window and the link behind it. The datagrams are described in
 * link/bs_link.h. What the two systems say to each other:
 *
 * watch events    KEY|<name>          a press on the watch's Vision screen
 *                 SYNC|<count>        forget its messages, the next <count> are all of them
 *                 MSG|<n>|title|body  a message arrived on the watch
 *                 GONE|<n>            it was cleared there
 * watch state     W|bpm|kcal|exercise min|stand h|minutes east|zone known|
 *                   workout (0 ready 1 running 2 paused)|seconds|
 *                   timer (0 ready 1 running 2 paused 3 ringing)|seconds left|being found
 * headset events  CLEAR|<n>, NOTE|title|body, WORKOUT, TIMER, SILENCE, FIND|<0 or 1>
 * headset state   V|paired|immersion|window|control
 *
 * A watch can do nothing here until the wearer allows it once in this window. */
#include "watch.h"
#include "bs_link.h"
#include "bs_net.h"
#include "kernel.h"
#include "klib.h"
#include "netstack.h"
#include "store.h"
#include "uart.h"

#define NOTE_TITLE "VISION"                 /* the watch titles our own notes with this */
#define MESSAGES 8
#define NOTE_TEXT 100

enum { V_BPM, V_MOVE, V_EXERCISE, V_STAND, V_ZONE, V_ZONE_KNOWN, V_WORKOUT, V_WORKOUT_S, V_TIMER, V_TIMER_S,
       V_FOUND, V_COUNT };

static bs_link_t link;
static struct net_peer peer;
static int32_t value[V_COUNT];
static int heard;                           /* value[] is from the watch now connected */
static struct { int32_t n; char title[26], body[108]; } message[MESSAGES];
static int nmessages, syncing;
static int changed;
static char draft[NOTE_TEXT + 1];
static int typing, sent, unpair_armed;

static int paired(void) { return link.up && saved.watch_id && link.watch_id == saved.watch_id; }

static void say(const char *event) { if (paired()) bs_link_send(&link, event); }

static void say_number(const char *event, int32_t n) {
    char p[BS_LINK_PAYLOAD_MAX];
    kfmt(p, sizeof p, "%s|%d", event, (int)n);
    say(p);
}

static void code(char out[5]) { kfmt(out, 5, "%04x", link.watch_id & 0xffff); for (int i = 0; i < 4; i++) if (out[i] >= 'a') out[i] -= 32; }

static void drop_message(int32_t n) {
    for (int i = 0; i < nmessages; i++) {
        if (message[i].n != n) continue;
        nmessages--;
        memmove(&message[i], &message[i + 1], (size_t)(nmessages - i) * sizeof *message);
        return;
    }
}

static void on_event(const char *p) {
    char t[24];
    int32_t n;
    if (bs_link_is(p, "KEY")) {
        bs_link_field(p, 1, 0, t, sizeof t);
        shell_remote(t);
        return;
    }
    uart_puts("[watch] ");
    uart_puts(p);
    uart_puts("\n");
    changed = 1;
    if (bs_link_is(p, "SYNC") && bs_link_ints(p, 1, &n, 1)) {
        nmessages = 0;
        syncing = i_clamp((int)n, 0, MESSAGES);
    } else if (bs_link_is(p, "MSG") && bs_link_ints(p, 1, &n, 1)) {
        drop_message(n);
        if (nmessages == MESSAGES) nmessages--;
        memmove(&message[1], &message[0], (size_t)nmessages * sizeof *message);
        nmessages++;
        message[0].n = n;
        bs_link_field(p, 2, 0, message[0].title, sizeof message[0].title);
        bs_link_field(p, 3, 1, message[0].body, sizeof message[0].body);
        if (syncing) syncing--;
        else if (strcmp(message[0].title, NOTE_TITLE)) shell_banner(message[0].title, message[0].body);
    } else if (bs_link_is(p, "GONE") && bs_link_ints(p, 1, &n, 1)) {
        drop_message(n);
    }
}

static void on_state(const char *p) {
    int32_t v[V_COUNT];
    if (!bs_link_is(p, "W") || !bs_link_ints(p, 1, v, V_COUNT)) return;
    if (v[V_ZONE] < -720 || v[V_ZONE] > 840) return;
    if (v[V_TIMER] == 3 && (!heard || value[V_TIMER] != 3)) shell_banner("Timer", "Time's up on your watch.");
    if (v[V_ZONE_KNOWN] == 1 && (!saved.zone_known || saved.zone_minutes != v[V_ZONE])) {
        saved.zone_known = 1;
        saved.zone_minutes = v[V_ZONE];
        store_touch();
        shell_redraw(APP_HOME);
        uart_puts("[watch] local time set\n");
    }
    if (!heard || memcmp(v, value, sizeof v)) changed = 1;
    memcpy(value, v, sizeof v);
    heard = 1;
}

static void on_datagram(const struct net_peer *from, const char *data, int len) {
    char payload[BS_LINK_PAYLOAD_MAX];
    uint32_t id = bs_link_peek(data, len);
    if (!id || (saved.watch_id && id != saved.watch_id) || (link.up && id != link.watch_id)) return;
    int was = link.up, r = bs_link_receive(&link, (uint32_t)time_ms(), data, len, payload);
    if (r == BS_LINK_IGNORED) return;
    peer = *from;
    if (was && !link.up) heard = 0;                         /* it restarted */
    if (r == BS_LINK_CONNECTED) {
        char c[5], t[64];
        changed = 1;
        heard = 0;
        code(c);
        kfmt(t, sizeof t, "[watch] %s connected%s\n", c, paired() ? "" : ", not paired");
        uart_puts(t);
        if (!paired()) {
            kfmt(t, sizeof t, "Watch %s wants to connect", c);
            shell_banner(t, "Open Watch to allow it.");
        }
    }
    if (!paired()) return;
    if (r == BS_LINK_EVENT) on_event(payload);
    if (r == BS_LINK_STATE) on_state(payload);
}

void watch_start(void) {
    bs_link_init(&link, 'V', 0, net_random());
    net_listen(BS_LINK_PORT, on_datagram);
}

void watch_poll(void) {
    char d[BS_LINK_DATAGRAM_MAX], s[BS_LINK_PAYLOAD_MAX];
    const char *window, *control;
    int n, was = link.up;
    shell_looking_at(&window, &control);
    if (paired()) kfmt(s, sizeof s, "V|1|%u|%s|%s", saved.immersion, window, control);
    else str_copy(s, "V|0|0||", sizeof s);
    bs_link_set_state(&link, s);
    for (int i = 0; i < 4 && (n = bs_link_poll(&link, (uint32_t)time_ms(), d)) > 0; i++)
        net_udp_send(&peer, BS_LINK_PORT, d, n);
    if (was && !link.up) {
        uart_puts("[watch] out of reach\n");
        heard = 0;
        changed = 1;
    }
}

/* ---- Window ------------------------------------------------------------- */

int watch_tick(void) { int c = changed; changed = 0; return c; }
int watch_typing(void) { return typing; }

static void send_note(void) {
    char p[BS_LINK_PAYLOAD_MAX];
    typing = 0;
    if (!draft[0]) return;
    kfmt(p, sizeof p, "NOTE|" NOTE_TITLE "|%s", draft);
    if (!paired() || !bs_link_send(&link, p)) return;       /* keep the text */
    draft[0] = 0;
    sent = 1;
}

void watch_key(int k) {
    int n = (int)strlen(draft);
    if (k == KEY_ESC) typing = 0;
    else if (k == '\r') send_note();
    else if (k == KEY_BKSP) { if (n) draft[n - 1] = 0; }
    else if (k >= 32 && k < 127 && n < NOTE_TEXT) { draft[n] = (char)k; draft[n + 1] = 0; }
}

static void text_fit(struct ui *u, enum font f, int x, int y, int w, const char *t, uint32_t colour) {
    int n = (int)strlen(t), all = n;
    while (n && gfx_widthn(f, t, n) > w) n--;
    if (n < all) {
        while (n && gfx_widthn(f, t, n) > w - 18) n--;
        gfx_text(u->s, f, gfx_textn(u->s, f, x, y, t, n, colour), y, "...", colour);
    } else gfx_textn(u->s, f, x, y, t, n, colour);
}

static void clock_text(char *out, size_t cap, int s) {
    if (s >= 3600) kfmt(out, cap, "%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60);
    else kfmt(out, cap, "%d:%02d", s / 60, s % 60);
}

#define L 32
#define T (BAR_H + 14)
#define COL 348                             /* width of the left column */
#define RX 412
#define RW (WIN_W - 32 - RX)

static void draw_pairing(struct ui *u) {
    char t[64], c[5];
    if (link.up) {
        code(c);
        kfmt(t, sizeof t, "Watch %s wants to connect", c);
        gfx_text(u->s, F_TITLE, L, T + 10, t, C_TEXT);
        gfx_text(u->s, F_BODY, L, T + 54, "Allow it only if your watch shows the same code. It will be able to", C_DIM);
        gfx_text(u->s, F_BODY, L, T + 80, "steer this headset, and will share its messages, heart rate and activity.", C_DIM);
        if (ui_button(u, (struct rect){ L, T + 126, 150, 46 }, "Allow", 1)) {
            saved.watch_id = link.watch_id;
            store_touch();
            uart_puts("[watch] paired\n");
            changed = 1;
        }
    } else if (saved.watch_id) {
        gfx_text(u->s, F_TITLE, L, T + 10, "Your watch is out of reach", C_TEXT);
        gfx_text(u->s, F_BODY, L, T + 54, "It connects by itself when it is on and nearby.", C_DIM);
    } else {
        gfx_text(u->s, F_TITLE, L, T + 10, "No watch yet", C_TEXT);
        gfx_text(u->s, F_BODY, L, T + 54, "Start BriansSoftwareWatchOS on this computer or this network.", C_DIM);
        gfx_text(u->s, F_BODY, L, T + 80, "It finds this headset by itself, and then asks here.", C_DIM);
    }
}

static void goal(struct ui *u, int y, const char *name, int v, int of, const char *unit, uint32_t colour) {
    char t[32];
    gfx_text(u->s, F_BODY, L, y, name, C_TEXT);
    kfmt(t, sizeof t, "%d/%d %s", v, of, unit);
    gfx_text(u->s, F_BODY, L + COL - gfx_width(F_BODY, t), y, t, C_DIM);
    gfx_rrect(u->s, (struct rect){ L, y + 27, COL, 8 }, 4, C_FIELD);
    if (v > 0) gfx_rrect(u->s, (struct rect){ L, y + 27, i_clamp(v * COL / of, 8, COL), 8 }, 4, colour);
}

/* A row with a name, a running time and a button. */
static int span_row(struct ui *u, int y, const char *name, int s, const char *label, int primary) {
    char t[16];
    clock_text(t, sizeof t, s);
    gfx_text(u->s, F_BODY, L, y + 9, name, C_TEXT);
    gfx_text(u->s, F_TITLE, L + 100, y + 4, t, C_TEXT);
    return ui_button(u, (struct rect){ L + COL - 120, y, 120, 40 }, label, primary);
}

void watch_draw(struct ui *u) {
    char t[64];
    if (!paired()) typing = 0;
    if (!paired()) { draw_pairing(u); goto foot; }

    if (heard && value[V_BPM]) kfmt(t, sizeof t, "%d", (int)value[V_BPM]);
    else str_copy(t, "--", sizeof t);
    int x = gfx_text(u->s, F_HUGE, L, T - 6, t, C_TEXT);
    gfx_text(u->s, F_BODY, x + 10, T + 18, "beats per minute", C_DIM);
    goal(u, T + 60, "Move", (int)value[V_MOVE], 600, "kcal", 0xffe0765a);
    goal(u, T + 104, "Exercise", (int)value[V_EXERCISE], 30, "min", 0xff7fc97a);
    goal(u, T + 148, "Stand", (int)value[V_STAND], 12, "h", 0xff5ab4d6);
    int w = (int)value[V_WORKOUT], tm = (int)value[V_TIMER];
    if (span_row(u, T + 206, "Workout", (int)value[V_WORKOUT_S], w == 1 ? "Pause" : w ? "Resume" : "Start", 0)) say("WORKOUT");
    if (span_row(u, T + 254, "Timer", (int)value[V_TIMER_S], tm == 3 ? "Silence" : tm == 1 ? "Pause" : tm ? "Resume" : "Start", tm == 3))
        say(tm == 3 ? "SILENCE" : "TIMER");

    gfx_text(u->s, F_BOLD, RX, T, "Messages", C_TEXT);
    if (nmessages) gfx_text(u->s, F_BODY, WIN_W - 32 - gfx_width(F_BODY, "Pinch to clear"), T, "Pinch to clear", C_DIM);
    else gfx_text(u->s, F_BODY, RX, T + 36, "None on your watch.", C_DIM);
    for (int i = 0; i < nmessages && i < 4; i++) {
        struct rect r = { RX, T + 32 + i * 66, RW, 60 };
        int z = ui_zone(u, r);
        ui_label(u, z, message[i].title);
        gfx_rrect(u->s, r, 12, z ? C_HOT : C_RAISED);
        text_fit(u, F_BOLD, r.x + 14, r.y + 6, r.w - 28, message[i].title, C_TEXT);
        text_fit(u, F_BODY, r.x + 14, r.y + 31, r.w - 28, message[i].body, C_DIM);
        if (z & ZONE_PINCHED) {
            say_number("CLEAR", message[i].n);
            drop_message(message[i].n);
            break;                          /* the window is drawn again after a pinch */
        }
    }

    struct rect f = { L, WIN_H - 126, WIN_W - 64 - 100, 44 };
    int z = ui_zone(u, f);
    ui_label(u, z, "Note to watch");
    if (z & ZONE_PINCHED) { typing = 1; sent = 0; }
    gfx_rrect(u->s, f, 10, typing ? C_ACCENT : z ? C_HOT : C_RAISED);
    gfx_rrect(u->s, (struct rect){ f.x + 2, f.y + 2, f.w - 4, f.h - 4 }, 9, C_FIELD);
    int from = 0, n = (int)strlen(draft);
    while (gfx_widthn(F_BODY, draft + from, n - from) > f.w - 34) from++;
    int end = gfx_textn(u->s, F_BODY, f.x + 14, f.y + 10, draft + from, n - from, C_TEXT);
    if (typing) gfx_rrect(u->s, (struct rect){ end + 1, f.y + 10, 2, 24 }, 0, C_ACCENT);
    else if (!n) gfx_text(u->s, F_BODY, f.x + 14, f.y + 10, sent ? "Sent. Write another?" : "Write a note to your watch", 0xff66788a);
    if (ui_button(u, (struct rect){ WIN_W - 32 - 88, f.y, 88, 44 }, "Send", n > 0)) send_note();

    if (ui_button(u, (struct rect){ L, WIN_H - 70, 170, 44 }, value[V_FOUND] ? "Found it" : "Find my watch", 0))
        say_number("FIND", !value[V_FOUND]);
foot:
    if (saved.watch_id) {
        if (ui_button(u, (struct rect){ WIN_W - 32 - 200, WIN_H - 70, 200, 44 }, unpair_armed ? "Pinch to confirm" : "Unpair watch", unpair_armed)) {
            unpair_armed = !unpair_armed;
            if (!unpair_armed) {
                saved.watch_id = 0;
                nmessages = 0;
                heard = 0;
                store_touch();
                uart_puts("[watch] unpaired\n");
                changed = 1;
            }
        } else if (u->gx >= 0 && u->gy < WIN_H - 70) unpair_armed = 0;
    }
}
