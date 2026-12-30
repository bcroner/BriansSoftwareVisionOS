#include <stdint.h>
#include "ramfb.h"
#include "uart.h"
#include "bs_net.h"

static int eye_cursor = 0;
static int passthrough_mode = 0;
static char safari_dns_str[32] = "ENTER: RESOLVE";

static const char *spatial_windows[3] = {
    "SAFARI SPATIAL",
    "PHOTOS 3D",
    "ENVIRONMENTS"
};

void vision_shell_init(void) {
    eye_cursor = 0;
    passthrough_mode = 0;
}

void vision_shell_handle_key(char key) {
    if (key == ' ' || key == '\t') {
        passthrough_mode = !passthrough_mode;
        uart_puts("[Digital Crown] Toggled Passthrough Immersion\n");
    } else if (key == 'w' || key == 'W' || key == 'k' || key == 'K') {
        eye_cursor = (eye_cursor + 2) % 3;
    } else if (key == 's' || key == 'S' || key == 'j' || key == 'J') {
        eye_cursor = (eye_cursor + 1) % 3;
    } else if (key == '\r' || key == '\n') {
        uint32_t ip = 0;
        if (bs_net_dns_lookup("example.com", &ip) == 0) {
            bs_net_format_ip(ip, safari_dns_str);
            uart_puts("[Safari Spatial] example.com -> ");
            uart_puts(safari_dns_str);
            uart_puts("\n");
        }
    }
}

void vision_shell_render_frame(uint32_t tick) {
    (void)tick;
    /* Simulated passthrough backdrop vs dark spatial environment */
    fb_clear(passthrough_mode ? 0x001E2836 : 0x0007090F);

    /* Top spatial status pill */
    fb_fill_rect(78, 16, 240, 26, 0x001A2230);
    fb_draw_string(96, 22, "BRIANSVISIONOS", 0x005AC8FA, 2);

    /* Floating glassmorphic spatial window cards */
    for (int i = 0; i < 3; i++) {
        int y = 64 + i * 116;
        uint32_t border = (i == eye_cursor) ? 0x00FFFFFF : 0x002C3748;
        fb_fill_rect(26, y, 344, 100, border);
        fb_fill_rect(30, y + 4, 336, 92, 0x00121824);
        fb_draw_string(46, y + 20, spatial_windows[i], 0x00FFFFFF, 2);
        if (i == 0) {
            fb_draw_string(46, y + 54, safari_dns_str, 0x0034C759, 2);
        } else if (i == 1) {
            fb_draw_string(46, y + 54, "PANORAMA READY", 0x005AC8FA, 2);
        } else {
            fb_draw_string(46, y + 54, passthrough_mode ? "PASSTHROUGH ON" : "MOUNT HOOD", 0x00FF9500, 2);
        }
    }

    /* Bottom VisionOS window drag bar & close dot */
    fb_fill_rect(138, 444, 120, 8, 0x008E8E93);
    fb_fill_rect(114, 442, 12, 12, 0x00FF3B30);
}
