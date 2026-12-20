#pragma once

#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "rf_detectors.h"

esp_err_t ble_monitor_start(rf_detector_state_t *state, SemaphoreHandle_t lock);
void ble_monitor_stop(void);
