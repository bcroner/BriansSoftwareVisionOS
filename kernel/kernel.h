/* SPDX-License-Identifier: AGPL-3.0-or-later */
#ifndef BV_KERNEL_H
#define BV_KERNEL_H

#include <stddef.h>
#include <stdint.h>

#define BV_VERSION "0.2.0"

#define RAM_BASE 0x40000000ULL
#define RAM_SIZE 0x08000000ULL          /* the OS uses 128 MiB */

/* MMIO goes through explicit single-register loads and stores: hypervisors
   cannot emulate the writeback or paired forms a compiler might choose. */
static inline uint32_t mmio_r32(uintptr_t a) {
    uint32_t v;
    __asm__ volatile("ldr %w0, [%1]" : "=r"(v) : "r"(a) : "memory");
    return v;
}
static inline void mmio_w32(uintptr_t a, uint32_t v) {
    __asm__ volatile("str %w0, [%1]" :: "rZ"(v), "r"(a) : "memory");
}
static inline void mmio_w64(uintptr_t a, uint64_t v) {
    __asm__ volatile("str %0, [%1]" :: "rZ"(v), "r"(a) : "memory");
}
static inline void dsb(void) { __asm__ volatile("dsb sy" ::: "memory"); }

void mmu_init(void);

void timer_init(void);
void irq_dispatch(void);
uint64_t time_ms(void);
void cpu_idle(void);                    /* sleep until the next 10 ms tick */

void psci_set_boot_el(unsigned el);
void system_off(void) __attribute__((noreturn));

void *kalloc(size_t bytes);             /* boot-time only; never freed */
void panic(const char *why) __attribute__((noreturn));

#endif
