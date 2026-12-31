/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include "virtio.h"
#include "kernel.h"

#define SLOT_BASE 0x0a000000UL
#define SLOT_STRIDE 0x200UL
#define SLOTS 32

enum {
    R_MAGIC = 0x00, R_VERSION = 0x04, R_DEVICE = 0x08,
    R_DRV_FEAT = 0x20, R_DRV_FEAT_SEL = 0x24, R_PAGE_SIZE = 0x28,
    R_Q_SEL = 0x30, R_Q_MAX = 0x34, R_Q_NUM = 0x38, R_Q_ALIGN = 0x3c, R_Q_PFN = 0x40,
    R_Q_READY = 0x44, R_Q_NOTIFY = 0x50, R_INT_STATUS = 0x60, R_INT_ACK = 0x64,
    R_STATUS = 0x70, R_Q_DESC = 0x80, R_Q_DRV = 0x90, R_Q_DEV = 0xa0, R_CONFIG = 0x100
};
enum { S_ACK = 1, S_DRIVER = 2, S_DRIVER_OK = 4, S_FEATURES_OK = 8 };

uintptr_t virtio_find(uint32_t device_id, int nth) {
    for (int i = 0; i < SLOTS; i++) {
        uintptr_t b = SLOT_BASE + (uintptr_t)i * SLOT_STRIDE;
        if (mmio_r32(b + R_MAGIC) == 0x74726976u && mmio_r32(b + R_DEVICE) == device_id && nth-- == 0)
            return b;
    }
    return 0;
}

static void set_addr(uintptr_t reg, const volatile void *p) {
    uint64_t a = (uint64_t)(uintptr_t)p;
    mmio_w32(reg, (uint32_t)a);
    mmio_w32(reg + 4, (uint32_t)(a >> 32));
}

int virtio_start(struct virtio_dev *d, uintptr_t base, struct virtq *q) {
    uint32_t st = S_ACK | S_DRIVER;
    d->base = base;
    d->version = mmio_r32(base + R_VERSION);
    d->last_used = 0;

    mmio_w32(base + R_STATUS, 0);
    mmio_w32(base + R_STATUS, S_ACK);
    mmio_w32(base + R_STATUS, st);
    mmio_w32(base + R_DRV_FEAT_SEL, 0);
    mmio_w32(base + R_DRV_FEAT, 0);
    if (d->version >= 2) {
        mmio_w32(base + R_DRV_FEAT_SEL, 1);
        mmio_w32(base + R_DRV_FEAT, 1);             /* VIRTIO_F_VERSION_1 */
        st |= S_FEATURES_OK;
        mmio_w32(base + R_STATUS, st);
        if (!(mmio_r32(base + R_STATUS) & S_FEATURES_OK)) return -1;
    } else {
        mmio_w32(base + R_PAGE_SIZE, 4096);
    }

    mmio_w32(base + R_Q_SEL, 0);
    if (mmio_r32(base + R_Q_MAX) < VQ_SIZE) return -1;
    mmio_w32(base + R_Q_NUM, VQ_SIZE);
    if (d->version >= 2) {
        set_addr(base + R_Q_DESC, q->desc);
        set_addr(base + R_Q_DRV, &q->avail);
        set_addr(base + R_Q_DEV, &q->used);
        dsb();
        mmio_w32(base + R_Q_READY, 1);
    } else {
        mmio_w32(base + R_Q_ALIGN, 4096);
        mmio_w32(base + R_Q_PFN, (uint32_t)((uintptr_t)q >> 12));
    }
    mmio_w32(base + R_STATUS, st | S_DRIVER_OK);
    return 0;
}

void virtio_submit(struct virtio_dev *d, struct virtq *q, uint16_t head) {
    uint16_t idx = q->avail.idx;
    q->avail.ring[idx % VQ_SIZE] = head;
    dsb();
    q->avail.idx = (uint16_t)(idx + 1);
    dsb();
    mmio_w32(d->base + R_Q_NOTIFY, 0);
}

int virtio_reap(struct virtio_dev *d, struct virtq *q) {
    dsb();
    if (d->last_used == q->used.idx) return -1;
    dsb();
    uint32_t id = q->used.ring[d->last_used % VQ_SIZE].id;
    d->last_used++;
    uint32_t isr = mmio_r32(d->base + R_INT_STATUS);
    if (isr) mmio_w32(d->base + R_INT_ACK, isr);
    return id < VQ_SIZE ? (int)id : -1;
}

uint32_t virtio_config32(const struct virtio_dev *d, uint32_t off) {
    return mmio_r32(d->base + R_CONFIG + off);
}
