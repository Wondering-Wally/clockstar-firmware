#include "esp_attr.h"
#include "hal/gpio_hal.h"

void bootloader_hooks_include(void) {}

void IRAM_ATTR bootloader_before_init(void) {
    /* Clockstar 2.0 Rev2: keep backlight (GPIO 9, active-LOW) OFF during boot
     * to avoid white flash before ST7735S init completes. */
    gpio_ll_pullup_en(&GPIO, GPIO_NUM_9);
    gpio_ll_pulldown_dis(&GPIO, GPIO_NUM_9);
    gpio_ll_input_disable(&GPIO, GPIO_NUM_9);
    gpio_ll_output_enable(&GPIO, GPIO_NUM_9);
    gpio_ll_set_level(&GPIO, GPIO_NUM_9, 1);
}

void bootloader_after_init(void) {}
