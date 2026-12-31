/* SPDX-License-Identifier: AGPL-3.0-or-later */
/* Built with -mgeneral-regs-only: nothing here may touch FP/SIMD registers. */
#include "kernel.h"
#include "uart.h"

#define GICD 0x08000000UL
#define GICC 0x08010000UL
#define TIMER_PPI 27u                   /* EL1 virtual timer */
#define TICK_HZ 100u

static uint64_t cnt_freq, tick_interval;

static uint64_t counter(void) {
    uint64_t v;
    __asm__ volatile("isb; mrs %0, cntvct_el0" : "=r"(v));
    return v;
}

uint64_t time_ms(void) {
    return cnt_freq ? counter() / (cnt_freq / 1000u) : 0;
}

static void arm_timer(void) {
    __asm__ volatile("msr cntv_tval_el0, %0; isb" :: "r"(tick_interval));
}

void timer_init(void) {
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(cnt_freq));
    tick_interval = cnt_freq / TICK_HZ;

    mmio_w32(GICD + 0x000, 0);
    mmio_w32(GICD + 0x100, 1u << TIMER_PPI);    /* ISENABLER0 */
    mmio_w32(GICD + 0x000, 1);
    mmio_w32(GICC + 0x004, 0xff);               /* priority mask: allow all */
    mmio_w32(GICC + 0x000, 1);

    arm_timer();
    __asm__ volatile("msr cntv_ctl_el0, %0; isb" :: "r"((uint64_t)1));
    __asm__ volatile("msr daifclr, #2");
}

void irq_dispatch(void) {
    uint32_t iar = mmio_r32(GICC + 0x00c);
    uint32_t id = iar & 0x3ffu;
    if (id >= 1020u) return;                    /* spurious */
    if (id == TIMER_PPI) arm_timer();
    mmio_w32(GICC + 0x010, iar);
}

void cpu_idle(void) { __asm__ volatile("wfi"); }

static void put_hex(uint64_t v) {
    uart_puts("0x");
    for (int s = 60; s >= 0; s -= 4) uart_putc("0123456789abcdef"[(v >> s) & 15]);
}

void fault_dispatch(const uint64_t *regs) {
    static int nested;
    uint64_t esr, far;
    __asm__ volatile("mrs %0, esr_el1; mrs %1, far_el1" : "=r"(esr), "=r"(far));
    if (nested++) system_off();
    uart_puts("\n[PANIC] CPU exception  ESR=");
    put_hex(esr);
    uart_puts(" ELR=");
    put_hex(regs[31]);
    uart_puts(" FAR=");
    put_hex(far);
    uart_puts(" LR=");
    put_hex(regs[30]);
    uart_puts("\n");
    system_off();
}

/* ---- Power (PSCI) ------------------------------------------------------- */

static unsigned boot_el = 1;
void psci_set_boot_el(unsigned el) { boot_el = el; }

void system_off(void) {
    register uint64_t x0 __asm__("x0") = 0x84000008u;   /* SYSTEM_OFF */
    /* QEMU offers PSCI over SMC when the guest owns EL2, and HVC otherwise. */
    if (boot_el >= 2) __asm__ volatile("smc #0" : "+r"(x0) :: "memory");
    else              __asm__ volatile("hvc #0" : "+r"(x0) :: "memory");
    __asm__ volatile("msr daifset, #0xf");
    for (;;) __asm__ volatile("wfe");
}

void panic(const char *why) {
    uart_puts("\n[PANIC] ");
    uart_puts(why);
    uart_puts("\n");
    system_off();
}
