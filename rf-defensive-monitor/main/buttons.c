#include "buttons.h"
#include "board_clockstar_v2.h"

#include "driver/gpio.h"
#include "driver/rtc_io.h"
#include "esp_timer.h"

static int s_pins[4];
static const button_id_t s_ids[4] = {
    BTN_UP,
    BTN_DOWN,
    BTN_SELECT,
    BTN_ALT,
};

static bool s_prev[4] = { false, false, false, false };
static int64_t s_last_ms[4] = { 0, 0, 0, 0 };

esp_err_t buttons_init(void) {
    const board_pins_t *bp = board_get_pins();
    s_pins[0] = bp->btn_up;
    s_pins[1] = bp->btn_down;
    s_pins[2] = bp->btn_select;
    s_pins[3] = bp->btn_alt;

    if (rtc_gpio_is_valid_gpio(bp->btn_alt)) {
        rtc_gpio_deinit(bp->btn_alt);
    }

    gpio_config_t btn_cfg = {
        .pin_bit_mask = (1ULL << bp->btn_up) |
                        (1ULL << bp->btn_down) |
                        (1ULL << bp->btn_select) |
                        (1ULL << bp->btn_alt),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_ENABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    esp_err_t err = gpio_config(&btn_cfg);
    if (err != ESP_OK) return err;

    gpio_config_t vbus_cfg = {
        .pin_bit_mask = (1ULL << bp->usb_vbus),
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

bool buttons_is_held(button_id_t btn) {
    for (int i = 0; i < 4; i++) {
        if (s_ids[i] == btn) {
            return gpio_get_level(s_pins[i]) == 1;
        }
    }
    return false;
}

bool vbus_is_present(void) {
    return gpio_get_level(board_get_pins()->usb_vbus) == 1;
}
