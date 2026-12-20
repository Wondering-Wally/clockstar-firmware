#pragma once

#include <stdint.h>
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "rf_detectors.h"
#include "pcap_buf.h"

esp_err_t wifi_monitor_start(rf_detector_state_t *state, SemaphoreHandle_t lock, pcap_buf_t *pcap);
void wifi_monitor_stop(void);
uint8_t wifi_monitor_current_channel(void);
