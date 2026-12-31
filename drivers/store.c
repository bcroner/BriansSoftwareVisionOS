/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Two slots, each with a generation number and a checksum. A save overwrites the
   older slot, so an interrupted write leaves the previous save readable. A disk
   that holds anything else is left alone. */
#include "store.h"
#include "kernel.h"
#include "klib.h"
#include "uart.h"
#include "virtio.h"

#define SECTOR 512u
#define SLOT_SECTORS 16u
#define MAGIC 0x31535642u           /* "BVS1" */

struct slot {
    uint32_t magic, checksum, generation, size;
    struct saved data;
};
_Static_assert(sizeof(struct slot) <= SLOT_SECTORS * SECTOR, "slot must fit its sectors");

struct saved saved;

static struct virtio_dev dev;
static struct virtq vq;
static struct { uint32_t type, reserved; uint64_t sector; } req;
static volatile uint8_t req_status;
static union { struct slot s; uint8_t raw[SLOT_SECTORS * SECTOR]; } buf __attribute__((aligned(16)));
static enum store_state state = STORE_NONE;
static uint32_t generation;
static uint64_t dirty_at;

static int transfer(int write, uint64_t sector) {
    req.type = write ? 1 : 0;
    req.reserved = 0;
    req.sector = sector;
    req_status = 0xff;
    vq.desc[0] = (struct vq_desc){ (uint64_t)(uintptr_t)&req, 16, VQ_F_NEXT, 1 };
    vq.desc[1] = (struct vq_desc){ (uint64_t)(uintptr_t)&buf, sizeof buf.raw,
                                   (uint16_t)(VQ_F_NEXT | (write ? 0 : VQ_F_WRITE)), 2 };
    vq.desc[2] = (struct vq_desc){ (uint64_t)(uintptr_t)&req_status, 1, VQ_F_WRITE, 0 };
    virtio_submit(&dev, &vq, 0);
    uint64_t end = time_ms() + 3000;
    while (virtio_reap(&dev, &vq) < 0)
        if (time_ms() > end) { state = STORE_ERROR; return -1; }
    return req_status == 0 ? 0 : -1;
}

#define SIZE_FIRST (offsetof(struct saved, note) + NOTE_MAX)    /* what 0.2.0 saved */

/* Covers the generation, the size and as much data as the save says it has. */
static uint32_t slot_sum(const struct slot *s) {
    return fnv1a(&s->generation, offsetof(struct slot, data) - offsetof(struct slot, generation) + s->size);
}

static void defaults(void) {
    memset(&saved, 0, sizeof saved);
    saved.immersion = 100;
}

enum store_state store_init(void) {
    defaults();
    uintptr_t base = virtio_find(2, 0);
    if (!base) { uart_puts("[store] no disk: settings and notes last until shutdown\n"); return state; }
    if (virtio_start(&dev, base, &vq)) return state = STORE_ERROR;
    if (virtio_config32(&dev, 4) == 0 && virtio_config32(&dev, 0) < 2 * SLOT_SECTORS) {
        uart_puts("[store] disk is smaller than 16 KiB: not used\n");
        return state = STORE_ERROR;
    }

    int found = 0, foreign = 0;
    for (uint32_t i = 0; i < 2; i++) {
        if (transfer(0, i * SLOT_SECTORS)) { uart_puts("[store] disk read failed\n"); return state = STORE_ERROR; }
        const struct slot *s = &buf.s;
        if (s->magic != MAGIC) {
            for (uint32_t b = 0; b < sizeof buf.raw; b++) if (buf.raw[b]) { foreign = 1; break; }
            continue;
        }
        if (s->size < SIZE_FIRST || s->size > sizeof saved || s->checksum != slot_sum(s) || s->data.note_len > NOTE_MAX) {
            uart_puts("[store] skipped a damaged save\n");
            continue;
        }
        if (!found || s->generation > generation) {
            generation = s->generation;
            defaults();
            memcpy(&saved, &s->data, s->size);
            found = 1;
        }
    }
    if (foreign) {
        defaults();
        uart_puts("[store] the disk holds other data: leaving it untouched\n");
        return state = STORE_FOREIGN;
    }
    uart_puts(found ? "[store] settings and notes restored\n" : "[store] new disk\n");
    return state = STORE_OK;
}

enum store_state store_status(void) { return state; }
void store_touch(void) { dirty_at = time_ms() + 1; }

void store_flush(void) {
    if (!dirty_at) return;
    dirty_at = 0;
    if (state != STORE_OK) return;
    memset(&buf, 0, sizeof buf);
    buf.s.magic = MAGIC;
    buf.s.generation = ++generation;
    buf.s.size = sizeof saved;
    buf.s.data = saved;
    buf.s.checksum = slot_sum(&buf.s);
    if (transfer(1, (generation & 1) * SLOT_SECTORS)) {
        state = STORE_ERROR;
        uart_puts("[store] save FAILED\n");
    } else uart_puts("[store] saved\n");
}

void store_tick(void) { if (dirty_at && time_ms() > dirty_at + 1000) store_flush(); }
