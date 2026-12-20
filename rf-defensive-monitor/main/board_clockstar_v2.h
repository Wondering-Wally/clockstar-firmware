#pragma once

#include <stdint.h>

#define CS_TFT_WIDTH        128
#define CS_TFT_HEIGHT       128

/* Known CircuitMess ESP32-S3 watch product IDs (eFuse BLK3 bytes [2..3]) */
#define CM_PID_ARTEMIS      0x0003
#define CM_PID_CLOCKSTAR_V2 0x0008

typedef struct {
    const char *name;
    int btn_up;
    int btn_down;
    int btn_select;
    int btn_alt;
    int rgb_r;
    int rgb_g;
    int rgb_b;
    int tft_sck;
    int tft_mosi;
    int tft_dc;
    int tft_rst;
    int tft_bl;
    int buzz;
    int usb_vbus;
    int pwdn;          /* Active-LOW power-off pin (-1 if not present) */
    uint8_t tft_madctl;
    uint8_t tft_x_off;
    uint8_t tft_y_off;
} board_pins_t;

/* Auto-detect Clockstar 2.0 (PID 0x0008) vs Artemis Watch (PID 0x0003) from eFuse BLK3 */
const board_pins_t *board_get_pins(void);
