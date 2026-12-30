#include <stdint.h>
#include "ramfb.h"
#include "uart.h"
#include "virtio_kbd.h"
#include "virtio_net.h"
#include "bs_net.h"

#define UART0_DR     ((volatile uint32_t *)0x09000000ULL)
#define UART0_FR     ((volatile uint32_t *)0x09000018ULL)
#define UART0_CR     ((volatile uint32_t *)0x09000030ULL)
#define UART_FR_RXFE (1u << 4)

extern void vision_shell_init(void);
extern void vision_shell_handle_key(char key);
extern void vision_shell_render_frame(uint32_t tick);

void uart_init(void) {
    *UART0_CR = 0x0u;
    *UART0_CR = (1u << 0) | (1u << 8) | (1u << 9);
}

void uart_putc(char c) {
    if (c == '\n') *UART0_DR = '\r';
    *UART0_DR = (uint32_t)c;
}

void uart_puts(const char *s) {
    while (*s) uart_putc(*s++);
}

int uart_getc_nonblocking(void) {
    if (*UART0_FR & UART_FR_RXFE) return -1;
    return (int)(*UART0_DR & 0xFFu);
}

void kmain(void) {
    uart_init();
    uart_puts("\n[BriansSoftwareVisionOS v0.1.0] Booting Spatial ARM64 Compositor...\n");

    ramfb_init();
    virtio_kbd_init();
    if (virtio_net_init() == 0) {
        bs_net_nic_ops_t ops = {
            .send_frame = virtio_net_send,
            .recv_frame = virtio_net_recv,
            .get_mac    = virtio_net_get_mac,
            .log        = uart_puts
        };
        bs_net_init(&ops);
    }

    vision_shell_init();
    vision_shell_render_frame(0);

    uint32_t tick = 0;
    while (1) {
        bs_net_poll();
        int ch = virtio_kbd_poll_key();
        if (ch < 0) ch = uart_getc_nonblocking();

        if (ch >= 0) {
            if (ch == 'q' || ch == 'Q') {
                uart_puts("\n[VisionOS] Shutting down...\n");
                break;
            }
            vision_shell_handle_key((char)ch);
            vision_shell_render_frame(tick);
        }
        for (volatile int d = 0; d < 20000; d++) {}
        tick++;
    }
}
