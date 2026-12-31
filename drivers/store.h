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
    /* Only ever add at the end: older, shorter saves are still read. */
    uint32_t watch_id;                      /* the paired watch, or 0 */
    int32_t zone_minutes;                   /* east of UTC, as told by the watch */
    uint32_t zone_known;
};
extern struct saved saved;

enum store_state { STORE_NONE, STORE_OK, STORE_FOREIGN, STORE_ERROR };

enum store_state store_init(void);
enum store_state store_status(void);
void store_touch(void);             /* mark dirty; written shortly afterwards */
void store_tick(void);
void store_flush(void);

#endif
