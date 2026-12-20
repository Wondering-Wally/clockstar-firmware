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
static pcap_buf_t *s_pcap = NULL;
static volatile uint8_t s_channel = 1;
static volatile bool s_running = false;
static TaskHandle_t s_hop_task = NULL;
static bool s_wifi_inited = false;

static void wifi_sniffer_cb(void *buf, wifi_promiscuous_pkt_type_t type) {
    if (!s_running || type != WIFI_PKT_MGMT || !buf || !s_state || !s_lock) return;
    const wifi_promiscuous_pkt_t *pkt = (const wifi_promiscuous_pkt_t *)buf;
    if (pkt->rx_ctrl.sig_len < 24) return;

    uint64_t now_us = (uint64_t)esp_timer_get_time();
    uint32_t now_sec = (uint32_t)(now_us / 1000000ULL);
    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(5)) == pdTRUE) {
        rf_detectors_on_wifi_mgmt(
            s_state,
            pkt->payload,
            pkt->rx_ctrl.sig_len,
            (int8_t)pkt->rx_ctrl.rssi,
            pkt->rx_ctrl.channel,
            now_sec
        );
        if (s_pcap) {
            /* Trim trailing 4-byte FCS if sig_len > 28 */
            uint32_t cap_len = pkt->rx_ctrl.sig_len > 4 ? (uint32_t)(pkt->rx_ctrl.sig_len - 4) : (uint32_t)pkt->rx_ctrl.sig_len;
            pcap_buf_append(s_pcap, now_us, pkt->payload, cap_len, cap_len);
        }
        xSemaphoreGive(s_lock);
    }
}

static void channel_hop_task(void *arg) {
    (void)arg;
    uint8_t ch = 1;
    while (s_running) {
        esp_wifi_set_channel(ch, WIFI_SECOND_CHAN_NONE);
        s_channel = ch;
        ch = (ch >= 13) ? 1 : (uint8_t)(ch + 1);
        vTaskDelay(pdMS_TO_TICKS(250));
    }
    s_hop_task = NULL;
    vTaskDelete(NULL);
}

esp_err_t wifi_monitor_start(rf_detector_state_t *state, SemaphoreHandle_t lock, pcap_buf_t *pcap) {
    if (s_running) return ESP_OK;
    s_state = state;
    s_lock = lock;
    s_pcap = pcap;

    if (!s_wifi_inited) {
        ESP_ERROR_CHECK(esp_netif_init());
        esp_err_t err = esp_event_loop_create_default();
        if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
            return err;
        }
        wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
        ESP_ERROR_CHECK(esp_wifi_init(&cfg));
        ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
        s_wifi_inited = true;
    }

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_NULL));
    ESP_ERROR_CHECK(esp_wifi_start());

    wifi_promiscuous_filter_t filt = {
        .filter_mask = WIFI_PROMIS_FILTER_MASK_MGMT,
    };
    ESP_ERROR_CHECK(esp_wifi_set_promiscuous_filter(&filt));
    ESP_ERROR_CHECK(esp_wifi_set_promiscuous_rx_cb(wifi_sniffer_cb));
    ESP_ERROR_CHECK(esp_wifi_set_promiscuous(true));

    s_running = true;
    xTaskCreate(channel_hop_task, "wifi_hop", 2048, NULL, 4, &s_hop_task);
    ESP_LOGI(TAG, "Passive Wi-Fi monitor started (ch 1..13, pcap=%s)", pcap ? "on" : "off");
    return ESP_OK;
}

void wifi_monitor_stop(void) {
    if (!s_running) return;
    s_running = false;
    esp_wifi_set_promiscuous(false);
    esp_wifi_set_promiscuous_rx_cb(NULL);
    for (int i = 0; i < 20 && s_hop_task != NULL; i++) {
        vTaskDelay(pdMS_TO_TICKS(30));
    }
    esp_wifi_stop();
    s_pcap = NULL;
    ESP_LOGI(TAG, "Passive Wi-Fi monitor stopped");
}

uint8_t wifi_monitor_current_channel(void) {
    return s_channel;
}
