#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Standard libpcap link-layer header types */
#define PCAP_DLT_IEEE802_11   105U /* Raw 802.11 Wi-Fi frames */
#define PCAP_DLT_NORDIC_BLE   272U /* Nordic nRF Sniffer for Bluetooth LE */

#define PCAP_GLOBAL_HDR_LEN   24U
#define PCAP_REC_HDR_LEN      16U

typedef struct {
    uint8_t *data;
    size_t capacity;
    size_t used;
    uint32_t linktype;
    uint32_t packet_count;
    uint32_t dropped_count;
} pcap_buf_t;

/* Initialize a PCAP capture buffer over caller-provided storage (e.g. PSRAM). */
bool pcap_buf_init(pcap_buf_t *pb, uint8_t *storage, size_t capacity, uint32_t linktype);

/* Clear captured packets while keeping the same storage and linktype (or switching linktype). */
void pcap_buf_reset(pcap_buf_t *pb, uint32_t linktype);

/* Append one captured packet record (ts_us = timestamp in microseconds). Returns false if full. */
bool pcap_buf_append(pcap_buf_t *pb, uint64_t ts_us, const uint8_t *pkt, uint32_t len, uint32_t orig_len);

/* Total valid .pcap bytes (global header + all appended records). */
size_t pcap_buf_total_bytes(const pcap_buf_t *pb);
