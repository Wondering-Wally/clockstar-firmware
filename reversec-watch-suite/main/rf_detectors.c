#include "rf_detectors.h"

#include <stdio.h>
#include <string.h>

static void push_alert(rf_detector_state_t *st, rf_alert_kind_t kind, uint32_t sec, const char *summary) {
    /* Deduplicate identical alert within 5 seconds */
    if (st->alert_count > 0 &&
        st->alerts[0].kind == kind &&
        strcmp(st->alerts[0].summary, summary) == 0 &&
        (sec - st->alerts[0].sec) < 5) {
        return;
    }
    int move = (st->alert_count < RF_MAX_ALERTS) ? st->alert_count : (RF_MAX_ALERTS - 1);
    if (move > 0) {
        memmove(&st->alerts[1], &st->alerts[0], (size_t)move * sizeof(rf_alert_entry_t));
    }
    st->alerts[0].kind = kind;
    st->alerts[0].sec = sec;
    snprintf(st->alerts[0].summary, sizeof(st->alerts[0].summary), "%.21s", summary);
    if (st->alert_count < RF_MAX_ALERTS) {
        st->alert_count++;
    }
    st->new_alert_seq++;
}

void rf_detectors_init(rf_detector_state_t *st) {
    memset(st, 0, sizeof(*st));
}

void rf_detectors_reset(rf_detector_state_t *st) {
    memset(st, 0, sizeof(*st));
}

void rf_detectors_tick_1s(rf_detector_state_t *st, uint32_t now_sec) {
    st->last_deauth_rate = st->window_deauths;
    st->window_deauths = 0;

    if (st->last_deauth_rate >= RF_DEAUTH_FLOOD_THRESHOLD) {
        st->deauth_alert_active = true;
        char msg[32];
        snprintf(msg, sizeof(msg), "DEAUTH %u/s", (unsigned)st->last_deauth_rate);
        push_alert(st, RF_ALERT_DEAUTH_FLOOD, now_sec, msg);
    } else {
        st->deauth_alert_active = false;
    }

    st->last_ble_rate = st->window_ble_adv;
    uint32_t apple_rate = st->window_apple_adv;
    st->window_ble_adv = 0;
    st->window_apple_adv = 0;

    if (st->last_ble_rate >= RF_BLE_SPAM_ADV_THRESHOLD || apple_rate >= RF_BLE_APPLE_SPAM_THRESHOLD) {
        st->ble_spam_active = true;
        char msg[32];
        if (apple_rate >= RF_BLE_APPLE_SPAM_THRESHOLD) {
            snprintf(msg, sizeof(msg), "BLE SPAM APPL %u/s", (unsigned)apple_rate);
        } else {
            snprintf(msg, sizeof(msg), "BLE FLOOD %u/s", (unsigned)st->last_ble_rate);
        }
        push_alert(st, RF_ALERT_BLE_SPAM, now_sec, msg);
    } else {
        st->ble_spam_active = false;
    }

    /* Expire departed BLE trackers that have not advertised within RF_TRACKER_TTL_SEC */
    int kept = 0;
    for (int i = 0; i < st->tracker_count; i++) {
        if (now_sec < st->trackers[i].last_seen_sec ||
            (now_sec - st->trackers[i].last_seen_sec) <= RF_TRACKER_TTL_SEC) {
            if (kept != i) {
                st->trackers[kept] = st->trackers[i];
            }
            kept++;
        }
    }
    st->tracker_count = kept;
}

static void flag_open_rogue(rf_detector_state_t *st, rf_ap_entry_t *e, uint32_t now_sec) {
    if (!e->is_open || e->flagged_rogue) return;
    e->flagged_rogue = true;
    st->rogue_ap_count++;
    char msg[32];
    snprintf(msg, sizeof(msg), "ROGUE %.15s", e->ssid);
    push_alert(st, RF_ALERT_ROGUE_AP, now_sec, msg);
}

static void check_downgrade(rf_detector_state_t *st, int idx, uint32_t now_sec) {
    rf_ap_entry_t *cur = &st->aps[idx];
    if (cur->ssid[0] == '\0') return;

    /* Evil-twin / security-downgrade: same non-empty SSID on distinct BSSIDs
     * where one is protected and one is OPEN — flag ONLY the OPEN candidate. */
    for (int i = 0; i < st->ap_count; i++) {
        if (i == idx) continue;
        if (strcmp(st->aps[i].ssid, cur->ssid) == 0 && st->aps[i].is_open != cur->is_open) {
            if (cur->is_open) {
                flag_open_rogue(st, cur, now_sec);
            } else {
                flag_open_rogue(st, &st->aps[i], now_sec);
            }
        }
    }
}

static void record_beacon(
    rf_detector_state_t *st,
    const uint8_t bssid[6],
    const char *ssid,
    uint8_t channel,
    int8_t rssi,
    bool is_open,
    uint32_t now_sec
) {
    /* Update existing BSSID and re-check for SSID/privacy downgrade */
    for (int i = 0; i < st->ap_count; i++) {
        if (memcmp(st->aps[i].bssid, bssid, 6) == 0) {
            st->aps[i].rssi = rssi;
            st->aps[i].channel = channel;
            st->aps[i].last_seen_sec = now_sec;
            st->aps[i].is_open = is_open;
            if (ssid[0] != '\0') {
                snprintf(st->aps[i].ssid, sizeof(st->aps[i].ssid), "%.32s", ssid);
            }
            check_downgrade(st, i, now_sec);
            return;
        }
    }

    int slot = st->ap_count;
    bool evicted_downgrade_match = false;
    if (slot >= RF_MAX_APS) {
        /* Prefer evicting oldest unflagged entry with a different SSID so we don't drop a downgrade partner */
        slot = -1;
        uint32_t oldest = UINT32_MAX;
        for (int i = 0; i < RF_MAX_APS; i++) {
            if (!st->aps[i].flagged_rogue &&
                (ssid[0] == '\0' || strcmp(st->aps[i].ssid, ssid) != 0) &&
                st->aps[i].last_seen_sec <= oldest) {
                oldest = st->aps[i].last_seen_sec;
                slot = i;
            }
        }
        /* Fall back to oldest unflagged overall */
        if (slot < 0) {
            oldest = UINT32_MAX;
            for (int i = 0; i < RF_MAX_APS; i++) {
                if (!st->aps[i].flagged_rogue && st->aps[i].last_seen_sec <= oldest) {
                    oldest = st->aps[i].last_seen_sec;
                    slot = i;
                }
            }
        }
        /* Fall back to oldest overall only if all entries are flagged */
        if (slot < 0) {
            slot = 0;
            oldest = st->aps[0].last_seen_sec;
            for (int i = 1; i < RF_MAX_APS; i++) {
                if (st->aps[i].last_seen_sec < oldest) {
                    oldest = st->aps[i].last_seen_sec;
                    slot = i;
                }
            }
        }
        /* If the evicted entry itself was a protected/open partner for this SSID, remember it before overwriting */
        if (ssid[0] != '\0' && strcmp(st->aps[slot].ssid, ssid) == 0 && st->aps[slot].is_open != is_open) {
            evicted_downgrade_match = true;
        }
    } else {
        st->ap_count++;
    }

    rf_ap_entry_t *e = &st->aps[slot];
    memset(e, 0, sizeof(*e));
    snprintf(e->ssid, sizeof(e->ssid), "%.32s", ssid);
    memcpy(e->bssid, bssid, 6);
    e->channel = channel;
    e->rssi = rssi;
    e->is_open = is_open;
    e->flagged_rogue = false;
    e->last_seen_sec = now_sec;

    if (evicted_downgrade_match && e->is_open) {
        flag_open_rogue(st, e, now_sec);
    }
    check_downgrade(st, slot, now_sec);
}

void rf_detectors_on_wifi_mgmt(
    rf_detector_state_t *st,
    const uint8_t *frame,
    size_t len,
    int8_t rssi,
    uint8_t channel,
    uint32_t now_sec
) {
    if (!st || !frame || len < 24) return;

    uint8_t fc0 = frame[0];
    uint8_t ftype = (fc0 >> 2) & 0x03;
    uint8_t fsub = (fc0 >> 4) & 0x0F;
    if (ftype != 0) return; /* Management frames only */

    /* Subtype 0x0C = Deauthentication, 0x0A = Disassociation */
    if (fsub == 0x0C || fsub == 0x0A) {
        st->total_deauths++;
        st->window_deauths++;
        return;
    }

    /* Subtype 0x08 = Beacon: 24-byte header + 12-byte fixed params (timestamp[8], interval[2], cap[2]) */
    if (fsub == 0x08 && len >= 38) {
        const uint8_t *bssid = frame + 16;
        uint16_t cap = (uint16_t)frame[34] | ((uint16_t)frame[35] << 8);
        bool privacy = (cap & 0x0010U) != 0;

        char ssid[33] = {0};
        size_t pos = 36;
        while (pos + 2 <= len) {
            uint8_t tag = frame[pos];
            uint8_t tlen = frame[pos + 1];
            if (pos + 2 + tlen > len) break;
            if (tag == 0) { /* SSID IE */
                size_t copy = (tlen < 32) ? tlen : 32;
                memcpy(ssid, frame + pos + 2, copy);
                ssid[copy] = '\0';
                break;
            }
            pos += 2 + tlen;
        }
        record_beacon(st, bssid, ssid, channel, rssi, !privacy, now_sec);
    }
}

ble_tracker_kind_t rf_ble_classify_tracker(const uint8_t *adv_data, size_t adv_len, bool *is_apple_continuity) {
    if (is_apple_continuity) *is_apple_continuity = false;
    if (!adv_data || adv_len < 2) return BLE_TRACKER_NONE;

    size_t pos = 0;
    while (pos < adv_len) {
        uint8_t elen = adv_data[pos];
        if (elen == 0 || pos + 1 + elen > adv_len) break;
        uint8_t etype = adv_data[pos + 1];
        const uint8_t *val = adv_data + pos + 2;
        size_t vlen = (size_t)elen - 1;

        /* 16-bit Service UUIDs (0x02/0x03) or Service Data (0x16) */
        if ((etype == 0x02 || etype == 0x03 || etype == 0x16) && vlen >= 2) {
            for (size_t i = 0; i + 2 <= vlen; i += (etype == 0x16 ? vlen : 2)) {
                uint16_t uuid = (uint16_t)val[i] | ((uint16_t)val[i + 1] << 8);
                if (uuid == 0xFEED) return BLE_TRACKER_TILE;
                if (uuid == 0xFD5A) return BLE_TRACKER_SMARTTAG;
            }
        }

        /* Manufacturer Specific Data (0xFF) */
        if (etype == 0xFF && vlen >= 3) {
            uint16_t company = (uint16_t)val[0] | ((uint16_t)val[1] << 8);
            if (company == 0x004C) { /* Apple Inc. */
                uint8_t sub = val[2];
                if (sub == 0x12) { /* FindMy / AirTag offline finding */
                    return BLE_TRACKER_AIRTAG;
                }
                /* Apple Continuity proximity pairing / nearby action (used by BLE spam tools) */
                if (sub == 0x07 || sub == 0x0F || sub == 0x05) {
                    if (is_apple_continuity) *is_apple_continuity = true;
                }
            }
        }

        pos += 1 + elen;
    }

    return BLE_TRACKER_NONE;
}

static ble_health_kind_t uuid16_to_health(uint16_t uuid) {
    switch (uuid) {
        case 0x1808: return BLE_HEALTH_GLUCOSE;
        case 0x1809: return BLE_HEALTH_THERMOMETER;
        case 0x180D: return BLE_HEALTH_HEART_RATE;
        case 0x1810: return BLE_HEALTH_BLOOD_PRESS;
        case 0x181D: return BLE_HEALTH_WEIGHT;
        case 0x181F: return BLE_HEALTH_CGM;
        case 0x1822: return BLE_HEALTH_PULSE_OX;
        default:     return BLE_HEALTH_NONE;
    }
}

static ble_health_kind_t parse_health_adv(
    const uint8_t *adv_data,
    size_t adv_len,
    uint16_t *out_uuid,
    uint8_t *out_flags,
    char name_out[20]
) {
    ble_health_kind_t found = BLE_HEALTH_NONE;
    uint16_t found_uuid = 0;
    uint8_t flags = 0;
    name_out[0] = '\0';

    if (!adv_data || adv_len < 2) {
        *out_uuid = 0;
        *out_flags = 0;
        return BLE_HEALTH_NONE;
    }

    size_t pos = 0;
    while (pos < adv_len) {
        uint8_t elen = adv_data[pos];
        if (elen == 0 || pos + 1 + elen > adv_len) break;
        uint8_t etype = adv_data[pos + 1];
        const uint8_t *val = adv_data + pos + 2;
        size_t vlen = (size_t)elen - 1;

        /* 16-bit Service UUIDs (0x02/0x03) or Service Data (0x16) */
        if ((etype == 0x02 || etype == 0x03 || etype == 0x16) && vlen >= 2) {
            for (size_t i = 0; i + 2 <= vlen; i += (etype == 0x16 ? vlen : 2)) {
                uint16_t uuid = (uint16_t)val[i] | ((uint16_t)val[i + 1] << 8);
                ble_health_kind_t hk = uuid16_to_health(uuid);
                if (hk != BLE_HEALTH_NONE) {
                    found = hk;
                    found_uuid = uuid;
                    if (etype == 0x16 && vlen > 2) {
                        flags |= BLE_AUDIT_CLEARTEXT_DATA;
                    }
                }
            }
        }

        /* Shortened (0x08) or Complete (0x09) Local Name */
        if ((etype == 0x08 || etype == 0x09) && vlen > 0) {
            size_t copy = vlen < 19 ? vlen : 19;
            memcpy(name_out, val, copy);
            name_out[copy] = '\0';
            flags |= BLE_AUDIT_CLEARTEXT_NAME;
        }

        pos += 1 + elen;
    }

    *out_uuid = found_uuid;
    *out_flags = flags;
    return found;
}

static void record_health_device(
    rf_detector_state_t *st,
    const uint8_t addr[6],
    uint8_t addr_type,
    uint8_t adv_event_type,
    int8_t rssi,
    const uint8_t *adv_data,
    size_t adv_len,
    uint32_t now_sec
) {
    uint16_t uuid16 = 0;
    uint8_t flags = 0;
    char name[20];
    ble_health_kind_t hk = parse_health_adv(adv_data, adv_len, &uuid16, &flags, name);
    if (hk == BLE_HEALTH_NONE) return;

    /* addr_type == 0 is BLE_ADDR_PUBLIC; static random has top 2 bits == 11 (MSB addr[5] in LE) */
    if (addr_type == 0 || ((addr[5] & 0xC0U) == 0xC0U)) {
        flags |= BLE_AUDIT_STATIC_ADDR;
    }
    /* adv_event_type == 0 is ADV_IND (connectable undirected) */
    if (adv_event_type == 0) {
        flags |= BLE_AUDIT_CONNECTABLE;
    }

    for (int i = 0; i < st->health_dev_count; i++) {
        if (memcmp(st->health_devs[i].addr, addr, 6) == 0) {
            st->health_devs[i].rssi = rssi;
            st->health_devs[i].audit_flags |= flags;
            if (name[0] != '\0') {
                strncpy(st->health_devs[i].name, name, sizeof(st->health_devs[i].name) - 1);
                st->health_devs[i].name[sizeof(st->health_devs[i].name) - 1] = '\0';
            }
            st->health_devs[i].last_seen_sec = now_sec;
            return;
        }
    }

    int slot = st->health_dev_count;
    if (slot >= RF_MAX_HEALTH_DEVS) {
        slot = 0;
        uint32_t oldest = st->health_devs[0].last_seen_sec;
        for (int i = 1; i < RF_MAX_HEALTH_DEVS; i++) {
            if (st->health_devs[i].last_seen_sec < oldest) {
                oldest = st->health_devs[i].last_seen_sec;
                slot = i;
            }
        }
    } else {
        st->health_dev_count++;
    }

    rf_health_dev_entry_t *e = &st->health_devs[slot];
    memcpy(e->addr, addr, 6);
    e->kind = hk;
    e->uuid16 = uuid16;
    e->audit_flags = flags;
    strncpy(e->name, name, sizeof(e->name) - 1);
    e->name[sizeof(e->name) - 1] = '\0';
    e->rssi = rssi;
    e->last_seen_sec = now_sec;

    char msg[32];
    snprintf(msg, sizeof(msg), "%s %04X %ddB", rf_health_kind_name(hk), uuid16, (int)rssi);
    push_alert(st, RF_ALERT_BLE_HEALTH, now_sec, msg);
}

void rf_detectors_on_ble_adv_ex(
    rf_detector_state_t *st,
    const uint8_t addr[6],
    uint8_t addr_type,
    uint8_t adv_event_type,
    int8_t rssi,
    const uint8_t *adv_data,
    size_t adv_len,
    uint32_t now_sec
) {
    if (!st || !addr) return;
    st->total_ble_adv++;
    st->window_ble_adv++;

    record_health_device(st, addr, addr_type, adv_event_type, rssi, adv_data, adv_len, now_sec);

    bool is_apple = false;
    ble_tracker_kind_t tk = rf_ble_classify_tracker(adv_data, adv_len, &is_apple);
    if (is_apple) {
        st->window_apple_adv++;
    }
    if (tk == BLE_TRACKER_NONE) return;

    for (int i = 0; i < st->tracker_count; i++) {
        if (memcmp(st->trackers[i].addr, addr, 6) == 0) {
            st->trackers[i].rssi = rssi;
            st->trackers[i].last_seen_sec = now_sec;
            return;
        }
    }

    int slot = st->tracker_count;
    if (slot >= RF_MAX_TRACKERS) {
        slot = 0;
        uint32_t oldest = st->trackers[0].last_seen_sec;
        for (int i = 1; i < RF_MAX_TRACKERS; i++) {
            if (st->trackers[i].last_seen_sec < oldest) {
                oldest = st->trackers[i].last_seen_sec;
                slot = i;
            }
        }
    } else {
        st->tracker_count++;
    }

    memcpy(st->trackers[slot].addr, addr, 6);
    st->trackers[slot].kind = tk;
    st->trackers[slot].rssi = rssi;
    st->trackers[slot].last_seen_sec = now_sec;

    char msg[32];
    snprintf(msg, sizeof(msg), "%s %02X:%02X %ddB",
             rf_tracker_kind_name(tk), addr[4], addr[5], (int)rssi);
    push_alert(st, RF_ALERT_BLE_TRACKER, now_sec, msg);
}

void rf_detectors_on_ble_adv(
    rf_detector_state_t *st,
    const uint8_t addr[6],
    int8_t rssi,
    const uint8_t *adv_data,
    size_t adv_len,
    uint32_t now_sec
) {
    rf_detectors_on_ble_adv_ex(st, addr, 1, 3, rssi, adv_data, adv_len, now_sec);
}

const char *rf_tracker_kind_name(ble_tracker_kind_t kind) {
    switch (kind) {
        case BLE_TRACKER_AIRTAG:   return "AirTag";
        case BLE_TRACKER_TILE:     return "Tile";
        case BLE_TRACKER_SMARTTAG: return "SmartTag";
        default:                   return "BLE";
    }
}

const char *rf_health_kind_name(ble_health_kind_t kind) {
    switch (kind) {
        case BLE_HEALTH_GLUCOSE:     return "Glucose";
        case BLE_HEALTH_THERMOMETER: return "Therm";
        case BLE_HEALTH_HEART_RATE:  return "HeartRate";
        case BLE_HEALTH_BLOOD_PRESS: return "BloodPres";
        case BLE_HEALTH_WEIGHT:      return "Weight";
        case BLE_HEALTH_CGM:         return "CGM";
        case BLE_HEALTH_PULSE_OX:    return "PulseOx";
        default:                     return "Health";
    }
}

const char *rf_alert_kind_tag(rf_alert_kind_t kind) {
    switch (kind) {
        case RF_ALERT_DEAUTH_FLOOD: return "DEAUTH";
        case RF_ALERT_ROGUE_AP:     return "ROGUE";
        case RF_ALERT_BLE_SPAM:     return "SPAM";
        case RF_ALERT_BLE_TRACKER:  return "TRACK";
        case RF_ALERT_BLE_HEALTH:   return "MED-BLE";
        default:                    return "INFO";
    }
}
