/* SPDX-License-Identifier: AGPL-3.0-or-later */
#include "kernel.h"
#include "input.h"
#include "netstack.h"
#include "shell.h"
#include "store.h"
#include "uart.h"
#include "watch.h"

#define UART0 0x09000000UL                  /* PL011 */
enum { UART_DR = 0x00, UART_FR = 0x18, UART_LCRH = 0x2c, UART_CR = 0x30 };

static void uart_init(void) {
    mmio_w32(UART0 + UART_CR, 0);
    mmio_w32(UART0 + UART_LCRH, 3u << 5 | 1u << 4);         /* 8 bits, FIFOs on */
    mmio_w32(UART0 + UART_CR, 1u << 0 | 1u << 8 | 1u << 9);
}
void uart_putc(char c) {
    if (c == '\n') uart_putc('\r');
    while (mmio_r32(UART0 + UART_FR) & 1u << 5) {}          /* transmit FIFO full */
    mmio_w32(UART0 + UART_DR, (uint8_t)c);
}
void uart_puts(const char *s) { while (*s) uart_putc(*s++); }
int uart_getc_nonblocking(void) {
    if (mmio_r32(UART0 + UART_FR) & 1u << 4) return -1;
    return (int)(mmio_r32(UART0 + UART_DR) & 0xff);
}

void *kalloc(size_t bytes) {
    extern char _heap_start[];
    static uintptr_t next;
    if (!next) next = (uintptr_t)_heap_start;
    uintptr_t p = (next + 63) & ~(uintptr_t)63;
    if (p + bytes > RAM_BASE + RAM_SIZE) panic("out of memory");
    next = p + bytes;
    return (void *)p;
}

void kmain(unsigned boot_el) {
    psci_set_boot_el(boot_el);
    uart_init();
    uart_puts("\n[BriansSoftwareVisionOS v" BV_VERSION "] Booting Spatial ARM64 Compositor...\n");
    mmu_init();
    timer_init();
    store_init();
    input_init();
    net_start();
    shell_init();
    watch_start();
    uart_puts("[boot] ready\n");

    for (;;) {
        struct input_event ev;
        net_poll();
        for (int n = 0; n < 64 && input_poll(&ev); n++) shell_event(&ev);
        watch_poll();
        shell_tick();
        store_tick();
        cpu_idle();
    }
}
