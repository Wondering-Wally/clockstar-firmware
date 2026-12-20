#pragma once

#include <stdbool.h>
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "rf_detectors.h"
#include "nrf_sniffer.h"
#include "pcap_buf.h"

#define WEB_PORTAL_SSID "Reversec-RF"

typedef struct {
    const char *board_name;
    const char *mode_name;
    rf_detector_state_t *rf;
    nrf_sniffer_state_t *sniffer;
    pcap_buf_t *pcap;
    SemaphoreHandle_t lock;
} web_portal_ctx_t;

esp_err_t web_portal_start(web_portal_ctx_t *ctx);
void web_portal_stop(void);
bool web_portal_is_running(void);
/* Returns the per-device WPA2 password derived from this watch's unique MAC. */
const char *web_portal_get_password(void);
