#pragma once

/* Verified Clockstar 2.0 (ESP32-S3, Rev 2) pinout from CircuitMess/Clockstar-v2-Firmware */

/* Buttons: active-HIGH with internal pulldown */
#define CS_PIN_BTN_UP       40
#define CS_PIN_BTN_DOWN     38
#define CS_PIN_BTN_SELECT   39
#define CS_PIN_BTN_ALT      37

/* RGB LED: active-LOW (0 = ON, 1 = OFF) */
#define CS_PIN_RGB_R        8
#define CS_PIN_RGB_G        7
#define CS_PIN_RGB_B        6

/* ST7735S 128x128 TFT (SPI2_HOST, no CS, no MISO) */
#define CS_PIN_TFT_SCK      48
#define CS_PIN_TFT_MOSI     34
#define CS_PIN_TFT_DC       33
#define CS_PIN_TFT_RST      47
#define CS_PIN_TFT_BL       9   /* active-LOW: 0 = ON, 1 = OFF */

#define CS_TFT_WIDTH        128
#define CS_TFT_HEIGHT       128

/* VBUS presence sense (HIGH when 5V present on USB-C VBUS) */
#define CS_PIN_USB_VBUS     36

/* Piezo buzzer (Clockstar 2.0 Rev2 Pin::Buzz) */
#define CS_PIN_BUZZ         11

/* Known USB VID/PID pairs for nRF52840 / WHAD dongles */
#define USB_VID_WHAD        0xC0FF
#define USB_PID_BUTTERFLY   0xEEEE

#define USB_VID_NORDIC      0x1915
#define USB_PID_NRF52_DFU   0x521F  /* Nordic Open USB Bootloader (PCA10059) */
#define USB_PID_NRF52_DFU2  0x520F  /* Nordic legacy serial DFU */

#define USB_VID_ADAFRUIT    0x239A  /* Adafruit / UF2 nRF52840 boards */
