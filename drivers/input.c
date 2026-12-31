/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* virtio keyboard, tablet and mouse, plus the serial console as a keyboard. */
#include "input.h"
#include "kernel.h"
#include "klib.h"
#include "uart.h"
#include "virtio.h"

#define MAX_DEV 4

struct evdev { uint16_t type, code; uint32_t value; };

static struct virtio_dev dev[MAX_DEV];
static struct virtq vq[MAX_DEV];
static struct evdev ring[MAX_DEV][VQ_SIZE];
static int ndev;
static int shift, caps;
static int abs_x, abs_y, abs_dirty, rel_x, rel_y;

static const char plain[58] =
    "\0\0331234567890-=\b\tqwertyuiop[]\r\0asdfghjkl;'`\0\\zxcvbnm,./\0*\0 ";
static const char shifted[58] =
    "\0\033!@#$%^&*()_+\b\tQWERTYUIOP{}\r\0ASDFGHJKL:\"~\0|ZXCVBNM<>?\0*\0 ";

void input_init(void) {
    uintptr_t base;
    for (int n = 0; ndev < MAX_DEV && (base = virtio_find(18, n)); n++) {
        if (virtio_start(&dev[ndev], base, &vq[ndev])) continue;
        for (uint16_t i = 0; i < VQ_SIZE; i++) {
            vq[ndev].desc[i] = (struct vq_desc){ (uint64_t)(uintptr_t)&ring[ndev][i],
                                                 sizeof(struct evdev), VQ_F_WRITE, 0 };
            virtio_submit(&dev[ndev], &vq[ndev], i);
        }
        ndev++;
    }
    char msg[64];
    kfmt(msg, sizeof msg, "[input] %d virtio input device(s) + serial console\n", ndev);
    uart_puts(msg);
}

static int emit(struct input_event *out, enum input_kind k, int a, int b) {
    out->kind = k; out->a = a; out->b = b;
    return 1;
}

static int translate(const struct evdev *e, struct input_event *out) {
    int v = (int)e->value;
    if (e->type == 3) {                                 /* EV_ABS */
        if (e->code == 0) { abs_x = v; abs_dirty = 1; }
        if (e->code == 1) { abs_y = v; abs_dirty = 1; }
        return 0;
    }
    if (e->type == 2) {                                 /* EV_REL */
        if (e->code == 0) rel_x += v;
        if (e->code == 1) rel_y += v;
        if (e->code == 8) return emit(out, IN_DIAL, v, 0);
        return 0;
    }
    if (e->type == 0) {                                 /* EV_SYN: one report done */
        if (abs_dirty) { abs_dirty = 0; return emit(out, IN_POINT, abs_x, abs_y); }
        if (rel_x || rel_y) {
            int x = rel_x, y = rel_y;
            rel_x = rel_y = 0;
            return emit(out, IN_MOVE, x, y);
        }
        return 0;
    }
    if (e->type != 1) return 0;                         /* EV_KEY */
    if (e->code == 0x110) return emit(out, IN_PINCH, v != 0, 0);
    if (e->code == 42 || e->code == 54) { shift = v != 0; return 0; }
    if (!v) return 0;
    switch (e->code) {
    case 58: caps = !caps; return 0;
    case 96: return emit(out, IN_KEY, '\r', 0);
    case 102: return emit(out, IN_KEY, KEY_HOME, 0);
    case 103: return emit(out, IN_KEY, KEY_UP, 0);
    case 104: return emit(out, IN_KEY, KEY_PGUP, 0);
    case 105: return emit(out, IN_KEY, KEY_LEFT, 0);
    case 106: return emit(out, IN_KEY, KEY_RIGHT, 0);
    case 108: return emit(out, IN_KEY, KEY_DOWN, 0);
    case 109: return emit(out, IN_KEY, KEY_PGDN, 0);
    }
    if (e->code >= sizeof plain) return 0;
    int c = (shift ? shifted : plain)[e->code];
    if (caps && ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))) c ^= 32;
    return c ? emit(out, IN_KEY, c, 0) : 0;
}

/* Serial console: ASCII plus the usual ANSI cursor-key sequences. */
static int serial_key(void) {
    static int state;               /* 0 idle, 1 after ESC, 2 after ESC [ */
    static uint64_t esc_at;
    int c;
    while ((c = uart_getc_nonblocking()) >= 0) {
        if (state == 1 && c == '[') { state = 2; continue; }
        if (state == 2) {
            state = 0;
            switch (c) {
            case 'A': return KEY_UP;
            case 'B': return KEY_DOWN;
            case 'C': return KEY_RIGHT;
            case 'D': return KEY_LEFT;
            case 'H': return KEY_HOME;
            }
            continue;
        }
        state = 0;
        if (c == 27) { state = 1; esc_at = time_ms(); continue; }
        if (c == 127) return KEY_BKSP;
        if (c == '\n') return '\r';
        return c;
    }
    if (state == 1 && time_ms() - esc_at > 60) { state = 0; return KEY_ESC; }
    return -1;
}

int input_poll(struct input_event *out) {
    for (int d = 0; d < ndev; d++) {
        int id;
        while ((id = virtio_reap(&dev[d], &vq[d])) >= 0) {
            struct evdev e = ring[d][id];
            virtio_submit(&dev[d], &vq[d], (uint16_t)id);
            if (translate(&e, out)) return 1;
        }
    }
    int k = serial_key();
    return k >= 0 ? emit(out, IN_KEY, k, 0) : 0;
}
