#include "wifi_monitor.h"

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/task.h"

static const char *TAG = "wifi_mon";
static rf_detector_state_t *s_state = NULL;
static SemaphoreHandle_t s_lock = NULL;
static volatile uint8_t s_channel = 1;

static void wifi_sniffer_cb(void *buf, wifi_promiscuous_pkt_type_t type) {
    if (type != WIFI_PKT_MGMT || !buf || !s_state || !s_lock) return;
    const wifi_promiscuous_pkt_t *pkt = (const wifi_promiscuous_pkt_t *)buf;
    if (pkt->rx_ctrl.sig_len < 24) return;

    uint32_t now_sec = (uint32_t)(esp_timer_get_time() / 1000000ULL);
    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(5)) == pdTRUE) {
        rf_detectors_on_wifi_mgmt(
            s_state,
            pkt->payload,
            pkt->rx_ctrl.sig_len,
            (int8_t)pkt->rx_ctrl.rssi,
            pkt->rx_ctrl.channel,
            now_sec
        );
        xSemaphoreGive(s_lock);
    }
}

static void channel_hop_task(void *arg) {
    (void)arg;
    uint8_t ch = 1;
    while (1) {
        esp_wifi_set_channel(ch, WIFI_SECOND_CHAN_NONE);
        s_channel = ch;
        ch = (ch >= 13) ? 1 : (uint8_t)(ch + 1);
        vTaskDelay(pdMS_TO_TICKS(250));
    }
}

esp_err_t wifi_monitor_start(rf_detector_state_t *state, SemaphoreHandle_t lock) {
    s_state = state;
    s_lock = lock;

    ESP_ERROR_CHECK(esp_netif_init());
    esp_err_t err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return err;
    }

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_NULL));
    ESP_ERROR_CHECK(esp_wifi_start());

    wifi_promiscuous_filter_t filt = {
        .filter_mask = WIFI_PROMIS_FILTER_MASK_MGMT,
    };
    ESP_ERROR_CHECK(esp_wifi_set_promiscuous_filter(&filt));
    ESP_ERROR_CHECK(esp_wifi_set_promiscuous_rx_cb(wifi_sniffer_cb));
    ESP_ERROR_CHECK(esp_wifi_set_promiscuous(true));

    xTaskCreate(channel_hop_task, "wifi_hop", 2048, NULL, 4, NULL);
    ESP_LOGI(TAG, "Passive Wi-Fi monitor started (ch 1..13)");
    return ESP_OK;
}

uint8_t wifi_monitor_current_channel(void) {
    return s_channel;
}
