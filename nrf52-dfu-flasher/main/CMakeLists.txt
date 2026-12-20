idf_component_register(
    SRCS
        "main.c"
        "tft_st7735.c"
        "buttons.c"
        "rgb_led.c"
        "fw_library.c"
        "slip.c"
        "nordic_dfu.c"
        "usb_dfu_host.c"
    INCLUDE_DIRS "."
    REQUIRES
        driver
        spiffs
        usb
        esp_timer
        nvs_flash
)
