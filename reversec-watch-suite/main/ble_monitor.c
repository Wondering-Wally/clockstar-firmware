#include "ble_monitor.h"

#include "esp_log.h"
#include "esp_timer.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "host/ble_hs.h"
#include "host/util/util.h"

static const char *TAG = "ble_mon";
static rf_detector_state_t *s_state = NULL;
static SemaphoreHandle_t s_lock = NULL;
static uint8_t s_own_addr_type = BLE_OWN_ADDR_PUBLIC;

static void start_passive_scan(void);

static int gap_event_cb(struct ble_gap_event *event, void *arg) {
    (void)arg;
    if (!s_state || !s_lock) return 0;

    if (event->type == BLE_GAP_EVENT_DISC) {
        uint32_t now_sec = (uint32_t)(esp_timer_get_time() / 1000000ULL);
        if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(5)) == pdTRUE) {
            rf_detectors_on_ble_adv_ex(
                s_state,
                event->disc.addr.val,
                event->disc.addr.type,
                event->disc.event_type,
                event->disc.rssi,
                event->disc.data,
                event->disc.length_data,
                now_sec
            );
            xSemaphoreGive(s_lock);
        }
    } else if (event->type == BLE_GAP_EVENT_DISC_COMPLETE) {
        start_passive_scan();
    }
    return 0;
}

static void start_passive_scan(void) {
    struct ble_gap_disc_params params = {0};
    params.passive = 1;           /* Strictly passive: zero scan requests transmitted */
    params.filter_duplicates = 0; /* Keep raw rate for BLE spam flood detection */
    params.itvl = 0x0050;         /* 50 ms interval */
    params.window = 0x0030;       /* 30 ms window (friendly to Wi-Fi coex) */

    int rc = ble_gap_disc(s_own_addr_type, BLE_HS_FOREVER, &params, gap_event_cb, NULL);
    if (rc != 0 && rc != BLE_HS_EALREADY) {
        ESP_LOGW(TAG, "ble_gap_disc rc=%d", rc);
    }
}

static void on_sync(void) {
    int rc = ble_hs_id_infer_auto(0, &s_own_addr_type);
    if (rc != 0) {
        s_own_addr_type = BLE_OWN_ADDR_PUBLIC;
    }
    start_passive_scan();
    ESP_LOGI(TAG, "Passive BLE observer started");
}

static void nimble_host_task(void *param) {
    (void)param;
    nimble_port_run();
    nimble_port_freertos_deinit();
}

esp_err_t ble_monitor_start(rf_detector_state_t *state, SemaphoreHandle_t lock) {
    s_state = state;
    s_lock = lock;

    esp_err_t err = nimble_port_init();
    if (err != ESP_OK) return err;

    ble_hs_cfg.sync_cb = on_sync;
    nimble_port_freertos_init(nimble_host_task);
    return ESP_OK;
}

void ble_monitor_stop(void) {
    ble_gap_disc_cancel();
    if (nimble_port_stop() == 0) {
        nimble_port_deinit();
    }
}
