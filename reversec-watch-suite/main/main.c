#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "driver/rtc_io.h"
#include "esp_heap_caps.h"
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
#include "pcap_buf.h"
#include "nrf_sniffer.h"
#include "fw_library.h"
#include "usb_dfu_host.h"
#include "web_portal.h"

static const char *TAG = "reversec_suite";

/* Reversec brand palette (RGB565) */
#define COL_BG         RV_BG_BLACK
#define COL_PANEL      RV_SURFACE
#define COL_HEADER     RV_PURPLE
#define COL_ACCENT     RV_PURPLE_LT
#define COL_LIME       RV_LIME
#define COL_WHITE      RV_WHITE
#define COL_TEXT       RV_LILAC
#define COL_DIM        RV_MUTED
#define COL_RED        RV_RED
#define COL_AMBER      0xFD84 /* #FFB020 */

#define tft_draw_string tft_draw_text

#define PCAP_PSRAM_BYTES (512 * 1024)

typedef enum {
    SUITE_LAUNCHER = 0,
    SUITE_RF_MONITOR,
    SUITE_NRF_SNIFFER,
    SUITE_IPHONE_PORTAL,
    SUITE_DFU_FLASHER,
} suite_mode_t;

typedef enum {
    RF_VIEW_DASH = 0,
    RF_VIEW_MED_BLE,
    RF_VIEW_WIFI,
    RF_VIEW_BLE,
    RF_VIEW_ALERTS,
    RF_VIEW_COUNT
} rf_view_t;

static rf_detector_state_t s_rf;
static nrf_sniffer_state_t s_sniffer;
static pcap_buf_t s_pcap;
static fw_library_t s_fwlib;
static SemaphoreHandle_t s_lock = NULL;
static web_portal_ctx_t s_portal_ctx;
static suite_mode_t s_mode = SUITE_LAUNCHER;
static bool s_ble_running = false;
static bool s_usb_host_active = false;
static volatile bool s_sniffer_task_run = false;

static void draw_header(const char *title, const char *right_tag) {
    tft_fill_rect(0, 0, CS_TFT_WIDTH, 16, COL_HEADER);
    tft_draw_string(4, 4, title, COL_WHITE, COL_HEADER);
    if (right_tag && right_tag[0]) {
        int len = (int)strlen(right_tag);
        int rx = CS_TFT_WIDTH - len * 6 - 3;
        if (rx < 60) rx = 60;
        tft_draw_string(rx, 4, right_tag, COL_LIME, COL_HEADER);
    }
}

static void power_off_watch(void) {
    const board_pins_t *bp = board_get_pins();
    buzzer_set_muted(true);
    rgb_led_set(0, 0, 0);

    tft_fill(COL_BG);
    draw_header("REVERSEC // OFF", "");
    tft_draw_string(14, 52, "Powering off...", COL_TEXT, COL_BG);
    tft_draw_string(10, 72, "ALT to wake", COL_DIM, COL_BG);
    tft_flush();
    vTaskDelay(pdMS_TO_TICKS(500));

    tft_sleep();
    while (buttons_is_held(BTN_ALT)) {
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    vTaskDelay(pdMS_TO_TICKS(150));

    gpio_set_level(bp->tft_bl, 1);
    gpio_hold_en(bp->tft_bl);
    gpio_deep_sleep_hold_en();

    if (bp->pwdn >= 0) {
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

    s_sniffer_task_run = false;
    if (s_ble_running) {
        ble_monitor_stop();
        s_ble_running = false;
    }
    wifi_monitor_stop();
    web_portal_stop();

    esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);
    if (rtc_gpio_is_valid_gpio(bp->btn_alt)) {
        rtc_gpio_pullup_dis(bp->btn_alt);
        rtc_gpio_pulldown_en(bp->btn_alt);
        esp_sleep_enable_ext0_wakeup(bp->btn_alt, 1);
        esp_deep_sleep_start();
    } else {
        gpio_wakeup_enable(bp->btn_alt, GPIO_INTR_HIGH_LEVEL);
        esp_sleep_enable_gpio_wakeup();
        esp_light_sleep_start();
        esp_restart();
    }
}

/* ---- Launcher ---- */
static const char *LAUNCHER_ITEMS[] = {
    "RF + Med BLE",
    "nRF Sniffer",
    "iPhone Portal",
    "nRF DFU Flash",
    "Power Off",
};
#define LAUNCHER_COUNT 5

static void render_launcher(int sel) {
    const board_pins_t *bp = board_get_pins();
    tft_fill(COL_BG);
    draw_header("REVERSEC // SUITE", "");

    for (int i = 0; i < LAUNCHER_COUNT; i++) {
        int y = 22 + i * 17;
        bool active = (i == sel);
        uint16_t bg = active ? COL_ACCENT : COL_PANEL;
        uint16_t fg = active ? COL_WHITE : COL_TEXT;
        tft_fill_rect(4, y, CS_TFT_WIDTH - 8, 15, bg);
        char line[24];
        snprintf(line, sizeof(line), "%c %s", active ? '>' : ' ', LAUNCHER_ITEMS[i]);
        tft_draw_string(7, y + 4, line, fg, bg);
    }

    char foot[24];
    snprintf(foot, sizeof(foot), "%.14s FW:%d", bp->name, s_fwlib.count);
    tft_draw_string(4, 114, foot, COL_DIM, COL_BG);
    tft_flush();
}

/* ---- RF + Med BLE Monitor ---- */
static void render_rf_monitor(rf_view_t view, const rf_detector_state_t *snap, uint8_t ch, uint32_t pcap_pkts) {
    char buf[32];
    tft_fill(COL_BG);
    draw_header("REVERSEC // RF", buzzer_is_muted() ? "MUTE" : "BEEP");

    if (view == RF_VIEW_DASH) {
        bool alert = snap->deauth_alert_active || snap->ble_spam_active || snap->rogue_ap_count > 0;
        tft_fill_rect(4, 20, CS_TFT_WIDTH - 8, 18, alert ? COL_RED : COL_PANEL);
        tft_draw_string(8, 25, alert ? "ALERT ACTIVE" : "PASSIVE AUDIT", alert ? COL_WHITE : COL_LIME, alert ? COL_RED : COL_PANEL);

        snprintf(buf, sizeof(buf), "WiFi ch%-2u APs:%-2d", (unsigned)ch, snap->ap_count);
        tft_draw_string(6, 44, buf, COL_TEXT, COL_BG);
        snprintf(buf, sizeof(buf), "Med-BLE:%-2d Trk:%-2d", snap->health_dev_count, snap->tracker_count);
        tft_draw_string(6, 56, buf, snap->health_dev_count > 0 ? COL_LIME : COL_TEXT, COL_BG);
        snprintf(buf, sizeof(buf), "Deauth:%-3u Rog:%u", (unsigned)snap->total_deauths, (unsigned)snap->rogue_ap_count);
        tft_draw_string(6, 68, buf, snap->total_deauths > 0 ? COL_AMBER : COL_TEXT, COL_BG);
        snprintf(buf, sizeof(buf), "PCAP:%u pkts", (unsigned)pcap_pkts);
        tft_draw_string(6, 80, buf, COL_ACCENT, COL_BG);
        tft_draw_string(4, 114, "U/D:View SEL:Mut", COL_DIM, COL_BG);
    } else if (view == RF_VIEW_MED_BLE) {
        tft_draw_string(4, 20, "MED-BLE AUDIT", COL_LIME, COL_BG);
        if (snap->health_dev_count == 0) {
            tft_draw_string(4, 40, "Scanning SIG UUIDs", COL_DIM, COL_BG);
            tft_draw_string(4, 52, "1808/180D/1810/1F", COL_DIM, COL_BG);
        } else {
            int show = snap->health_dev_count < 4 ? snap->health_dev_count : 4;
            for (int i = 0; i < show; i++) {
                const rf_health_dev_entry_t *h = &snap->health_devs[i];
                int y = 32 + i * 20;
                snprintf(buf, sizeof(buf), "%.9s %ddB", rf_health_kind_name(h->kind), (int)h->rssi);
                tft_draw_string(4, y, buf, COL_WHITE, COL_BG);
                snprintf(buf, sizeof(buf), "%c%c%c%c %.10s",
                    (h->audit_flags & BLE_AUDIT_STATIC_ADDR) ? 'S' : '-',
                    (h->audit_flags & BLE_AUDIT_CONNECTABLE) ? 'C' : '-',
                    (h->audit_flags & BLE_AUDIT_CLEARTEXT_NAME) ? 'N' : '-',
                    (h->audit_flags & BLE_AUDIT_CLEARTEXT_DATA) ? 'D' : '-',
                    h->name[0] ? h->name : "anon");
                tft_draw_string(4, y + 9, buf, COL_AMBER, COL_BG);
            }
        }
        tft_draw_string(4, 114, "S:Mac C:Con N:Nam", COL_DIM, COL_BG);
    } else if (view == RF_VIEW_WIFI) {
        snprintf(buf, sizeof(buf), "WIFI APs (%d) c%u", snap->ap_count, (unsigned)ch);
        tft_draw_string(4, 20, buf, COL_LIME, COL_BG);
        int show = snap->ap_count < 7 ? snap->ap_count : 7;
        for (int i = 0; i < show; i++) {
            const rf_ap_entry_t *ap = &snap->aps[i];
            snprintf(buf, sizeof(buf), "%c%-11.11s %3d", ap->flagged_rogue ? '!' : (ap->is_open ? 'O' : ' '), ap->ssid[0] ? ap->ssid : "<hid>", (int)ap->rssi);
            tft_draw_string(4, 32 + i * 11, buf, ap->flagged_rogue ? COL_RED : COL_TEXT, COL_BG);
        }
        tft_draw_string(4, 114, "ALT:Menu  H:Off", COL_DIM, COL_BG);
    } else if (view == RF_VIEW_BLE) {
        snprintf(buf, sizeof(buf), "BLE %u/s Trk:%d", (unsigned)snap->last_ble_rate, snap->tracker_count);
        tft_draw_string(4, 20, buf, COL_LIME, COL_BG);
        int show = snap->tracker_count < 6 ? snap->tracker_count : 6;
        for (int i = 0; i < show; i++) {
            const rf_tracker_entry_t *tk = &snap->trackers[i];
            snprintf(buf, sizeof(buf), "%-8s %02X:%02X %d", rf_tracker_kind_name(tk->kind), tk->addr[4], tk->addr[5], (int)tk->rssi);
            tft_draw_string(4, 34 + i * 12, buf, COL_AMBER, COL_BG);
        }
        tft_draw_string(4, 114, "ALT:Menu  H:Off", COL_DIM, COL_BG);
    } else {
        snprintf(buf, sizeof(buf), "ALERTS (%d)", snap->alert_count);
        tft_draw_string(4, 20, buf, COL_LIME, COL_BG);
        int show = snap->alert_count < 7 ? snap->alert_count : 7;
        for (int i = 0; i < show; i++) {
            snprintf(buf, sizeof(buf), "%.20s", snap->alerts[i].summary);
            tft_draw_string(4, 32 + i * 11, buf, COL_TEXT, COL_BG);
        }
        tft_draw_string(4, 114, "ALT:Menu  H:Off", COL_DIM, COL_BG);
    }
    tft_flush();
}

/* ---- nRF Sniffer background USB reader task ---- */
static void nrf_sniffer_task(void *arg) {
    (void)arg;
    uint8_t rx[256];
    bool opened = false;

    while (s_sniffer_task_run) {
        if (!opened) {
            if (usb_dfu_host_sniffer_open() == ESP_OK) {
                opened = true;
            } else {
                vTaskDelay(pdMS_TO_TICKS(300));
                continue;
            }
        }
        int n = usb_dfu_host_sniffer_read(rx, sizeof(rx), 100);
        if (n > 0) {
            uint64_t now_us = (uint64_t)esp_timer_get_time();
            xSemaphoreTake(s_lock, portMAX_DELAY);
            nrf_sniffer_feed(&s_sniffer, rx, (size_t)n, now_us, &s_pcap);
            xSemaphoreGive(s_lock);
        } else if (n < 0) {
            usb_dfu_host_sniffer_close();
            opened = false;
            vTaskDelay(pdMS_TO_TICKS(300));
        }
    }
    if (opened) {
        usb_dfu_host_sniffer_close();
    }
    vTaskDelete(NULL);
}

static void render_nrf_sniffer(const usb_dev_info_t *dev, const nrf_sniffer_state_t *sn, size_t pcap_bytes) {
    char buf[32];
    tft_fill(COL_BG);
    draw_header("REVERSEC // SNIFF", "USB");

    if (dev->kind == USB_DEV_NONE) {
        tft_fill_rect(4, 20, CS_TFT_WIDTH - 8, 22, COL_PANEL);
        tft_draw_string(8, 27, "Waiting 5V OTG...", COL_AMBER, COL_PANEL);
    } else {
        tft_fill_rect(4, 20, CS_TFT_WIDTH - 8, 22, COL_PANEL);
        snprintf(buf, sizeof(buf), "USB %04X:%04X", dev->vid, dev->pid);
        tft_draw_string(8, 27, buf, COL_LIME, COL_PANEL);
    }

    snprintf(buf, sizeof(buf), "BLE Pkts: %u", (unsigned)sn->ble_packets);
    tft_draw_string(6, 48, buf, COL_WHITE, COL_BG);
    snprintf(buf, sizeof(buf), "Adv:%u Data:%u", (unsigned)sn->adv_packets, (unsigned)sn->data_packets);
    tft_draw_string(6, 60, buf, COL_TEXT, COL_BG);
    snprintf(buf, sizeof(buf), "Ch:%-2u RSSI:%ddB", (unsigned)sn->last_channel, (int)sn->last_rssi);
    tft_draw_string(6, 72, buf, COL_TEXT, COL_BG);
    snprintf(buf, sizeof(buf), "PCAP:%uK  AP:RevRF", (unsigned)(pcap_bytes / 1024));
    tft_draw_string(4, 84, buf, COL_LIME, COL_BG);
    snprintf(buf, sizeof(buf), "PW: %s", web_portal_get_password());
    tft_draw_string(4, 98, buf, COL_ACCENT, COL_BG);
    tft_draw_string(4, 114, "ALT:Reboot H:Off", COL_DIM, COL_BG);
    tft_flush();
}

static void render_portal_screen(uint32_t pkts, size_t bytes, int med_cnt) {
    char buf[32];
    tft_fill(COL_BG);
    draw_header("REVERSEC // AP", "WEB");
    tft_draw_string(6, 24, "SSID: Reversec-RF", COL_LIME, COL_BG);
    snprintf(buf, sizeof(buf), "Pass: %s", web_portal_get_password());
    tft_draw_string(6, 36, buf, COL_TEXT, COL_BG);
    tft_draw_string(6, 48, "URL:  192.168.4.1", COL_WHITE, COL_BG);
    snprintf(buf, sizeof(buf), "PCAP: %u (%uKB)", (unsigned)pkts, (unsigned)(bytes / 1024));
    tft_draw_string(6, 68, buf, COL_ACCENT, COL_BG);
    snprintf(buf, sizeof(buf), "Med-BLE devs: %d", med_cnt);
    tft_draw_string(6, 80, buf, COL_LIME, COL_BG);
    tft_draw_string(4, 114, "ALT:Menu  H:Off", COL_DIM, COL_BG);
    tft_flush();
}

/* ---- DFU Flasher helpers ---- */
static void dfu_progress_cb(void *ctx, const char *stage, int percent) {
    (void)ctx;
    char buf[32];
    tft_fill_rect(4, 52, CS_TFT_WIDTH - 8, 36, COL_PANEL);
    snprintf(buf, sizeof(buf), "%.16s %d%%", stage ? stage : "Flash", percent);
    tft_draw_string(8, 58, buf, COL_WHITE, COL_PANEL);
    int bar_w = ((CS_TFT_WIDTH - 24) * percent) / 100;
    if (bar_w < 0) bar_w = 0;
    if (bar_w > CS_TFT_WIDTH - 24) bar_w = CS_TFT_WIDTH - 24;
    tft_fill_rect(12, 74, CS_TFT_WIDTH - 24, 8, COL_BG);
    tft_fill_rect(12, 74, bar_w, 8, COL_LIME);
    tft_flush();
}

static bool dfu_cancel_cb(void *ctx) {
    (void)ctx;
    return buttons_poll() == BTN_ALT;
}

static void render_dfu_menu(int sel, const usb_dev_info_t *dev) {
    char buf[32];
    tft_fill(COL_BG);
    draw_header("REVERSEC // DFU", "USB");
    int total = s_fwlib.count;
    if (total == 0) {
        tft_draw_string(6, 36, "No FW in /fwlib", COL_AMBER, COL_BG);
    } else {
        int start = (sel >= 4) ? (sel - 3) : 0;
        for (int row = 0; row < 4 && (start + row) < total; row++) {
            int i = start + row;
            int y = 22 + row * 18;
            bool act = (i == sel);
            uint16_t bg = act ? COL_ACCENT : COL_PANEL;
            tft_fill_rect(4, y, CS_TFT_WIDTH - 8, 16, bg);
            snprintf(buf, sizeof(buf), "%c%.16s", act ? '>' : ' ', s_fwlib.items[i].name);
            tft_draw_string(6, y + 4, buf, act ? COL_WHITE : COL_TEXT, bg);
        }
    }
    if (dev->kind == USB_DEV_NORDIC_DFU) {
        tft_draw_string(6, 98, "DFU Ready! SEL", COL_LIME, COL_BG);
    } else if (dev->kind == USB_DEV_NONE) {
        tft_draw_string(6, 98, "Plug 5V OTG nRF", COL_AMBER, COL_BG);
    } else {
        snprintf(buf, sizeof(buf), "USB %04X:%04X", dev->vid, dev->pid);
        tft_draw_string(6, 98, buf, COL_TEXT, COL_BG);
    }
    tft_draw_string(4, 114, "ALT:Reboot H:Off", COL_DIM, COL_BG);
    tft_flush();
}

void app_main(void) {
    esp_err_t nvs = nvs_flash_init();
    if (nvs == ESP_ERR_NVS_NO_FREE_PAGES || nvs == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ESP_ERROR_CHECK(nvs_flash_init());
    }

    const board_pins_t *bp = board_get_pins();
    ESP_LOGI(TAG, "Starting Reversec Watch Suite on %s", bp->name);

    rgb_led_init();
    buttons_init();
    buzzer_init();
    ESP_ERROR_CHECK(tft_init());

    s_lock = xSemaphoreCreateMutex();
    rf_detectors_init(&s_rf);
    nrf_sniffer_init(&s_sniffer);

    /* Allocate 512 KB PCAP capture ring buffer in PSRAM (fallback to 64 KB DRAM) */
    size_t pcap_cap = PCAP_PSRAM_BYTES;
    uint8_t *pcap_mem = heap_caps_malloc(pcap_cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!pcap_mem) {
        pcap_cap = 64 * 1024;
        pcap_mem = malloc(pcap_cap);
    }
    pcap_buf_init(&s_pcap, pcap_mem, pcap_cap, PCAP_DLT_IEEE802_11);
    ESP_LOGI(TAG, "PCAP capture buffer ready (%u KB)", (unsigned)(pcap_cap / 1024));

    if (fw_library_mount() == ESP_OK) {
        fw_library_scan(&s_fwlib);
        ESP_LOGI(TAG, "/fwlib mounted: %d packages", s_fwlib.count);
    }

    s_portal_ctx.board_name = bp->name;
    s_portal_ctx.mode_name = "Launcher";
    s_portal_ctx.rf = &s_rf;
    s_portal_ctx.sniffer = &s_sniffer;
    s_portal_ctx.pcap = &s_pcap;
    s_portal_ctx.lock = s_lock;

    int launcher_sel = 0;
    int dfu_sel = 0;
    rf_view_t rf_view = RF_VIEW_DASH;
    uint32_t last_tick_sec = 0;
    uint32_t last_draw_ms = 0;
    uint32_t alt_hold_start_ms = 0;
    bool alt_armed = !buttons_is_held(BTN_ALT);

    render_launcher(launcher_sel);

    while (1) {
        uint64_t now_us = (uint64_t)esp_timer_get_time();
        uint32_t now_sec = (uint32_t)(now_us / 1000000ULL);
        uint32_t now_ms = (uint32_t)(now_us / 1000ULL);

        bool alt_held = buttons_is_held(BTN_ALT);
        if (!alt_armed) {
            if (!alt_held) alt_armed = true;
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

        if (now_sec != last_tick_sec) {
            last_tick_sec = now_sec;
            if (s_ble_running || s_mode == SUITE_RF_MONITOR) {
                xSemaphoreTake(s_lock, portMAX_DELAY);
                rf_detectors_tick_1s(&s_rf, now_sec);
                bool alert = s_rf.deauth_alert_active || s_rf.ble_spam_active || s_rf.rogue_ap_count > 0;
                xSemaphoreGive(s_lock);
                if (s_mode == SUITE_RF_MONITOR) {
                    rgb_led_set(alert ? 1 : 0, alert ? 0 : 1, 0);
                }
            }
        }

        button_id_t btn = buttons_poll();
        if (btn == BTN_ALT && !alt_armed) btn = BTN_NONE;

        if (s_mode == SUITE_LAUNCHER) {
            if (btn == BTN_UP) {
                launcher_sel = (launcher_sel + LAUNCHER_COUNT - 1) % LAUNCHER_COUNT;
                render_launcher(launcher_sel);
            } else if (btn == BTN_DOWN) {
                launcher_sel = (launcher_sel + 1) % LAUNCHER_COUNT;
                render_launcher(launcher_sel);
            } else if (btn == BTN_SELECT) {
                if (launcher_sel == 0) {
                    /* RF + Med BLE Monitor */
                    s_mode = SUITE_RF_MONITOR;
                    s_portal_ctx.mode_name = "RF+MedBLE";
                    xSemaphoreTake(s_lock, portMAX_DELAY);
                    pcap_buf_reset(&s_pcap, PCAP_DLT_IEEE802_11);
                    xSemaphoreGive(s_lock);
                    wifi_monitor_start(&s_rf, s_lock, &s_pcap);
                    if (!s_ble_running) {
                        ble_monitor_start(&s_rf, s_lock);
                        s_ble_running = true;
                    }
                    last_draw_ms = 0;
                } else if (launcher_sel == 1) {
                    /* nRF Sniffer (USB-Host + iPhone AP) */
                    s_mode = SUITE_NRF_SNIFFER;
                    s_portal_ctx.mode_name = "nRF-Sniff";
                    xSemaphoreTake(s_lock, portMAX_DELAY);
                    nrf_sniffer_init(&s_sniffer);
                    pcap_buf_reset(&s_pcap, PCAP_DLT_NORDIC_BLE);
                    xSemaphoreGive(s_lock);
                    if (!s_usb_host_active) {
                        usb_dfu_host_start();
                        s_usb_host_active = true;
                    }
                    web_portal_start(&s_portal_ctx);
                    s_sniffer_task_run = true;
                    xTaskCreate(nrf_sniffer_task, "nrf_sniff", 4096, NULL, 6, NULL);
                    last_draw_ms = 0;
                } else if (launcher_sel == 2) {
                    /* iPhone Wi-Fi Portal (+ live passive BLE healthcare audit) */
                    s_mode = SUITE_IPHONE_PORTAL;
                    s_portal_ctx.mode_name = "WebPortal";
                    if (!s_ble_running) {
                        ble_monitor_start(&s_rf, s_lock);
                        s_ble_running = true;
                    }
                    web_portal_start(&s_portal_ctx);
                    last_draw_ms = 0;
                } else if (launcher_sel == 3) {
                    /* nRF DFU Flasher */
                    s_mode = SUITE_DFU_FLASHER;
                    s_portal_ctx.mode_name = "DFU-Flash";
                    if (!s_usb_host_active) {
                        usb_dfu_host_start();
                        s_usb_host_active = true;
                    }
                    last_draw_ms = 0;
                } else if (launcher_sel == 4) {
                    power_off_watch();
                }
            }
        } else if (s_mode == SUITE_RF_MONITOR) {
            if (btn == BTN_UP) {
                rf_view = (rf_view_t)((rf_view + RF_VIEW_COUNT - 1) % RF_VIEW_COUNT);
                last_draw_ms = 0;
            } else if (btn == BTN_DOWN) {
                rf_view = (rf_view_t)((rf_view + 1) % RF_VIEW_COUNT);
                last_draw_ms = 0;
            } else if (btn == BTN_SELECT) {
                buzzer_set_muted(!buzzer_is_muted());
                last_draw_ms = 0;
            } else if (btn == BTN_ALT) {
                wifi_monitor_stop();
                s_mode = SUITE_LAUNCHER;
                s_portal_ctx.mode_name = "Launcher";
                rgb_led_set(0, 0, 0);
                render_launcher(launcher_sel);
                continue;
            }

            if (now_ms - last_draw_ms >= 350) {
                last_draw_ms = now_ms;
                rf_detector_state_t snap;
                uint32_t pkts;
                xSemaphoreTake(s_lock, portMAX_DELAY);
                snap = s_rf;
                pkts = s_pcap.packet_count;
                xSemaphoreGive(s_lock);
                render_rf_monitor(rf_view, &snap, wifi_monitor_current_channel(), pkts);
            }
        } else if (s_mode == SUITE_NRF_SNIFFER) {
            if (btn == BTN_ALT) {
                /* Reboot cleanly to release USB-OTG Host PHY back to USB-Serial/JTAG */
                esp_restart();
            }
            if (now_ms - last_draw_ms >= 400) {
                last_draw_ms = now_ms;
                usb_dev_info_t dev;
                usb_dfu_host_get_device(&dev);
                nrf_sniffer_state_t sn;
                size_t pb;
                xSemaphoreTake(s_lock, portMAX_DELAY);
                sn = s_sniffer;
                pb = pcap_buf_total_bytes(&s_pcap);
                xSemaphoreGive(s_lock);
                render_nrf_sniffer(&dev, &sn, pb);
            }
        } else if (s_mode == SUITE_IPHONE_PORTAL) {
            if (btn == BTN_ALT) {
                web_portal_stop();
                s_mode = SUITE_LAUNCHER;
                s_portal_ctx.mode_name = "Launcher";
                render_launcher(launcher_sel);
                continue;
            }
            if (now_ms - last_draw_ms >= 500) {
                last_draw_ms = now_ms;
                xSemaphoreTake(s_lock, portMAX_DELAY);
                uint32_t pkts = s_pcap.packet_count;
                size_t bytes = pcap_buf_total_bytes(&s_pcap);
                int med = s_rf.health_dev_count;
                xSemaphoreGive(s_lock);
                render_portal_screen(pkts, bytes, med);
            }
        } else if (s_mode == SUITE_DFU_FLASHER) {
            if (btn == BTN_ALT) {
                esp_restart();
            } else if (btn == BTN_UP && s_fwlib.count > 0) {
                dfu_sel = (dfu_sel + s_fwlib.count - 1) % s_fwlib.count;
                last_draw_ms = 0;
            } else if (btn == BTN_DOWN && s_fwlib.count > 0) {
                dfu_sel = (dfu_sel + 1) % s_fwlib.count;
                last_draw_ms = 0;
            } else if (btn == BTN_SELECT && s_fwlib.count > 0) {
                usb_dev_info_t dev;
                usb_dfu_host_get_device(&dev);
                if (dev.kind == USB_DEV_NORDIC_DFU) {
                    const fw_pkg_t *pkg = &s_fwlib.items[dfu_sel];
                    dfu_status_t st = usb_dfu_host_flash_package(
                        pkg->dat_path, pkg->bin_path, dfu_progress_cb, dfu_cancel_cb, NULL);
                    tft_fill_rect(4, 52, CS_TFT_WIDTH - 8, 36, COL_PANEL);
                    tft_draw_string(8, 64, st == DFU_OK ? "FLASH OK!" : "FLASH ERR",
                                    st == DFU_OK ? COL_LIME : COL_RED, COL_PANEL);
                    tft_flush();
                    vTaskDelay(pdMS_TO_TICKS(1500));
                    last_draw_ms = 0;
                }
            }
            if (now_ms - last_draw_ms >= 400) {
                last_draw_ms = now_ms;
                usb_dev_info_t dev;
                usb_dfu_host_get_device(&dev);
                render_dfu_menu(dfu_sel, &dev);
            }
        }

        vTaskDelay(pdMS_TO_TICKS(30));
    }
}
