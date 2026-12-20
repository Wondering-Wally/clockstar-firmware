#pragma once

#include <stdbool.h>
#include "esp_err.h"

esp_err_t rgb_led_init(void);
void rgb_led_set(bool r, bool g, bool b);
