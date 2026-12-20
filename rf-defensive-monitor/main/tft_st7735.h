#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"

/* Reversec brand palette (https://reversec.com) in RGB565 */
#define RV_BG_BLACK    0x1825 /* #1C0728 */
#define RV_SURFACE     0x28A6 /* #2A1635 */
#define RV_SURFACE_HI  0x3948 /* #3B2845 */
#define RV_PURPLE      0x90FE /* #911EF0 */
#define RV_PURPLE_LT   0xA29F /* #A653FF */
#define RV_LILAC       0xE69F /* #E6D2FF */
#define RV_LIME        0xB7A5 /* #B6F528 */
#define RV_MUTED       0x8C12 /* #8E8394 */
#define RV_WHITE       0xFFFF /* #FFFFFF */
#define RV_RED         0xF9CB /* #FF3B5C */

#define TFT_BLACK      RV_BG_BLACK
#define TFT_WHITE      RV_WHITE

esp_err_t tft_init(void);
void tft_set_backlight(bool on);
void tft_sleep(void);
void tft_fill(uint16_t color);
void tft_fill_rect(int x, int y, int w, int h, uint16_t color);
void tft_draw_rect(int x, int y, int w, int h, uint16_t color);
void tft_draw_char(int x, int y, char c, uint16_t fg, uint16_t bg);
void tft_draw_text(int x, int y, const char *str, uint16_t fg, uint16_t bg);
void tft_flush(void);
