/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Small virtio-mmio transport shared by the input and block drivers. Handles
   both the legacy (version 1) and modern (version 2) register layouts. */
#ifndef BV_VIRTIO_H
#define BV_VIRTIO_H

#include <stdint.h>

#define VQ_SIZE 16u

struct vq_desc { uint64_t addr; uint32_t len; uint16_t flags, next; };
struct vq_avail { uint16_t flags, idx, ring[VQ_SIZE]; };
struct vq_used_elem { uint32_t id, len; };
struct vq_used { uint16_t flags, idx; struct vq_used_elem ring[VQ_SIZE]; };

#define VQ_F_NEXT 1u
#define VQ_F_WRITE 2u

struct virtq {
    struct vq_desc desc[VQ_SIZE];
    volatile struct vq_avail avail;
    uint8_t pad[4096 - sizeof(struct vq_desc) * VQ_SIZE - sizeof(struct vq_avail)];
    volatile struct vq_used used;
} __attribute__((aligned(4096)));

struct virtio_dev {
    uintptr_t base;
    uint32_t version;
    uint16_t last_used;
};

/* Find the nth device with this id; returns its MMIO base or 0. */
uintptr_t virtio_find(uint32_t device_id, int nth);
/* Reset the device, negotiate no optional features and attach queue 0. */
int virtio_start(struct virtio_dev *d, uintptr_t base, struct virtq *q);
void virtio_submit(struct virtio_dev *d, struct virtq *q, uint16_t head);
/* Next completed descriptor id, or -1. */
int virtio_reap(struct virtio_dev *d, struct virtq *q);
uint32_t virtio_config32(const struct virtio_dev *d, uint32_t off);

#endif
