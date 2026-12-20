#include "buttons.h"
#include "board_clockstar_v2.h"

#include "driver/gpio.h"
#include "esp_timer.h"

static const int s_pins[4] = {
    CS_PIN_BTN_UP,
    CS_PIN_BTN_DOWN,
    CS_PIN_BTN_SELECT,
    CS_PIN_BTN_ALT,
};
static const button_id_t s_ids[4] = {
    BTN_UP,
    BTN_DOWN,
    BTN_SELECT,
    BTN_ALT,
};

static bool s_prev[4] = { false, false, false, false };
static int64_t s_last_ms[4] = { 0, 0, 0, 0 };

esp_err_t buttons_init(void) {
    gpio_config_t btn_cfg = {
        .pin_bit_mask = (1ULL << CS_PIN_BTN_UP) |
                        (1ULL << CS_PIN_BTN_DOWN) |
                        (1ULL << CS_PIN_BTN_SELECT) |
                        (1ULL << CS_PIN_BTN_ALT),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_ENABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    esp_err_t err = gpio_config(&btn_cfg);
    if (err != ESP_OK) return err;

    gpio_config_t vbus_cfg = {
        .pin_bit_mask = (1ULL << CS_PIN_USB_VBUS),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    return gpio_config(&vbus_cfg);
}

button_id_t buttons_poll(void) {
    int64_t now_ms = esp_timer_get_time() / 1000;
    for (int i = 0; i < 4; i++) {
        bool pressed = gpio_get_level(s_pins[i]) == 1;
        if (pressed && !s_prev[i] && (now_ms - s_last_ms[i] > 140)) {
            s_prev[i] = true;
            s_last_ms[i] = now_ms;
            return s_ids[i];
        } else if (!pressed) {
            s_prev[i] = false;
        }
    }
    return BTN_NONE;
}

bool vbus_is_present(void) {
    return gpio_get_level(CS_PIN_USB_VBUS) == 1;
}
