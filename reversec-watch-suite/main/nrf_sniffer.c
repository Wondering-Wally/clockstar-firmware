#include "nrf_sniffer.h"

#include <string.h>

void nrf_sniffer_init(nrf_sniffer_state_t *st) {
    if (!st) return;
    memset(st, 0, sizeof(*st));
}

static bool handle_frame(nrf_sniffer_state_t *st, uint64_t now_us, pcap_buf_t *pb) {
    if (st->frame_len < 7U) return false;
    st->total_frames++;

    /* Nordic nRF Sniffer v2/v3 header:
     *   [0]     board_id (v3) OR payload_len_lo (v2)
     * Standard v3 wire layout (6-byte UART header + BLE header):
     *   [0..1]  payload_len (LE)
     *   [2]     proto_ver (2 or 3)
     *   [3..4]  packet_counter (LE)
     *   [5]     packet_id (0x02 legacy event, 0x06 v3 event)
     * BLE packet header starts at [6]:
     *   [6]     ble_header_len (typically 10)
     *   [7]     flags (bit 0 = CRC OK, bit 1 = direction)
     *   [8]     channel (0..39; 37/38/39 = advertising)
     *   [9]     rssi (unsigned magnitude; dBm = -(int8_t)rssi)
     */
    uint8_t proto_ver = st->frame[2];
    uint8_t pkt_id = st->frame[5];
    if ((proto_ver != 2U && proto_ver != 3U) ||
        (pkt_id != NRF_SNIFF_PKT_EVENT_LEGACY && pkt_id != NRF_SNIFF_PKT_EVENT_V3)) {
        return false;
    }

    if (st->frame_len < 16U) return false;

    uint8_t flags = st->frame[7];
    uint8_t channel = st->frame[8];
    int8_t rssi_dbm = (int8_t)(-(int)st->frame[9]);

    st->ble_packets++;
    st->last_channel = channel;
    st->last_rssi = rssi_dbm;
    if (flags & 0x01U) {
        st->crc_ok_packets++;
    }
    if (channel >= 37U && channel <= 39U) {
        st->adv_packets++;
    } else {
        st->data_packets++;
    }

    if (pb) {
        /* DLT_NORDIC_BLE (272): board_id (1B) + 6-byte UART header + 10-byte BLE header + PDU.
         * Nordic nRF Sniffer v3 (pkt_id 0x06) inserts a 1-byte DMA alignment pad at frame[16]
         * before the BLE Access Address; strip it and decrement payload_len so Wireshark decodes cleanly. */
        uint8_t dlt_pkt[NRF_SNIFF_MAX_FRAME + 1];
        dlt_pkt[0] = 0x00; /* board_id */
        size_t out_len = 1;
        if (proto_ver == 3U && pkt_id == NRF_SNIFF_PKT_EVENT_V3 && st->frame_len > 17U) {
            memcpy(dlt_pkt + 1, st->frame, 16U);
            uint16_t plen = (uint16_t)dlt_pkt[1] | ((uint16_t)dlt_pkt[2] << 8);
            if (plen > 0) {
                plen--;
                dlt_pkt[1] = (uint8_t)(plen & 0xFFU);
                dlt_pkt[2] = (uint8_t)((plen >> 8) & 0xFFU);
            }
            size_t tail = st->frame_len - 17U;
            if (16U + tail > NRF_SNIFF_MAX_FRAME) tail = NRF_SNIFF_MAX_FRAME - 16U;
            memcpy(dlt_pkt + 17, st->frame + 17, tail);
            out_len = 17U + tail;
        } else {
            size_t copy_len = st->frame_len;
            if (copy_len > NRF_SNIFF_MAX_FRAME) copy_len = NRF_SNIFF_MAX_FRAME;
            memcpy(dlt_pkt + 1, st->frame, copy_len);
            out_len = 1U + copy_len;
        }
        pcap_buf_append(pb, now_us, dlt_pkt, (uint32_t)out_len, (uint32_t)out_len);
    }
    return true;
}

int nrf_sniffer_feed(
    nrf_sniffer_state_t *st,
    const uint8_t *bytes,
    size_t len,
    uint64_t now_us,
    pcap_buf_t *pb
) {
    if (!st || !bytes || len == 0) return 0;
    int decoded = 0;

    for (size_t i = 0; i < len; i++) {
        uint8_t b = bytes[i];
        if (b == NRF_SNIFF_SLIP_START) {
            st->in_frame = true;
            st->escaped = false;
            st->frame_len = 0;
            continue;
        }
        if (!st->in_frame) continue;

        if (b == NRF_SNIFF_SLIP_END) {
            if (handle_frame(st, now_us, pb)) {
                decoded++;
            }
            st->in_frame = false;
            st->escaped = false;
            st->frame_len = 0;
            continue;
        }

        if (st->escaped) {
            st->escaped = false;
            if (b == NRF_SNIFF_SLIP_ESC_ST) b = NRF_SNIFF_SLIP_START;
            else if (b == NRF_SNIFF_SLIP_ESC_END) b = NRF_SNIFF_SLIP_END;
            else if (b == NRF_SNIFF_SLIP_ESC_ESC) b = NRF_SNIFF_SLIP_ESC;
        } else if (b == NRF_SNIFF_SLIP_ESC) {
            st->escaped = true;
            continue;
        }

        if (st->frame_len < NRF_SNIFF_MAX_FRAME) {
            st->frame[st->frame_len++] = b;
        } else {
            /* Oversized frame: drop until next SLIP_START */
            st->in_frame = false;
            st->frame_len = 0;
        }
    }
    return decoded;
}

size_t nrf_sniffer_build_scan_cmd(uint8_t *out, size_t max_out) {
    /* Nordic nRF Sniffer REQ_SCAN_CONT uses v1 command header + 1-byte scan flags:
     * [header_len=6, payload_len=1, proto_ver=1, counter_lo=0, counter_hi=0, pkt_id=0x07, flags=0x00] */
    const uint8_t raw[7] = { 0x06, 0x01, 0x01, 0x00, 0x00, NRF_SNIFF_PKT_REQ_SCAN, 0x00 };
    if (!out || max_out < 9) return 0;
    size_t pos = 0;
    out[pos++] = NRF_SNIFF_SLIP_START;
    for (size_t i = 0; i < sizeof(raw); i++) {
        out[pos++] = raw[i];
    }
    out[pos++] = NRF_SNIFF_SLIP_END;
    return pos;
}
