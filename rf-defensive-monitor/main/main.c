#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "driver/gpio.h"
#include "driver/rtc_io.h"
#include "esp_log.h"
#include "esp_sleep.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "nvs_flash.h"

#include "board_clockstar_v2.h"
#include "tft_st7735.h"
#include "buttons.h"
#include "rgb_led.h"
#include "buzzer.h"
#include "rf_detectors.h"
#include "wifi_monitor.h"
#include "ble_monitor.h"

static const char *TAG = "rf_watch";

typedef enum {
    VIEW_DASHBOARD = 0,
    VIEW_WIFI,
    VIEW_BLE,
    VIEW_ALERTS,
    VIEW_COUNT
} ui_view_t;

static rf_detector_state_t s_rf;
static SemaphoreHandle_t s_rf_lock = NULL;
static ui_view_t s_view = VIEW_DASHBOARD;
static uint32_t s_last_chirped_seq = 0;

static void draw_header(const char *subtitle) {
    tft_fill(RV_BG_BLACK);
    tft_fill_rect(0, 0, CS_TFT_WIDTH, 20, RV_SURFACE);
    tft_fill_rect(0, 20, CS_TFT_WIDTH, 2, RV_PURPLE);
    tft_draw_text(4, 6, "REVERSEC", RV_LIME, RV_SURFACE);
    tft_draw_text(58, 6, subtitle, RV_LILAC, RV_SURFACE);
}

static void draw_footer(void) {
    tft_fill_rect(0, 113, CS_TFT_WIDTH, 15, RV_SURFACE);
    tft_fill_rect(0, 112, CS_TFT_WIDTH, 1, RV_SURFACE_HI);
    const char *snd = buzzer_is_muted() ? "MUTE" : "BEEP";
    char line[24];
    snprintf(line, sizeof(line), "S:%s A:Clr/Off", snd);
    tft_draw_text(3, 117, line, RV_MUTED, RV_SURFACE);
}

static void power_off_watch(void) {
    const board_pins_t *bp = board_get_pins();
    ESP_LOGI(TAG, "Powering off %s (pwdn=%d)", bp->name, bp->pwdn);
    buzzer_set_muted(true);
    rgb_led_set(false, false, false);
    draw_header("// OFF");
    tft_draw_text(14, 56, "Powering off...", RV_LILAC, RV_BG_BLACK);
    tft_flush();
    vTaskDelay(pdMS_TO_TICKS(350));
    tft_sleep();

    /* Wait for ALT release so high-level wakeup doesn't immediately re-wake */
    while (buttons_is_held(BTN_ALT)) {
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    vTaskDelay(pdMS_TO_TICKS(150));

    /* Keep active-LOW backlight OFF across sleep (prevents white screen) */
    gpio_set_level(bp->tft_bl, 1);
    gpio_hold_en(bp->tft_bl);
    gpio_deep_sleep_hold_en();

    if (bp->pwdn >= 0) {
        /* Artemis hardware power latch: drive PWDN LOW as output (cuts battery power) */
        gpio_set_level(bp->pwdn, 0);
        gpio_config_t pwdn_cfg = {
            .pin_bit_mask = (1ULL << bp->pwdn),
            .mode = GPIO_MODE_OUTPUT,
            .pull_up_en = GPIO_PULLUP_DISABLE,
            .pull_down_en = GPIO_PULLDOWN_DISABLE,
            .intr_type = GPIO_INTR_DISABLE,
        };
        gpio_config(&pwdn_cfg);
        vTaskDelay(pdMS_TO_TICKS(200));
    }

    ble_monitor_stop();
    esp_wifi_stop();
    esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);
    if (rtc_gpio_is_valid_gpio(bp->btn_alt)) {
        /* Artemis (GPIO 21 is RTC GPIO): deep sleep with ALT press to wake while on USB */
        rtc_gpio_pullup_dis(bp->btn_alt);
        rtc_gpio_pulldown_en(bp->btn_alt);
        esp_sleep_enable_ext0_wakeup(bp->btn_alt, 1);
        esp_deep_sleep_start();
    } else {
        /* Clockstar 2.0 (GPIO 37 is non-RTC): light sleep with ALT press to wake */
        gpio_wakeup_enable(bp->btn_alt, GPIO_INTR_HIGH_LEVEL);
        esp_sleep_enable_gpio_wakeup();
        esp_light_sleep_start();
        esp_restart();
    }
}

static void render_ui(const rf_detector_state_t *snap, uint8_t ch) {
    char line[32];
    bool active_alert = snap->deauth_alert_active || snap->ble_spam_active || (snap->rogue_ap_count > 0);

    if (s_view == VIEW_DASHBOARD) {
        draw_header("// RF");
        uint16_t badge_bg = active_alert ? RV_RED : RV_SURFACE;
        uint16_t badge_fg = active_alert ? RV_WHITE : RV_LIME;
        tft_fill_rect(4, 26, 120, 16, badge_bg);
        if (snap->deauth_alert_active) {
            tft_draw_text(8, 30, "! DEAUTH FLOOD !", badge_fg, badge_bg);
        } else if (snap->ble_spam_active) {
            tft_draw_text(8, 30, "! BLE SPAM FLOOD !", badge_fg, badge_bg);
        } else if (snap->rogue_ap_count > 0) {
            tft_draw_text(8, 30, "! ROGUE AP SEEN !", badge_fg, badge_bg);
        } else {
            tft_draw_text(8, 30, "RF STATUS: CLEAN", badge_fg, badge_bg);
        }

        snprintf(line, sizeof(line), "WiFi Ch:%02u APs:%2d", (unsigned)ch, snap->ap_count);
        tft_draw_text(4, 48, line, RV_WHITE, RV_BG_BLACK);

        snprintf(line, sizeof(line), "Deauth :%2u/s (%u)",
                 (unsigned)snap->last_deauth_rate, (unsigned)snap->total_deauths);
        tft_draw_text(4, 60, line, snap->deauth_alert_active ? RV_RED : RV_LILAC, RV_BG_BLACK);

        snprintf(line, sizeof(line), "BLE Adv:%2u/s", (unsigned)snap->last_ble_rate);
        tft_draw_text(4, 74, line, snap->ble_spam_active ? RV_RED : RV_LILAC, RV_BG_BLACK);

        snprintf(line, sizeof(line), "Trackers:%2d Rogue:%u",
                 snap->tracker_count, (unsigned)snap->rogue_ap_count);
        tft_draw_text(4, 86, line, (snap->tracker_count > 0 || snap->rogue_ap_count > 0) ? RV_LIME : RV_MUTED, RV_BG_BLACK);

        if (snap->alert_count > 0) {
            tft_draw_text(4, 100, snap->alerts[0].summary, RV_PURPLE_LT, RV_BG_BLACK);
        } else {
            tft_draw_text(4, 100, "No alerts logged", RV_MUTED, RV_BG_BLACK);
        }
    } else if (s_view == VIEW_WIFI) {
        draw_header("// WIFI");
        snprintf(line, sizeof(line), "Ch:%02u  APs:%d", (unsigned)ch, snap->ap_count);
        tft_draw_text(4, 26, line, RV_LIME, RV_BG_BLACK);
        /* Show up to 5 APs: flagged rogue APs first, then most recently seen */
        int order[RF_MAX_APS];
        int n = snap->ap_count;
        for (int i = 0; i < n; i++) order[i] = i;
        for (int i = 0; i < n && i < 5; i++) {
            int best = i;
            for (int j = i + 1; j < n; j++) {
                const rf_ap_entry_t *a = &snap->aps[order[j]];
                const rf_ap_entry_t *b = &snap->aps[order[best]];
                if ((a->flagged_rogue && !b->flagged_rogue) ||
                    (a->flagged_rogue == b->flagged_rogue && a->last_seen_sec > b->last_seen_sec)) {
                    best = j;
                }
            }
            int tmp = order[i];
            order[i] = order[best];
            order[best] = tmp;
        }
        int shown = (n < 5) ? n : 5;
        for (int i = 0; i < shown; i++) {
            const rf_ap_entry_t *ap = &snap->aps[order[i]];
            const char *name = ap->ssid[0] ? ap->ssid : "<hidden>";
            snprintf(line, sizeof(line), "%c%-11.11s %3d",
                     ap->flagged_rogue ? '!' : (ap->is_open ? 'O' : 'P'),
                     name, (int)ap->rssi);
            tft_draw_text(4, 40 + i * 14, line,
                          ap->flagged_rogue ? RV_RED : RV_LILAC, RV_BG_BLACK);
        }
        if (shown == 0) {
            tft_draw_text(4, 52, "Scanning 2.4GHz...", RV_MUTED, RV_BG_BLACK);
        }
    } else if (s_view == VIEW_BLE) {
        draw_header("// BLE");
        snprintf(line, sizeof(line), "Rate:%u/s Tot:%u",
                 (unsigned)snap->last_ble_rate, (unsigned)(snap->total_ble_adv % 100000U));
        tft_draw_text(4, 26, line, RV_LIME, RV_BG_BLACK);
        /* Show up to 5 most recently seen BLE trackers */
        int order[RF_MAX_TRACKERS];
        int n = snap->tracker_count;
        for (int i = 0; i < n; i++) order[i] = i;
        for (int i = 0; i < n && i < 5; i++) {
            int best = i;
            for (int j = i + 1; j < n; j++) {
                if (snap->trackers[order[j]].last_seen_sec > snap->trackers[order[best]].last_seen_sec) {
                    best = j;
                }
            }
            int tmp = order[i];
            order[i] = order[best];
            order[best] = tmp;
        }
        int shown = (n < 5) ? n : 5;
        for (int i = 0; i < shown; i++) {
            const rf_tracker_entry_t *t = &snap->trackers[order[i]];
            snprintf(line, sizeof(line), "%-8.8s %02X:%02X %3d",
                     rf_tracker_kind_name(t->kind), t->addr[4], t->addr[5], (int)t->rssi);
            tft_draw_text(4, 40 + i * 14, line, RV_LILAC, RV_BG_BLACK);
        }
        if (shown == 0) {
            tft_draw_text(4, 52, "No BLE trackers", RV_MUTED, RV_BG_BLACK);
            tft_draw_text(4, 64, "(AirTag/Tile/Tag)", RV_MUTED, RV_BG_BLACK);
        }
    } else {
        draw_header("// LOG");
        int shown = (snap->alert_count < 6) ? snap->alert_count : 6;
        for (int i = 0; i < shown; i++) {
            tft_draw_text(4, 26 + i * 14, snap->alerts[i].summary,
                          (i == 0) ? RV_LIME : RV_LILAC, RV_BG_BLACK);
        }
        if (shown == 0) {
            tft_draw_text(4, 52, "Alert log empty", RV_MUTED, RV_BG_BLACK);
        }
    }

    draw_footer();
    tft_flush();
}

void app_main(void) {
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ESP_ERROR_CHECK(nvs_flash_init());
    }

    rgb_led_init();
    buttons_init();
    buzzer_init();
    ESP_ERROR_CHECK(tft_init());

    s_rf_lock = xSemaphoreCreateMutex();
    rf_detectors_init(&s_rf);

    draw_header("// RF");
    tft_draw_text(6, 48, "Starting passive", RV_WHITE, RV_BG_BLACK);
    tft_draw_text(6, 60, "Wi-Fi + BLE watch", RV_LIME, RV_BG_BLACK);
    tft_flush();

    ESP_ERROR_CHECK(wifi_monitor_start(&s_rf, s_rf_lock));
    ESP_ERROR_CHECK(ble_monitor_start(&s_rf, s_rf_lock));
    rgb_led_set(false, false, true);

    ESP_LOGI(TAG, "Reversec RF Defensive Monitor running");

    uint32_t last_tick_sec = 0;
    uint32_t last_draw_ms = 0;
    uint32_t alt_hold_start_ms = 0;
    /* Require ALT release after wake so a held wake press doesn't clear or re-power-off */
    bool alt_armed = !buttons_is_held(BTN_ALT);

    while (1) {
        uint64_t now_us = (uint64_t)esp_timer_get_time();
        uint32_t now_sec = (uint32_t)(now_us / 1000000ULL);
        uint32_t now_ms = (uint32_t)(now_us / 1000ULL);

        bool alt_held = buttons_is_held(BTN_ALT);
        if (!alt_armed) {
            if (!alt_held) {
                alt_armed = true;
            }
            alt_hold_start_ms = 0;
        } else if (alt_held) {
            if (alt_hold_start_ms == 0) {
                alt_hold_start_ms = now_ms;
            } else if (now_ms - alt_hold_start_ms >= 1800) {
                power_off_watch();
            }
        } else {
            alt_hold_start_ms = 0;
        }

        button_id_t btn = buttons_poll();
        if (btn == BTN_ALT && !alt_armed) {
            btn = BTN_NONE;
        }
        if (btn == BTN_DOWN) {
            ESP_LOGI(TAG, "Button DOWN");
            s_view = (ui_view_t)((s_view + 1) % VIEW_COUNT);
            last_draw_ms = 0;
        } else if (btn == BTN_UP) {
            ESP_LOGI(TAG, "Button UP");
            s_view = (ui_view_t)((s_view + VIEW_COUNT - 1) % VIEW_COUNT);
            last_draw_ms = 0;
        } else if (btn == BTN_SELECT) {
            bool next_muted = !buzzer_is_muted();
            buzzer_set_muted(next_muted);
            ESP_LOGI(TAG, "Button SELECT -> %s", next_muted ? "MUTE" : "BEEP");
            if (!next_muted) {
                buzzer_beep(2400, 35);
            }
            last_draw_ms = 0;
        } else if (btn == BTN_ALT) {
            ESP_LOGI(TAG, "Button ALT -> clear counters (hold 2s to power off)");
            xSemaphoreTake(s_rf_lock, portMAX_DELAY);
            rf_detectors_reset(&s_rf);
            s_last_chirped_seq = 0;
            xSemaphoreGive(s_rf_lock);
            rgb_led_set(false, false, true);
            last_draw_ms = 0;
        }

        if (now_sec != last_tick_sec) {
            last_tick_sec = now_sec;
            xSemaphoreTake(s_rf_lock, portMAX_DELAY);
            rf_detectors_tick_1s(&s_rf, now_sec);
            xSemaphoreGive(s_rf_lock);
        }

        if (now_ms - last_draw_ms >= 350 || last_draw_ms == 0) {
            last_draw_ms = now_ms;
            rf_detector_state_t snap;
            xSemaphoreTake(s_rf_lock, portMAX_DELAY);
            snap = s_rf;
            xSemaphoreGive(s_rf_lock);

            bool alert_now = snap.deauth_alert_active || snap.ble_spam_active;
            if (alert_now) {
                rgb_led_set(true, false, false);
            } else if (snap.rogue_ap_count > 0 || snap.tracker_count > 0) {
                rgb_led_set(true, false, true);
            } else {
                rgb_led_set(false, true, false);
            }

            if (snap.new_alert_seq != s_last_chirped_seq) {
                s_last_chirped_seq = snap.new_alert_seq;
                buzzer_alert_chirp();
            }

            render_ui(&snap, wifi_monitor_current_channel());
        }

        vTaskDelay(pdMS_TO_TICKS(30));
    }
}
