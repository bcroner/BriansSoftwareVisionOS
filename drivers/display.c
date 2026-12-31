/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* QEMU ramfb, configured through fw_cfg DMA. Double buffered, so the host never
   scans out a half-drawn frame of the slow part of the work. */
#include "display.h"
#include "kernel.h"
#include "klib.h"
#include "uart.h"

#define FW_CFG 0x09020000UL
enum { DMA_ERROR = 1, DMA_READ = 2, DMA_SELECT = 8, DMA_WRITE = 16 };

struct dma { uint32_t control, length; uint64_t address; };
struct file { uint32_t size; uint16_t select, reserved; char name[56]; };
struct ramfb { uint64_t addr; uint32_t fourcc, flags, width, height, stride; } __attribute__((packed));

static uint32_t *front, *back;

static int fw_dma(uint32_t control, void *buf, uint32_t len) {
    static volatile struct dma d __attribute__((aligned(16)));
    d.control = __builtin_bswap32(control);
    d.length = __builtin_bswap32(len);
    d.address = __builtin_bswap64((uint64_t)(uintptr_t)buf);
    dsb();
    mmio_w64(FW_CFG + 0x10, __builtin_bswap64((uint64_t)(uintptr_t)&d));
    dsb();
    uint32_t c;
    while ((c = __builtin_bswap32(d.control)) & ~(uint32_t)DMA_ERROR) dsb();
    return c & DMA_ERROR ? -1 : 0;
}

int display_init(void) {
    static uint32_t count;
    static struct file f;
    static struct ramfb cfg;

    if (fw_dma((0x19u << 16) | DMA_SELECT | DMA_READ, &count, 4)) return -1;
    for (uint32_t i = __builtin_bswap32(count); i; i--) {
        if (fw_dma(DMA_READ, &f, sizeof f)) return -1;
        if (memcmp(f.name, "etc/ramfb", 10)) continue;

        front = kalloc(DISPLAY_W * DISPLAY_H * 4);
        back = kalloc(DISPLAY_W * DISPLAY_H * 4);
        memset(front, 0, DISPLAY_W * DISPLAY_H * 4);
        cfg.addr = __builtin_bswap64((uint64_t)(uintptr_t)front);
        cfg.fourcc = __builtin_bswap32(0x34325258u);        /* XR24 */
        cfg.width = __builtin_bswap32(DISPLAY_W);
        cfg.height = __builtin_bswap32(DISPLAY_H);
        cfg.stride = __builtin_bswap32(DISPLAY_W * 4);
        if (fw_dma(((uint32_t)__builtin_bswap16(f.select) << 16) | DMA_SELECT | DMA_WRITE,
                   &cfg, sizeof cfg)) return -1;
        uart_puts("[display] ramfb 1280x720 ready\n");
        return 0;
    }
    uart_puts("[display] no ramfb device: running without a picture\n");
    return -1;
}

uint32_t *display_backbuffer(void) { return back; }
void display_present(void) { memcpy(front, back, DISPLAY_W * DISPLAY_H * 4); dsb(); }
