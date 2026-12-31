/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* What survives a restart: settings and the note, on a virtio-blk disk. */
#ifndef BV_STORE_H
#define BV_STORE_H

#include <stdint.h>

#define NOTE_MAX 4000

struct saved {
    uint32_t environment, immersion, stereo;
    uint32_t note_len;
    char note[NOTE_MAX];
};
extern struct saved saved;

enum store_state { STORE_NONE, STORE_OK, STORE_FOREIGN, STORE_ERROR };

enum store_state store_init(void);
enum store_state store_status(void);
void store_touch(void);             /* mark dirty; written shortly afterwards */
void store_tick(void);
void store_flush(void);

#endif
