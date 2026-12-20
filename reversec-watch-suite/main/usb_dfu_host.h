#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"
#include "nordic_dfu.h"

typedef enum {
    USB_DEV_NONE = 0,
    USB_DEV_NORDIC_DFU,     /* 0x1915:0x521F or 0x520F (ready to flash) */
    USB_DEV_NRF_SNIFFER,    /* 0x1915:0x522A (Nordic nRF Sniffer for BLE) */
    USB_DEV_WHAD_BUTTERFLY, /* 0xC0FF:0xEEEE (running WHAD; press dongle reset for DFU) */
    USB_DEV_OTHER,          /* Any other USB device */
} usb_dev_kind_t;

typedef struct {
    usb_dev_kind_t kind;
    uint16_t vid;
    uint16_t pid;
} usb_dev_info_t;

/* Switch ESP32-S3 USB PHY to USB-OTG Host mode and start CDC-ACM host driver.
 * NOTE: This detaches USB Serial/JTAG until device reboots (esp_restart). */
esp_err_t usb_dfu_host_start(void);

/* Query currently attached USB device (thread-safe). */
void usb_dfu_host_get_device(usb_dev_info_t *out);

/* Open Nordic DFU CDC-ACM device (VID 0x1915, PID 0x521F/0x520F) and flash. */
dfu_status_t usb_dfu_host_flash_package(
    const char *dat_path,
    const char *bin_path,
    void (*on_progress)(void *ctx, const char *stage, int percent),
    bool (*should_cancel)(void *ctx),
    void *cb_ctx
);

/* Open attached nRF Sniffer CDC-ACM device (1 Mbps) and send REQ_SCAN_CONT. */
esp_err_t usb_dfu_host_sniffer_open(void);
int usb_dfu_host_sniffer_read(uint8_t *buf, size_t max_len, uint32_t timeout_ms);
void usb_dfu_host_sniffer_close(void);
