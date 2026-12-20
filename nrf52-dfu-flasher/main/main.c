#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_system.h"
#include "esp_log.h"
#include "nvs_flash.h"

#include "board_clockstar_v2.h"
#include "tft_st7735.h"
#include "buttons.h"
#include "rgb_led.h"
#include "fw_library.h"
#include "usb_dfu_host.h"

static const char *TAG = "clockstar_dfu";

typedef enum {
    SCREEN_MENU = 0,
    SCREEN_USB_PROBE,
    SCREEN_CONFIRM,
    SCREEN_FLASHING,
    SCREEN_RESULT,
} ui_screen_t;

static fw_library_t s_lib;
static int s_cursor = 0;        /* 0..s_lib.count (last item = USB Host Probe) */
static ui_screen_t s_screen = SCREEN_MENU;
static bool s_usb_host_active = false;
static char s_result_msg[32] = {0};
static bool s_result_ok = false;

static void draw_header(const char *subtitle) {
    tft_fill(RV_BG_BLACK);
    tft_fill_rect(0, 0, 128, 22, RV_SURFACE);
    tft_fill_rect(0, 22, 128, 2, RV_PURPLE);
    tft_draw_text(4, 3, "REVERSEC", RV_LIME, RV_SURFACE);
    tft_draw_text(58, 3, "// DFU", RV_LILAC, RV_SURFACE);
    tft_draw_text(4, 13, subtitle, RV_MUTED, RV_SURFACE);
}

static void draw_footer(const char *hint) {
    tft_fill_rect(0, 115, 128, 13, RV_SURFACE);
    tft_fill_rect(0, 114, 128, 1, RV_SURFACE_HI);
    tft_draw_text(4, 118, hint, RV_LILAC, RV_SURFACE);
}

static void render_menu(void) {
    char sub[24];
    snprintf(sub, sizeof(sub), "LIB:%d PKG  %s", s_lib.count, s_usb_host_active ? "HOST" : "SAFE");
    draw_header(sub);

    int total_rows = s_lib.count + 1; /* +1 for [USB Host Probe] */
    int visible = 5;
    int start = 0;
    if (s_cursor >= visible) {
        start = s_cursor - visible + 1;
    }

    for (int row = 0; row < visible && (start + row) < total_rows; row++) {
        int idx = start + row;
        int y = 28 + row * 17;
        bool sel = (idx == s_cursor);
        uint16_t bg = sel ? RV_PURPLE : RV_BG_BLACK;
        uint16_t fg = sel ? RV_WHITE : RV_LILAC;

        tft_fill_rect(3, y, 122, 15, bg);
        if (sel) {
            tft_fill_rect(3, y, 3, 15, RV_LIME);
        }

        char label[32];
        if (idx < s_lib.count) {
            unsigned kb = (unsigned)((s_lib.items[idx].bin_size / 1024U) % 10000U);
            snprintf(label, sizeof(label), "%-14.14s %3uK",
                     s_lib.items[idx].name, kb);
        } else {
            snprintf(label, sizeof(label), "[USB Host Probe]");
            fg = sel ? RV_LIME : RV_PURPLE_LT;
        }
        tft_draw_text(9, y + 4, label, fg, bg);
    }

    if (s_lib.count == 0) {
        tft_draw_text(6, 52, "No FW in /fwlib", RV_MUTED, RV_BG_BLACK);
        tft_draw_text(6, 64, "Use clockstar_fwlib", RV_MUTED, RV_BG_BLACK);
        tft_draw_text(6, 74, "on Mac to sync.", RV_MUTED, RV_BG_BLACK);
    }

    draw_footer("U/D:Nav SEL:Go ALT:Rst");
    tft_flush();
}

static void render_usb_probe(void) {
    draw_header("STAGE 1: USB PROBE");

    usb_dev_info_t dev;
    usb_dfu_host_get_device(&dev);
    bool vbus = vbus_is_present();

    char line[24];
    snprintf(line, sizeof(line), "VBUS 5V: %s", vbus ? "HIGH" : "LOW ");
    tft_draw_text(6, 30, line, vbus ? RV_LIME : RV_RED, RV_BG_BLACK);

    if (dev.kind == USB_DEV_NONE) {
        tft_draw_text(6, 46, "Waiting for USB...", RV_LILAC, RV_BG_BLACK);
        tft_draw_text(6, 60, "Plug nRF52840 via", RV_MUTED, RV_BG_BLACK);
        tft_draw_text(6, 70, "powered OTG Y-cable.", RV_MUTED, RV_BG_BLACK);
        rgb_led_set(false, false, true); /* Blue = waiting */
    } else {
        snprintf(line, sizeof(line), "VID: 0x%04X", dev.vid);
        tft_draw_text(6, 46, line, RV_WHITE, RV_BG_BLACK);
        snprintf(line, sizeof(line), "PID: 0x%04X", dev.pid);
        tft_draw_text(6, 58, line, RV_WHITE, RV_BG_BLACK);

        if (dev.kind == USB_DEV_NORDIC_DFU) {
            tft_fill_rect(4, 74, 120, 16, RV_SURFACE);
            tft_draw_text(8, 78, "NORDIC DFU READY!", RV_LIME, RV_SURFACE);
            rgb_led_set(false, true, false); /* Green = DFU ready */
        } else if (dev.kind == USB_DEV_WHAD_BUTTERFLY) {
            tft_fill_rect(4, 74, 120, 26, RV_SURFACE);
            tft_draw_text(8, 77, "WHAD BUTTERFLY", RV_PURPLE_LT, RV_SURFACE);
            tft_draw_text(8, 88, "Press dongle RST!", RV_LIME, RV_SURFACE);
            rgb_led_set(true, false, true); /* Purple = WHAD app mode */
        } else {
            tft_draw_text(6, 76, "Unknown USB Device", RV_MUTED, RV_BG_BLACK);
        }
    }

    draw_footer("ALT: Reboot->PC Mode");
    tft_flush();
}

static void render_confirm(void) {
    const fw_pkg_t *pkg = &s_lib.items[s_cursor];
    draw_header("CONFIRM FLASH");

    tft_fill_rect(4, 29, 120, 44, RV_SURFACE);
    tft_draw_rect(4, 29, 120, 44, RV_PURPLE);
    tft_draw_text(8, 34, pkg->name, RV_LIME, RV_SURFACE);

    char info[24];
    snprintf(info, sizeof(info), "BIN: %u bytes", (unsigned)pkg->bin_size);
    tft_draw_text(8, 48, info, RV_WHITE, RV_SURFACE);
    snprintf(info, sizeof(info), "DAT: %u bytes", (unsigned)pkg->dat_size);
    tft_draw_text(8, 59, info, RV_LILAC, RV_SURFACE);

    tft_draw_text(6, 80, "1. Put nRF in DFU", RV_MUTED, RV_BG_BLACK);
    tft_draw_text(6, 91, "2. Connect OTG+5V", RV_MUTED, RV_BG_BLACK);
    tft_draw_text(6, 102, "3. Press SELECT", RV_LIME, RV_BG_BLACK);

    draw_footer("SEL:Flash  ALT:Back");
    tft_flush();
}

static void on_dfu_progress(void *ctx, const char *stage, int percent) {
    (void)ctx;
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;

    draw_header("FLASHING NRF52");
    tft_draw_text(6, 34, s_lib.items[s_cursor].name, RV_WHITE, RV_BG_BLACK);

    char st_line[24];
    snprintf(st_line, sizeof(st_line), "%-8s %3d%%", stage, percent);
    tft_draw_text(6, 52, st_line, RV_LILAC, RV_BG_BLACK);

    /* Reversec lime progress bar */
    tft_draw_rect(6, 68, 116, 16, RV_PURPLE);
    tft_fill_rect(8, 70, 112, 12, RV_SURFACE);
    int fill_w = (112 * percent) / 100;
    if (fill_w > 0) {
        tft_fill_rect(8, 70, fill_w, 12, RV_LIME);
    }

    draw_footer("ALT: Cancel");
    tft_flush();
}

static bool on_dfu_cancel(void *ctx) {
    (void)ctx;
    return buttons_poll() == BTN_ALT;
}

static void render_result(void) {
    draw_header(s_result_ok ? "FLASH COMPLETE" : "FLASH FAILED");

    tft_fill_rect(6, 36, 116, 36, RV_SURFACE);
    tft_draw_rect(6, 36, 116, 36, s_result_ok ? RV_LIME : RV_RED);
    tft_draw_text(12, 44, s_result_ok ? "SUCCESS!" : "ERROR:", s_result_ok ? RV_LIME : RV_RED, RV_SURFACE);
    tft_draw_text(12, 56, s_result_msg, RV_WHITE, RV_SURFACE);

    tft_draw_text(6, 84, s_result_ok ? "Unplug nRF stick &" : "Check DFU mode &", RV_LILAC, RV_BG_BLACK);
    tft_draw_text(6, 95, s_result_ok ? "use with WHAD!" : "5V OTG power.", RV_LILAC, RV_BG_BLACK);

    draw_footer("SEL/ALT: Menu");
    tft_flush();
}

static void run_flash_flow(void) {
    s_screen = SCREEN_FLASHING;
    rgb_led_set(false, false, true); /* Blue = active */

    if (!s_usb_host_active) {
        on_dfu_progress(NULL, "USB INIT", 0);
        if (usb_dfu_host_start() != ESP_OK) {
            s_result_ok = false;
            snprintf(s_result_msg, sizeof(s_result_msg), "USB HOST FAIL");
            rgb_led_set(true, false, false);
            s_screen = SCREEN_RESULT;
            render_result();
            return;
        }
        s_usb_host_active = true;
    }

    /* Wait up to 15s for Nordic DFU device */
    on_dfu_progress(NULL, "WAIT DFU", 0);
    usb_dev_info_t dev = {0};
    for (int i = 0; i < 150; i++) {
        usb_dfu_host_get_device(&dev);
        if (dev.kind == USB_DEV_NORDIC_DFU) break;
        if (buttons_poll() == BTN_ALT) {
            s_result_ok = false;
            snprintf(s_result_msg, sizeof(s_result_msg), "CANCELLED");
            rgb_led_set(true, false, false);
            s_screen = SCREEN_RESULT;
            render_result();
            return;
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }

    if (dev.kind != USB_DEV_NORDIC_DFU) {
        s_result_ok = false;
        snprintf(s_result_msg, sizeof(s_result_msg), "NO DFU DONGLE");
        rgb_led_set(true, false, false);
        s_screen = SCREEN_RESULT;
        render_result();
        return;
    }

    const fw_pkg_t *pkg = &s_lib.items[s_cursor];
    dfu_status_t st = usb_dfu_host_flash_package(
        pkg->dat_path, pkg->bin_path, on_dfu_progress, on_dfu_cancel, NULL
    );

    s_result_ok = (st == DFU_OK);
    snprintf(s_result_msg, sizeof(s_result_msg), "%s", dfu_status_str(st));
    rgb_led_set(!s_result_ok, s_result_ok, false);
    s_screen = SCREEN_RESULT;
    render_result();
}

void app_main(void) {
    ESP_LOGI(TAG, "Clockstar 2.0 Reversec nRF52840 DFU Flasher starting...");

    nvs_flash_init();
    rgb_led_init();
    buttons_init();
    tft_init();

    /* Brief purple LED pulse on boot; keep USB Serial/JTAG active for safe PC flashing */
    rgb_led_set(true, false, true);
    fw_library_mount();
    fw_library_scan(&s_lib);
    vTaskDelay(pdMS_TO_TICKS(150));
    rgb_led_set(false, false, false);

    render_menu();

    int probe_tick = 0;
    while (1) {
        button_id_t btn = buttons_poll();

        if (s_screen == SCREEN_MENU) {
            int total_rows = s_lib.count + 1;
            if (btn == BTN_UP) {
                s_cursor = (s_cursor - 1 + total_rows) % total_rows;
                render_menu();
            } else if (btn == BTN_DOWN) {
                s_cursor = (s_cursor + 1) % total_rows;
                render_menu();
            } else if (btn == BTN_SELECT) {
                if (s_cursor == s_lib.count) {
                    /* Enter Stage 1 USB Host Probe mode */
                    if (!s_usb_host_active) {
                        usb_dfu_host_start();
                        s_usb_host_active = true;
                    }
                    s_screen = SCREEN_USB_PROBE;
                    render_usb_probe();
                } else {
                    s_screen = SCREEN_CONFIRM;
                    render_confirm();
                }
            } else if (btn == BTN_ALT) {
                /* Reboot back into clean USB Serial/JTAG mode */
                esp_restart();
            }
        } else if (s_screen == SCREEN_USB_PROBE) {
            if (btn == BTN_ALT) {
                /* Reboot restores USB Serial/JTAG PHY for Mac esptool access */
                esp_restart();
            }
            if (++probe_tick >= 10) {
                probe_tick = 0;
                render_usb_probe();
            }
        } else if (s_screen == SCREEN_CONFIRM) {
            if (btn == BTN_ALT) {
                s_screen = SCREEN_MENU;
                render_menu();
            } else if (btn == BTN_SELECT) {
                run_flash_flow();
            }
        } else if (s_screen == SCREEN_RESULT) {
            if (btn == BTN_SELECT || btn == BTN_ALT) {
                rgb_led_set(false, false, false);
                s_screen = SCREEN_MENU;
                render_menu();
            }
        }

        vTaskDelay(pdMS_TO_TICKS(30));
    }
}
