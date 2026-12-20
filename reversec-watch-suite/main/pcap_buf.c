#include "pcap_buf.h"

#include <string.h>

static void put_le16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
}

static void put_le32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
    p[2] = (uint8_t)((v >> 16) & 0xFFU);
    p[3] = (uint8_t)((v >> 24) & 0xFFU);
}

static void write_global_header(pcap_buf_t *pb) {
    uint8_t *h = pb->data;
    put_le32(h + 0,  0xA1B2C3D4U); /* magic_number (microsecond resolution) */
    put_le16(h + 4,  2U);          /* version_major */
    put_le16(h + 6,  4U);          /* version_minor */
    put_le32(h + 8,  0U);          /* thiszone */
    put_le32(h + 12, 0U);          /* sigfigs */
    put_le32(h + 16, 65535U);      /* snaplen */
    put_le32(h + 20, pb->linktype);/* network (DLT) */
    pb->used = PCAP_GLOBAL_HDR_LEN;
}

bool pcap_buf_init(pcap_buf_t *pb, uint8_t *storage, size_t capacity, uint32_t linktype) {
    if (!pb || !storage || capacity < PCAP_GLOBAL_HDR_LEN + PCAP_REC_HDR_LEN) {
        return false;
    }
    memset(pb, 0, sizeof(*pb));
    pb->data = storage;
    pb->capacity = capacity;
    pb->linktype = linktype;
    write_global_header(pb);
    return true;
}

void pcap_buf_reset(pcap_buf_t *pb, uint32_t linktype) {
    if (!pb || !pb->data || pb->capacity < PCAP_GLOBAL_HDR_LEN) return;
    pb->linktype = linktype;
    pb->packet_count = 0;
    pb->dropped_count = 0;
    write_global_header(pb);
}

bool pcap_buf_append(pcap_buf_t *pb, uint64_t ts_us, const uint8_t *pkt, uint32_t len, uint32_t orig_len) {
    if (!pb || !pb->data || !pkt || len == 0) return false;
    if (len > 4096U) len = 4096U;
    if (orig_len < len) orig_len = len;

    size_t need = PCAP_REC_HDR_LEN + (size_t)len;
    if (pb->used + need > pb->capacity) {
        pb->dropped_count++;
        return false;
    }

    uint8_t *dst = pb->data + pb->used;
    uint32_t ts_sec = (uint32_t)(ts_us / 1000000ULL);
    uint32_t ts_usec = (uint32_t)(ts_us % 1000000ULL);

    put_le32(dst + 0,  ts_sec);
    put_le32(dst + 4,  ts_usec);
    put_le32(dst + 8,  len);
    put_le32(dst + 12, orig_len);
    memcpy(dst + PCAP_REC_HDR_LEN, pkt, len);

    pb->used += need;
    pb->packet_count++;
    return true;
}

size_t pcap_buf_total_bytes(const pcap_buf_t *pb) {
    if (!pb || !pb->data) return 0;
    return pb->used;
}
