/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Identity map with caches on. RAM must be Normal memory: with the MMU off all
   memory is Device memory, where any unaligned access faults. Address 0 is left
   unmapped so that null dereferences are caught. */
#include "kernel.h"

#define DESC_BLOCK 0x1ULL
#define DESC_TABLE 0x3ULL
#define ATTR_IDX(n) ((uint64_t)(n) << 2)
#define SH_INNER (3ULL << 8)
#define ACCESS_FLAG (1ULL << 10)
#define NO_EXEC ((1ULL << 53) | (1ULL << 54))

static uint64_t l1[512] __attribute__((aligned(4096)));
static uint64_t l2_dev[512] __attribute__((aligned(4096)));

void mmu_init(void) {
    /* 0x08000000-0x0fffffff: GIC, UART, RTC, fw_cfg and virtio-mmio. */
    for (uint64_t i = 64; i < 128; i++)
        l2_dev[i] = (i << 21) | NO_EXEC | ACCESS_FLAG | ATTR_IDX(0) | DESC_BLOCK;
    l1[0] = (uint64_t)(uintptr_t)l2_dev | DESC_TABLE;
    l1[1] = RAM_BASE | ACCESS_FLAG | SH_INNER | ATTR_IDX(1) | DESC_BLOCK;

    uint64_t mair = 0x00ULL | (0xffULL << 8);   /* 0: Device-nGnRnE, 1: Normal WB */
    uint64_t tcr = 25ULL                        /* T0SZ: 39-bit addresses */
                 | (1ULL << 8) | (1ULL << 10)   /* table walks: write-back */
                 | (3ULL << 12)                 /* inner shareable */
                 | (1ULL << 23)                 /* no TTBR1 walks */
                 | (2ULL << 32);                /* 40-bit physical */
    uint64_t sctlr;
    __asm__ volatile(
        "dsb sy\n"
        "msr mair_el1, %1\n"
        "msr tcr_el1, %2\n"
        "msr ttbr0_el1, %3\n"
        "isb\n"
        "tlbi vmalle1\n"
        "ic iallu\n"
        "dsb sy\n"
        "isb\n"
        "mrs %0, sctlr_el1\n"
        : "=&r"(sctlr) : "r"(mair), "r"(tcr), "r"((uint64_t)(uintptr_t)l1) : "memory");
    sctlr |= (1u << 0) | (1u << 2) | (1u << 12);    /* MMU, D-cache, I-cache */
    sctlr &= ~(1ULL << 1);                          /* unaligned access is fine */
    __asm__ volatile("msr sctlr_el1, %0; isb" :: "r"(sctlr) : "memory");
}
