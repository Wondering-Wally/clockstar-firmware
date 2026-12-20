#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define RF_MAX_APS        32
#define RF_MAX_ALERTS     16
#define RF_MAX_TRACKERS   12

/* Tunable defensive thresholds (per 1-second sliding window) */
#define RF_DEAUTH_FLOOD_THRESHOLD     8
#define RF_BLE_SPAM_ADV_THRESHOLD    45
#define RF_BLE_APPLE_SPAM_THRESHOLD  18
#define RF_TRACKER_TTL_SEC           60

typedef enum {
    RF_ALERT_NONE = 0,
    RF_ALERT_DEAUTH_FLOOD,
    RF_ALERT_ROGUE_AP,
    RF_ALERT_BLE_SPAM,
    RF_ALERT_BLE_TRACKER,
} rf_alert_kind_t;

typedef enum {
    BLE_TRACKER_NONE = 0,
    BLE_TRACKER_AIRTAG,
    BLE_TRACKER_TILE,
    BLE_TRACKER_SMARTTAG,
} ble_tracker_kind_t;

typedef struct {
    char ssid[33];
    uint8_t bssid[6];
    uint8_t channel;
    int8_t rssi;
    bool is_open;
    bool flagged_rogue;
    uint32_t last_seen_sec;
} rf_ap_entry_t;

typedef struct {
    uint8_t addr[6];
    ble_tracker_kind_t kind;
    int8_t rssi;
    uint32_t last_seen_sec;
} rf_tracker_entry_t;

typedef struct {
    rf_alert_kind_t kind;
    uint32_t sec;
    char summary[22];
} rf_alert_entry_t;

typedef struct {
    /* Wi-Fi state */
    rf_ap_entry_t aps[RF_MAX_APS];
    int ap_count;
    uint32_t total_deauths;
    uint32_t window_deauths;
    uint32_t last_deauth_rate;
    bool deauth_alert_active;
    uint32_t rogue_ap_count;

    /* BLE state */
    uint32_t total_ble_adv;
    uint32_t window_ble_adv;
    uint32_t last_ble_rate;
    uint32_t window_apple_adv;
    bool ble_spam_active;
    rf_tracker_entry_t trackers[RF_MAX_TRACKERS];
    int tracker_count;

    /* Alert ring log (newest first) */
    rf_alert_entry_t alerts[RF_MAX_ALERTS];
    int alert_count;
    uint32_t new_alert_seq;
} rf_detector_state_t;

void rf_detectors_init(rf_detector_state_t *st);
void rf_detectors_reset(rf_detector_state_t *st);

/* Call once per second to roll per-second rate windows and evaluate floods */
void rf_detectors_tick_1s(rf_detector_state_t *st, uint32_t now_sec);

/* Feed a raw 802.11 management frame (passive promiscuous callback) */
void rf_detectors_on_wifi_mgmt(
    rf_detector_state_t *st,
    const uint8_t *frame,
    size_t len,
    int8_t rssi,
    uint8_t channel,
    uint32_t now_sec
);

/* Classify a raw BLE advertisement payload */
ble_tracker_kind_t rf_ble_classify_tracker(const uint8_t *adv_data, size_t adv_len, bool *is_apple_continuity);

/* Feed a passive BLE advertisement */
void rf_detectors_on_ble_adv(
    rf_detector_state_t *st,
    const uint8_t addr[6],
    int8_t rssi,
    const uint8_t *adv_data,
    size_t adv_len,
    uint32_t now_sec
);

const char *rf_tracker_kind_name(ble_tracker_kind_t kind);
const char *rf_alert_kind_tag(rf_alert_kind_t kind);
