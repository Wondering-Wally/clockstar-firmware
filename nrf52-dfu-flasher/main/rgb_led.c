#include "rgb_led.h"
#include "board_clockstar_v2.h"
#include "driver/gpio.h"

esp_err_t rgb_led_init(void) {
    gpio_config_t cfg = {
        .pin_bit_mask = (1ULL << CS_PIN_RGB_R) | (1ULL << CS_PIN_RGB_G) | (1ULL << CS_PIN_RGB_B),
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
    /* Clockstar 2.0 RGB LEDs are active-LOW */
    gpio_set_level(CS_PIN_RGB_R, r ? 0 : 1);
    gpio_set_level(CS_PIN_RGB_G, g ? 0 : 1);
    gpio_set_level(CS_PIN_RGB_B, b ? 0 : 1);
}
