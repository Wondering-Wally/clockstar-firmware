#include "board_clockstar_v2.h"

#include <stdbool.h>
#include "esp_efuse.h"
#include "esp_log.h"

static const char *TAG = "board";

/* Clockstar 2.0 (ESP32-S3, PID 0x0008, Rev 2) */
static const board_pins_t s_clockstar_v2 = {
    .name       = "Clockstar 2.0",
    .btn_up     = 40,
    .btn_down   = 38,
    .btn_select = 39,
    .btn_alt    = 37,
    .rgb_r      = 8,
    .rgb_g      = 7,
    .rgb_b      = 6,
    .tft_sck    = 48,
    .tft_mosi   = 34,
    .tft_dc     = 33,
    .tft_rst    = 47,
    .tft_bl     = 9,
    .buzz       = 11,
    .usb_vbus   = 36,
    .pwdn       = -1,
    .tft_madctl = 0xC0, /* MY|MX (rotation 2 = 180 deg) */
    .tft_x_off  = 0,
    .tft_y_off  = 32,
};

/* CircuitMess Artemis Watch (ESP32-S3, PID 0x0003, Rev 3: 128x160 GRAM, rot 3) */
static const board_pins_t s_artemis_rev3 = {
    .name       = "Artemis Watch R3",
    .btn_up     = 1,
    .btn_down   = 2,
    .btn_select = 3,
    .btn_alt    = 21,
    .rgb_r      = 14,
    .rgb_g      = 12,
    .rgb_b      = 13,
    .tft_sck    = 36,
    .tft_mosi   = 35,
    .tft_dc     = 48,
    .tft_rst    = 34,
    .tft_bl     = 33,
    .buzz       = 47,
    .usb_vbus   = 42,
    .pwdn       = 37,
    .tft_madctl = 0xA0, /* MY|MV (rotation 3 = 270 deg, matching GC_Artemis-Firmware) */
    .tft_x_off  = 32,   /* memory_height(160) - panel_height(128) - offset_y(0) */
    .tft_y_off  = 0,
};

/* CircuitMess Artemis Watch (ESP32-S3, PID 0x0003, Rev 2: 132x132 GRAM, rot 3) */
static const board_pins_t s_artemis_rev2 = {
    .name       = "Artemis Watch R2",
    .btn_up     = 1,
    .btn_down   = 2,
    .btn_select = 3,
    .btn_alt    = 21,
    .rgb_r      = 14,
    .rgb_g      = 12,
    .rgb_b      = 13,
    .tft_sck    = 36,
    .tft_mosi   = 35,
    .tft_dc     = 48,
    .tft_rst    = 34,
    .tft_bl     = 33,
    .buzz       = 47,
    .usb_vbus   = 42,
    .pwdn       = 37,
    .tft_madctl = 0xA0, /* MY|MV (rotation 3 = 270 deg, matching GC_Artemis-Firmware) */
    .tft_x_off  = 3,    /* memory_height(132) - panel_height(128) - offset_y(1) */
    .tft_y_off  = 2,    /* offset_x(2) */
};

/* CircuitMess Artemis Watch (ESP32-S3, PID 0x0003, Rev 0/1: 132x132 GRAM, rot 1) */
static const board_pins_t s_artemis_rev01 = {
    .name       = "Artemis Watch R1",
    .btn_up     = 9,
    .btn_down   = 10,
    .btn_select = 8,
    .btn_alt    = 21,
    .rgb_r      = 33,
    .rgb_g      = 34,
    .rgb_b      = 48,
    .tft_sck    = 41,
    .tft_mosi   = 40,
    .tft_dc     = 39,
    .tft_rst    = 38,
    .tft_bl     = 37,
    .buzz       = 11,
    .usb_vbus   = 47,
    .pwdn       = 42,
    .tft_madctl = 0x60, /* MX|MV (rotation 1 = 90 deg) */
    .tft_x_off  = 1,
    .tft_y_off  = 2,
};

static const board_pins_t *s_detected = NULL;

const board_pins_t *board_get_pins(void) {
    if (s_detected != NULL) {
        return s_detected;
    }

    uint16_t pid = 0;
    uint8_t rev = 0;
    const esp_efuse_desc_t pid_desc = { EFUSE_BLK3, 16, 16 };
    const esp_efuse_desc_t rev_desc = { EFUSE_BLK3, 32, 8 };
    const esp_efuse_desc_t *pid_blob[] = { &pid_desc, NULL };
    const esp_efuse_desc_t *rev_blob[] = { &rev_desc, NULL };

    esp_efuse_read_field_blob(pid_blob, &pid, 16);
    esp_efuse_read_field_blob(rev_blob, &rev, 8);

    if (pid == CM_PID_ARTEMIS) {
        if (rev >= 3) {
            s_detected = &s_artemis_rev3;
        } else if (rev == 2) {
            s_detected = &s_artemis_rev2;
        } else {
            s_detected = &s_artemis_rev01;
        }
    } else {
        s_detected = &s_clockstar_v2;
    }

    ESP_LOGI(TAG, "Detected %s (eFuse PID=0x%04x, rev=%u)", s_detected->name, (unsigned)pid, (unsigned)rev);
    return s_detected;
}
