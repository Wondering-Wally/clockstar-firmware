#include "rgb_led.h"
#include "board_clockstar_v2.h"
#include "driver/gpio.h"

esp_err_t rgb_led_init(void) {
    const board_pins_t *bp = board_get_pins();
    gpio_config_t cfg = {
        .pin_bit_mask = (1ULL << bp->rgb_r) | (1ULL << bp->rgb_g) | (1ULL << bp->rgb_b),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    esp_err_t err = gpio_config(&cfg);
    if (err == ESP_OK) {
        rgb_led_set(false, false, false);
    }
    return err;
}

void rgb_led_set(bool r, bool g, bool b) {
    const board_pins_t *bp = board_get_pins();
    /* Clockstar 2.0 & Artemis RGB LEDs are active-LOW */
    gpio_set_level(bp->rgb_r, r ? 0 : 1);
    gpio_set_level(bp->rgb_g, g ? 0 : 1);
    gpio_set_level(bp->rgb_b, b ? 0 : 1);
}
