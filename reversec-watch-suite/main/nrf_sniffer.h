#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "pcap_buf.h"

/* Nordic nRF Sniffer for Bluetooth LE UART SLIP framing (protocol v2/v3) */
#define NRF_SNIFF_SLIP_START   0xABU
#define NRF_SNIFF_SLIP_END     0xBCU
#define NRF_SNIFF_SLIP_ESC     0xCDU
#define NRF_SNIFF_SLIP_ESC_ST  0xACU
#define NRF_SNIFF_SLIP_ESC_END 0xBDU
#define NRF_SNIFF_SLIP_ESC_ESC 0xCEU

#define NRF_SNIFF_PKT_EVENT_LEGACY 0x02U
#define NRF_SNIFF_PKT_EVENT_V3     0x06U
#define NRF_SNIFF_PKT_REQ_SCAN     0x07U

#define NRF_SNIFF_MAX_FRAME    512U

typedef struct {
    uint8_t frame[NRF_SNIFF_MAX_FRAME];
    size_t frame_len;
    bool in_frame;
    bool escaped;

    uint32_t total_frames;
    uint32_t ble_packets;
    uint32_t adv_packets;
    uint32_t data_packets;
    uint32_t crc_ok_packets;
    uint8_t last_channel;
    int8_t last_rssi;
} nrf_sniffer_state_t;

void nrf_sniffer_init(nrf_sniffer_state_t *st);

/* Feed raw bytes from the nRF52840 Sniffer USB CDC-ACM stream.
 * Decoded BLE Link-Layer packets are written to pb (DLT_NORDIC_BLE) if non-NULL.
 * Returns number of BLE event packets decoded in this chunk. */
int nrf_sniffer_feed(
    nrf_sniffer_state_t *st,
    const uint8_t *bytes,
    size_t len,
    uint64_t now_us,
    pcap_buf_t *pb
);

/* Build a SLIP-framed REQ_SCAN_CONT command to start passive BLE scanning on the dongle. */
size_t nrf_sniffer_build_scan_cmd(uint8_t *out, size_t max_out);
