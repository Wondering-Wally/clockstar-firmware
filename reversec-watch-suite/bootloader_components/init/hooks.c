#include "esp_attr.h"
#include "hal/gpio_hal.h"
#include "hal/efuse_ll.h"
#include "soc/efuse_reg.h"

void bootloader_hooks_include(void) {}

static void IRAM_ATTR read_efuse_pid_rev(uint16_t *pid, uint8_t *rev) {
    uint32_t w0 = REG_READ(EFUSE_RD_USR_DATA0_REG);
    uint32_t w1 = REG_READ(EFUSE_RD_USR_DATA1_REG);
    /* BLK3 layout: bytes [2..3] = PID (little-endian), byte [4] = Revision */
    *pid = (uint16_t)((w0 >> 16) & 0xFFFFU);
    *rev = (uint8_t)(w1 & 0xFFU);
}

void IRAM_ATTR bootloader_before_init(void) {
    uint16_t pid = 0;
    uint8_t rev = 0;
    read_efuse_pid_rev(&pid, &rev);

    gpio_num_t bl_pin = GPIO_NUM_9; /* Clockstar 2.0 Rev2 default */
    if (pid == 0x0003) {
        /* CircuitMess Artemis Watch (PID 0x0003): keep PWDN floating (never LOW!) */
        gpio_num_t pwdn = (rev >= 2) ? GPIO_NUM_37 : GPIO_NUM_42;
        gpio_ll_input_enable(&GPIO, pwdn);
        gpio_ll_pulldown_dis(&GPIO, pwdn);
        gpio_ll_pullup_dis(&GPIO, pwdn);
        bl_pin = (rev >= 2) ? GPIO_NUM_33 : GPIO_NUM_37;
    }

    /* Keep active-LOW TFT backlight OFF during boot to avoid white flash */
    gpio_ll_pullup_en(&GPIO, bl_pin);
    gpio_ll_pulldown_dis(&GPIO, bl_pin);
    gpio_ll_input_disable(&GPIO, bl_pin);
    gpio_ll_output_enable(&GPIO, bl_pin);
    gpio_ll_set_level(&GPIO, bl_pin, 1);
}

void bootloader_after_init(void) {}
