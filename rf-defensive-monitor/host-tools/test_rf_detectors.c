/* Host-side unit tests for Clockstar 2.0 passive Wi-Fi/BLE defensive detectors.
 *
 * Build & run:
 *   gcc -Wall -Wextra -Werror -I../main test_rf_detectors.c ../main/rf_detectors.c -o /tmp/test_rf_detectors && /tmp/test_rf_detectors
 */

#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "rf_detectors.h"

static void make_beacon(uint8_t *buf, size_t *out_len, const uint8_t bssid[6], const char *ssid, bool privacy) {
    memset(buf, 0, 128);
    buf[0] = 0x80; /* Mgmt Beacon (type 0, subtype 8) */
    memcpy(buf + 16, bssid, 6);
    uint16_t cap = privacy ? 0x0011U : 0x0001U;
    buf[34] = (uint8_t)(cap & 0xFF);
    buf[35] = (uint8_t)(cap >> 8);
    size_t slen = strlen(ssid);
    buf[36] = 0x00; /* SSID IE */
    buf[37] = (uint8_t)slen;
    memcpy(buf + 38, ssid, slen);
    *out_len = 38 + slen;
}

static void test_deauth_flood(void) {
    rf_detector_state_t st;
    rf_detectors_init(&st);

    uint8_t deauth[26] = {0};
    deauth[0] = 0xC0; /* Mgmt Deauth (type 0, subtype 12) */

    for (int i = 0; i < RF_DEAUTH_FLOOD_THRESHOLD; i++) {
        rf_detectors_on_wifi_mgmt(&st, deauth, sizeof(deauth), -45, 6, 10);
    }
    rf_detectors_tick_1s(&st, 10);
    assert(st.deauth_alert_active);
    assert(st.alert_count == 1);
    assert(st.alerts[0].kind == RF_ALERT_DEAUTH_FLOOD);

    /* Next quiet second clears active flood banner */
    rf_detectors_tick_1s(&st, 11);
    assert(!st.deauth_alert_active);
    printf("[PASS] test_deauth_flood\n");
}

static void test_rogue_ap_downgrade(void) {
    rf_detector_state_t st;
    rf_detectors_init(&st);

    uint8_t frame[128];
    size_t flen = 0;
    const uint8_t bssid_legit[6] = {0xAA, 0xBB, 0xCC, 0x01, 0x02, 0x03};
    const uint8_t bssid_rogue[6] = {0xDE, 0xAD, 0xBE, 0xEF, 0x00, 0x01};

    make_beacon(frame, &flen, bssid_legit, "CorpWiFi", true);
    rf_detectors_on_wifi_mgmt(&st, frame, flen, -50, 1, 20);
    assert(st.rogue_ap_count == 0);

    make_beacon(frame, &flen, bssid_rogue, "CorpWiFi", false);
    rf_detectors_on_wifi_mgmt(&st, frame, flen, -35, 6, 21);
    assert(st.rogue_ap_count == 1);
    assert(st.alert_count == 1);
    assert(st.alerts[0].kind == RF_ALERT_ROGUE_AP);
    /* Only the OPEN AP should be flagged rogue, never the protected AP */
    assert(!st.aps[0].flagged_rogue);
    assert(st.aps[1].flagged_rogue);

    /* Known BSSID changing SSID to impersonate a protected network as OPEN */
    const uint8_t bssid_morph[6] = {0xDE, 0xAD, 0xBE, 0xEF, 0x00, 0x02};
    make_beacon(frame, &flen, bssid_morph, "Guest", false);
    rf_detectors_on_wifi_mgmt(&st, frame, flen, -40, 11, 22);
    assert(st.rogue_ap_count == 1);

    make_beacon(frame, &flen, bssid_morph, "CorpWiFi", false);
    rf_detectors_on_wifi_mgmt(&st, frame, flen, -40, 11, 23);
    assert(st.rogue_ap_count == 2);
    assert(st.aps[2].flagged_rogue);
    assert(!st.aps[0].flagged_rogue);
    printf("[PASS] test_rogue_ap_downgrade\n");
}

static void test_ble_trackers_and_spam(void) {
    rf_detector_state_t st;
    rf_detectors_init(&st);

    /* Apple FindMy / AirTag manufacturer payload */
    const uint8_t airtag_adv[] = { 0x05, 0xFF, 0x4C, 0x00, 0x12, 0x19 };
    const uint8_t addr1[6] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
    rf_detectors_on_ble_adv(&st, addr1, -55, airtag_adv, sizeof(airtag_adv), 30);
    assert(st.tracker_count == 1);
    assert(st.trackers[0].kind == BLE_TRACKER_AIRTAG);

    /* Tile 16-bit UUID 0xFEED */
    const uint8_t tile_adv[] = { 0x03, 0x03, 0xED, 0xFE };
    const uint8_t addr2[6] = {0x22, 0x33, 0x44, 0x55, 0x66, 0x77};
    rf_detectors_on_ble_adv(&st, addr2, -62, tile_adv, sizeof(tile_adv), 31);
    assert(st.tracker_count == 2);
    assert(st.trackers[1].kind == BLE_TRACKER_TILE);

    /* Apple Continuity spam burst */
    const uint8_t apple_spam[] = { 0x05, 0xFF, 0x4C, 0x00, 0x07, 0x19 };
    for (int i = 0; i < RF_BLE_APPLE_SPAM_THRESHOLD; i++) {
        uint8_t raddr[6] = {0xC0, 0x00, 0x00, 0x00, 0x00, (uint8_t)i};
        rf_detectors_on_ble_adv(&st, raddr, -40, apple_spam, sizeof(apple_spam), 32);
    }
    rf_detectors_tick_1s(&st, 32);
    assert(st.ble_spam_active);
    assert(st.alerts[0].kind == RF_ALERT_BLE_SPAM);

    /* Departed trackers expire after RF_TRACKER_TTL_SEC */
    rf_detectors_tick_1s(&st, 31 + RF_TRACKER_TTL_SEC + 1);
    assert(st.tracker_count == 0);
    printf("[PASS] test_ble_trackers_and_spam\n");
}

static void test_ap_eviction_preserves_rogue(void) {
    rf_detector_state_t st;
    rf_detectors_init(&st);

    uint8_t frame[128];
    size_t flen = 0;
    /* Slot 0: open rogue AP with oldest timestamp (t=10), triggered by protected AP in slot 1 */
    const uint8_t bssid_open[6] = {0xDE, 0xAD, 0x00, 0x00, 0x00, 0x00};
    const uint8_t bssid_prot[6] = {0xAA, 0xBB, 0x00, 0x00, 0x00, 0x01};
    make_beacon(frame, &flen, bssid_open, "Office", false);
    rf_detectors_on_wifi_mgmt(&st, frame, flen, -40, 1, 10);
    make_beacon(frame, &flen, bssid_prot, "Office", true);
    rf_detectors_on_wifi_mgmt(&st, frame, flen, -45, 1, 20);
    assert(st.aps[0].flagged_rogue);

    /* Fill remaining slots + trigger one eviction */
    for (int i = 2; i <= RF_MAX_APS; i++) {
        uint8_t bssid[6] = {0x02, 0x00, 0x00, 0x00, 0x00, (uint8_t)i};
        char ssid[16];
        snprintf(ssid, sizeof(ssid), "Net%02d", i);
        make_beacon(frame, &flen, bssid, ssid, true);
        rf_detectors_on_wifi_mgmt(&st, frame, flen, -60, 6, (uint32_t)(20 + i));
    }
    /* Slot 0 (flagged rogue) must still be preserved */
    assert(st.aps[0].flagged_rogue);
    assert(memcmp(st.aps[0].bssid, bssid_open, 6) == 0);

    /* Full table where oldest entry is a protected AP matching an incoming open rogue */
    rf_detectors_init(&st);
    const uint8_t bssid_target[6] = {0xAA, 0xCC, 0x00, 0x00, 0x00, 0x00};
    make_beacon(frame, &flen, bssid_target, "TargetCorp", true);
    rf_detectors_on_wifi_mgmt(&st, frame, flen, -50, 1, 1);
    for (int i = 1; i < RF_MAX_APS; i++) {
        uint8_t bssid[6] = {0x04, 0x00, 0x00, 0x00, 0x00, (uint8_t)i};
        char ssid[16];
        snprintf(ssid, sizeof(ssid), "Other%02d", i);
        make_beacon(frame, &flen, bssid, ssid, true);
        rf_detectors_on_wifi_mgmt(&st, frame, flen, -60, 6, (uint32_t)(10 + i));
    }
    const uint8_t bssid_evil[6] = {0xDE, 0xAD, 0xBE, 0xEF, 0x99, 0x99};
    make_beacon(frame, &flen, bssid_evil, "TargetCorp", false);
    rf_detectors_on_wifi_mgmt(&st, frame, flen, -35, 1, 100);
    assert(st.rogue_ap_count == 1);
    assert(st.alert_count == 1);
    assert(st.alerts[0].kind == RF_ALERT_ROGUE_AP);
    printf("[PASS] test_ap_eviction_preserves_rogue\n");
}

int main(void) {
    test_deauth_flood();
    test_rogue_ap_downgrade();
    test_ap_eviction_preserves_rogue();
    test_ble_trackers_and_spam();
    printf("All RF defensive monitor unit tests passed.\n");
    return 0;
}
