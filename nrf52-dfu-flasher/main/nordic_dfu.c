#include "nordic_dfu.h"
#include "slip.h"

#include <string.h>

#define DFU_TIMEOUT_MS      4000
#define DFU_MAX_SLIP_TX     540
#define DFU_MAX_SLIP_RX     128

static inline void put_le16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
}

static inline void put_le32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
    p[2] = (uint8_t)((v >> 16) & 0xFF);
    p[3] = (uint8_t)((v >> 24) & 0xFF);
}

static inline uint16_t get_le16(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static inline uint32_t get_le32(const uint8_t *p) {
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

uint32_t dfu_crc32_update(uint32_t crc, const uint8_t *data, size_t len) {
    crc = ~crc;
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (int b = 0; b < 8; b++) {
            uint32_t mask = -(crc & 1U);
            crc = (crc >> 1) ^ (0xEDB88320U & mask);
        }
    }
    return ~crc;
}

const char *dfu_status_str(dfu_status_t st) {
    switch (st) {
        case DFU_OK:                  return "OK";
        case DFU_ERR_IO:              return "USB IO ERR";
        case DFU_ERR_TIMEOUT:         return "TIMEOUT";
        case DFU_ERR_PROTOCOL:        return "PROTO ERR";
        case DFU_ERR_REMOTE_REJECTED: return "DFU REJECT";
        case DFU_ERR_CRC_MISMATCH:    return "CRC ERROR";
        case DFU_ERR_READ_FILE:       return "FILE ERR";
        case DFU_ERR_CANCELLED:       return "CANCELLED";
        default:                      return "UNKNOWN";
    }
}

static dfu_status_t send_slip(const dfu_transport_t *tp, const uint8_t *payload, size_t len) {
    uint8_t enc[DFU_MAX_SLIP_TX];
    size_t enc_len = slip_encode(payload, len, enc, sizeof(enc));
    if (enc_len == 0) return DFU_ERR_PROTOCOL;

    size_t sent = 0;
    while (sent < enc_len) {
        int n = tp->write(tp->ctx, enc + sent, enc_len - sent, DFU_TIMEOUT_MS);
        if (n <= 0) return DFU_ERR_IO;
        sent += (size_t)n;
    }
    return DFU_OK;
}

static dfu_status_t recv_response(
    const dfu_transport_t *tp,
    uint8_t expected_op,
    uint8_t *out_payload,
    size_t out_cap,
    size_t *out_len
) {
    uint8_t frame[DFU_MAX_SLIP_RX];
    slip_decoder_t dec;
    slip_decoder_init(&dec, frame, sizeof(frame));

    uint8_t rx_buf[64];
    int attempts = 0;
    while (attempts < 40) {
        if (tp->should_cancel && tp->should_cancel(tp->ctx)) {
            return DFU_ERR_CANCELLED;
        }
        int n = tp->read(tp->ctx, rx_buf, sizeof(rx_buf), 200);
        if (n < 0) return DFU_ERR_IO;
        if (n == 0) {
            attempts++;
            continue;
        }
        for (int i = 0; i < n; i++) {
            size_t flen = 0;
            if (slip_decoder_feed(&dec, rx_buf[i], &flen)) {
                if (flen < 3 || frame[0] != NRF_DFU_OP_RESPONSE || frame[1] != expected_op) {
                    return DFU_ERR_PROTOCOL;
                }
                if (frame[2] != NRF_DFU_RES_SUCCESS) {
                    return DFU_ERR_REMOTE_REJECTED;
                }
                size_t plen = flen - 3;
                if (plen > out_cap) return DFU_ERR_PROTOCOL;
                if (out_payload && plen > 0) {
                    memcpy(out_payload, frame + 3, plen);
                }
                if (out_len) *out_len = plen;
                return DFU_OK;
            }
        }
    }
    return DFU_ERR_TIMEOUT;
}

static dfu_status_t dfu_ping(const dfu_transport_t *tp, uint8_t id) {
    uint8_t req[2] = { NRF_DFU_OP_PING, id };
    dfu_status_t st = send_slip(tp, req, sizeof(req));
    if (st != DFU_OK) return st;
    uint8_t resp[4];
    size_t rlen = 0;
    st = recv_response(tp, NRF_DFU_OP_PING, resp, sizeof(resp), &rlen);
    if (st != DFU_OK) return st;
    return (rlen >= 1 && resp[0] == id) ? DFU_OK : DFU_ERR_PROTOCOL;
}

static dfu_status_t dfu_set_prn(const dfu_transport_t *tp, uint16_t prn) {
    uint8_t req[3] = { NRF_DFU_OP_RECEIPT_NOTIF, 0, 0 };
    put_le16(req + 1, prn);
    dfu_status_t st = send_slip(tp, req, sizeof(req));
    if (st != DFU_OK) return st;
    return recv_response(tp, NRF_DFU_OP_RECEIPT_NOTIF, NULL, 0, NULL);
}

static dfu_status_t dfu_get_mtu(const dfu_transport_t *tp, uint16_t *out_mtu) {
    uint8_t req[1] = { NRF_DFU_OP_MTU_GET };
    dfu_status_t st = send_slip(tp, req, sizeof(req));
    if (st != DFU_OK) return st;
    uint8_t resp[4];
    size_t rlen = 0;
    st = recv_response(tp, NRF_DFU_OP_MTU_GET, resp, sizeof(resp), &rlen);
    if (st != DFU_OK) return st;
    if (rlen < 2) return DFU_ERR_PROTOCOL;
    *out_mtu = get_le16(resp);
    return DFU_OK;
}

static dfu_status_t dfu_select(
    const dfu_transport_t *tp,
    uint8_t obj_type,
    uint32_t *max_size,
    uint32_t *offset,
    uint32_t *crc
) {
    uint8_t req[2] = { NRF_DFU_OP_OBJECT_SELECT, obj_type };
    dfu_status_t st = send_slip(tp, req, sizeof(req));
    if (st != DFU_OK) return st;
    uint8_t resp[16];
    size_t rlen = 0;
    st = recv_response(tp, NRF_DFU_OP_OBJECT_SELECT, resp, sizeof(resp), &rlen);
    if (st != DFU_OK) return st;
    if (rlen < 12) return DFU_ERR_PROTOCOL;
    *max_size = get_le32(resp + 0);
    *offset   = get_le32(resp + 4);
    *crc      = get_le32(resp + 8);
    return DFU_OK;
}

static dfu_status_t dfu_create(const dfu_transport_t *tp, uint8_t obj_type, uint32_t size) {
    uint8_t req[6];
    req[0] = NRF_DFU_OP_OBJECT_CREATE;
    req[1] = obj_type;
    put_le32(req + 2, size);
    dfu_status_t st = send_slip(tp, req, sizeof(req));
    if (st != DFU_OK) return st;
    return recv_response(tp, NRF_DFU_OP_OBJECT_CREATE, NULL, 0, NULL);
}

static dfu_status_t dfu_crc_get(const dfu_transport_t *tp, uint32_t *offset, uint32_t *crc) {
    uint8_t req[1] = { NRF_DFU_OP_CRC_GET };
    dfu_status_t st = send_slip(tp, req, sizeof(req));
    if (st != DFU_OK) return st;
    uint8_t resp[12];
    size_t rlen = 0;
    st = recv_response(tp, NRF_DFU_OP_CRC_GET, resp, sizeof(resp), &rlen);
    if (st != DFU_OK) return st;
    if (rlen < 8) return DFU_ERR_PROTOCOL;
    *offset = get_le32(resp + 0);
    *crc    = get_le32(resp + 4);
    return DFU_OK;
}

static dfu_status_t dfu_execute(const dfu_transport_t *tp) {
    uint8_t req[1] = { NRF_DFU_OP_OBJECT_EXECUTE };
    dfu_status_t st = send_slip(tp, req, sizeof(req));
    if (st != DFU_OK) return st;
    return recv_response(tp, NRF_DFU_OP_OBJECT_EXECUTE, NULL, 0, NULL);
}

static dfu_status_t dfu_write_chunk(const dfu_transport_t *tp, const uint8_t *data, size_t len) {
    uint8_t req[1 + 256];
    if (len > 256) return DFU_ERR_PROTOCOL;
    req[0] = NRF_DFU_OP_OBJECT_WRITE;
    memcpy(req + 1, data, len);
    /* With PRN=0, WRITE does not return a response packet */
    return send_slip(tp, req, 1 + len);
}

static dfu_status_t stream_object(
    const dfu_transport_t *tp,
    uint8_t obj_type,
    const dfu_stream_t *stream,
    size_t max_chunk,
    const char *stage_label
) {
    uint32_t max_obj = 0, cur_off = 0, cur_crc = 0;
    dfu_status_t st = dfu_select(tp, obj_type, &max_obj, &cur_off, &cur_crc);
    if (st != DFU_OK) return st;
    if (max_obj == 0) return DFU_ERR_PROTOCOL;

    size_t pos = 0;
    uint32_t running_crc = 0;
    uint8_t chunk_buf[256];

    while (pos < stream->total_size) {
        if (tp->should_cancel && tp->should_cancel(tp->ctx)) {
            return DFU_ERR_CANCELLED;
        }
        size_t obj_len = stream->total_size - pos;
        if (obj_len > max_obj) obj_len = max_obj;

        st = dfu_create(tp, obj_type, (uint32_t)obj_len);
        if (st != DFU_OK) return st;

        size_t obj_sent = 0;
        while (obj_sent < obj_len) {
            if (tp->should_cancel && tp->should_cancel(tp->ctx)) {
                return DFU_ERR_CANCELLED;
            }
            size_t n = obj_len - obj_sent;
            if (n > max_chunk) n = max_chunk;
            if (stream->read_at(stream->ctx, pos + obj_sent, chunk_buf, n) != (int)n) {
                return DFU_ERR_READ_FILE;
            }
            st = dfu_write_chunk(tp, chunk_buf, n);
            if (st != DFU_OK) return st;
            running_crc = dfu_crc32_update(running_crc, chunk_buf, n);
            obj_sent += n;

            if (tp->on_progress) {
                int pct = (int)(((pos + obj_sent) * 100ULL) / stream->total_size);
                tp->on_progress(tp->ctx, stage_label, pct);
            }
        }

        uint32_t remote_off = 0, remote_crc = 0;
        st = dfu_crc_get(tp, &remote_off, &remote_crc);
        if (st != DFU_OK) return st;
        if (remote_off != (uint32_t)(pos + obj_len) || remote_crc != running_crc) {
            return DFU_ERR_CRC_MISMATCH;
        }

        st = dfu_execute(tp);
        if (st != DFU_OK) return st;
        pos += obj_len;
    }

    return DFU_OK;
}

typedef struct {
    const uint8_t *buf;
    size_t len;
} mem_stream_ctx_t;

static int mem_read_at(void *ctx, size_t offset, uint8_t *dst, size_t len) {
    const mem_stream_ctx_t *m = (const mem_stream_ctx_t *)ctx;
    if (offset + len > m->len) return -1;
    memcpy(dst, m->buf + offset, len);
    return (int)len;
}

dfu_status_t nordic_dfu_flash(
    const dfu_transport_t *tp,
    const uint8_t *init_dat,
    size_t init_dat_len,
    const dfu_stream_t *fw_stream
) {
    if (!tp || !init_dat || init_dat_len == 0 || !fw_stream || fw_stream->total_size == 0) {
        return DFU_ERR_PROTOCOL;
    }

    if (tp->on_progress) tp->on_progress(tp->ctx, "PING", 0);
    dfu_status_t st = dfu_ping(tp, 0x01);
    if (st != DFU_OK) return st;

    st = dfu_set_prn(tp, 0);
    if (st != DFU_OK) return st;

    uint16_t mtu = 131;
    st = dfu_get_mtu(tp, &mtu);
    if (st != DFU_OK) return st;

    /* Max raw bytes per WRITE command so SLIP worst-case (2x + 1) fits within MTU */
    size_t max_chunk = (mtu > 4) ? ((size_t)(mtu - 2) / 2 - 1) : 32;
    if (max_chunk > 128) max_chunk = 128;
    if (max_chunk < 16)  max_chunk = 16;

    /* 1. Send & execute Init packet (.dat) */
    mem_stream_ctx_t init_ctx = { .buf = init_dat, .len = init_dat_len };
    dfu_stream_t init_stream = {
        .total_size = init_dat_len,
        .read_at = mem_read_at,
        .ctx = &init_ctx,
    };
    st = stream_object(tp, NRF_DFU_OBJ_COMMAND, &init_stream, max_chunk, "INIT");
    if (st != DFU_OK) return st;

    /* 2. Send & execute Firmware image (.bin) */
    st = stream_object(tp, NRF_DFU_OBJ_DATA, fw_stream, max_chunk, "FLASH");
    if (st != DFU_OK) return st;

    if (tp->on_progress) tp->on_progress(tp->ctx, "DONE", 100);
    return DFU_OK;
}
