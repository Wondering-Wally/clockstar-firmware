#pragma once

#include <stdbool.h>
#include "esp_err.h"

typedef enum {
    BTN_NONE = 0,
    BTN_UP,
    BTN_DOWN,
    BTN_SELECT,
    BTN_ALT,
} button_id_t;

esp_err_t buttons_init(void);
/* Non-blocking poll; returns rising-edge debounced button press or BTN_NONE */
button_id_t buttons_poll(void);
/* Check if VBUS 5V sense pin (GPIO 36) is HIGH */
bool vbus_is_present(void);
