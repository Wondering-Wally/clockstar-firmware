/* Host-side unit tests for SLIP framing, CRC32, and the Nordic USB Serial DFU
 * state machine against an in-memory mock nRF52840 bootloader.
 *
 * Build & run:
 *   gcc -Wall -Wextra -Werror -I../main test_nordic_dfu.c ../main/slip.c ../main/nordic_dfu.c -o test_nordic_dfu && ./test_nordic_dfu
 */

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "slip.h"
#include "nordic_dfu.h"

typedef struct {
    uint8_t rx_wire[4096];
    size_t rx_len;
    size_t rx_pos;

    slip_decoder_t dec;
    uint8_t frame_buf[512];

    uint8_t cur_obj_type;
    uint32_t obj_max_size;
    uint32_t obj_expected_size;
    uint32_t total_offset;
    uint32_t running_crc;

    uint8_t captured_init[512];
    size_t captured_init_len;

    uint8_t captured_fw[16384];
    size_t captured_fw_len;

    int execute_count;
    int progress_calls;
} mock_nrf_t;

static void mock_push_resp(mock_nrf_t *m, const uint8_t *payload, size_t len) {
    uint8_t enc[128];
    size_t n = slip_encode(payload, len, enc, sizeof(enc));
    assert(n > 0);
    assert(m->rx_len + n <= sizeof(m->rx_wire));
    memcpy(m->rx_wire + m->rx_len, enc, n);
    m->rx_len += n;
}

static void put_le32_m(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)((v >> 8) & 0xFF);
    p[2] = (uint8_t)((v >> 16) & 0xFF);
    p[3] = (uint8_t)((v >> 24) & 0xFF);
}

static uint32_t get_le32_m(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void mock_handle_frame(mock_nrf_t *m, const uint8_t *f, size_t len) {
    assert(len >= 1);
    uint8_t op = f[0];
    uint8_t resp[32];

    switch (op) {
        case NRF_DFU_OP_PING:
            resp[0] = NRF_DFU_OP_RESPONSE;
            resp[1] = op;
            resp[2] = NRF_DFU_RES_SUCCESS;
            resp[3] = f[1];
            mock_push_resp(m, resp, 4);
            break;

        case NRF_DFU_OP_RECEIPT_NOTIF:
            resp[0] = NRF_DFU_OP_RESPONSE;
            resp[1] = op;
            resp[2] = NRF_DFU_RES_SUCCESS;
            mock_push_resp(m, resp, 3);
            break;

        case NRF_DFU_OP_MTU_GET:
            resp[0] = NRF_DFU_OP_RESPONSE;
            resp[1] = op;
            resp[2] = NRF_DFU_RES_SUCCESS;
            resp[3] = 131 & 0xFF;
            resp[4] = (131 >> 8) & 0xFF;
            mock_push_resp(m, resp, 5);
            break;

        case NRF_DFU_OP_OBJECT_SELECT:
            m->cur_obj_type = f[1];
            m->obj_max_size = (f[1] == NRF_DFU_OBJ_COMMAND) ? 512 : 4096;
            m->total_offset = 0;
            m->running_crc = 0;
            resp[0] = NRF_DFU_OP_RESPONSE;
            resp[1] = op;
            resp[2] = NRF_DFU_RES_SUCCESS;
            put_le32_m(resp + 3, m->obj_max_size);
            put_le32_m(resp + 7, 0);
            put_le32_m(resp + 11, 0);
            mock_push_resp(m, resp, 15);
            break;

        case NRF_DFU_OP_OBJECT_CREATE:
            assert(f[1] == m->cur_obj_type);
            m->obj_expected_size = get_le32_m(f + 2);
            resp[0] = NRF_DFU_OP_RESPONSE;
            resp[1] = op;
            resp[2] = NRF_DFU_RES_SUCCESS;
            mock_push_resp(m, resp, 3);
            break;

        case NRF_DFU_OP_OBJECT_WRITE: {
            size_t dlen = len - 1;
            const uint8_t *d = f + 1;
            m->running_crc = dfu_crc32_update(m->running_crc, d, dlen);
            m->total_offset += (uint32_t)dlen;
            if (m->cur_obj_type == NRF_DFU_OBJ_COMMAND) {
                assert(m->captured_init_len + dlen <= sizeof(m->captured_init));
                memcpy(m->captured_init + m->captured_init_len, d, dlen);
                m->captured_init_len += dlen;
            } else {
                assert(m->captured_fw_len + dlen <= sizeof(m->captured_fw));
                memcpy(m->captured_fw + m->captured_fw_len, d, dlen);
                m->captured_fw_len += dlen;
            }
            break;
        }

        case NRF_DFU_OP_CRC_GET:
            resp[0] = NRF_DFU_OP_RESPONSE;
            resp[1] = op;
            resp[2] = NRF_DFU_RES_SUCCESS;
            put_le32_m(resp + 3, m->total_offset);
            put_le32_m(resp + 7, m->running_crc);
            mock_push_resp(m, resp, 11);
            break;

        case NRF_DFU_OP_OBJECT_EXECUTE:
            m->execute_count++;
            resp[0] = NRF_DFU_OP_RESPONSE;
            resp[1] = op;
            resp[2] = NRF_DFU_RES_SUCCESS;
            mock_push_resp(m, resp, 3);
            break;

        default:
            fprintf(stderr, "Unexpected opcode 0x%02X\n", op);
            abort();
    }
}

static int mock_write(void *ctx, const uint8_t *data, size_t len, uint32_t timeout_ms) {
    (void)timeout_ms;
    mock_nrf_t *m = (mock_nrf_t *)ctx;
    for (size_t i = 0; i < len; i++) {
        size_t flen = 0;
        if (slip_decoder_feed(&m->dec, data[i], &flen)) {
            mock_handle_frame(m, m->frame_buf, flen);
        }
    }
    return (int)len;
}

static int mock_read(void *ctx, uint8_t *buf, size_t cap, uint32_t timeout_ms) {
    (void)timeout_ms;
    mock_nrf_t *m = (mock_nrf_t *)ctx;
    size_t avail = m->rx_len - m->rx_pos;
    if (avail == 0) return 0;
    if (avail > cap) avail = cap;
    memcpy(buf, m->rx_wire + m->rx_pos, avail);
    m->rx_pos += avail;
    if (m->rx_pos == m->rx_len) {
        m->rx_pos = 0;
        m->rx_len = 0;
    }
    return (int)avail;
}

static void mock_progress(void *ctx, const char *stage, int pct) {
    (void)stage;
    (void)pct;
    mock_nrf_t *m = (mock_nrf_t *)ctx;
    m->progress_calls++;
}

typedef struct {
    const uint8_t *buf;
    size_t len;
} buf_stream_t;

static int buf_read_at(void *ctx, size_t off, uint8_t *dst, size_t len) {
    buf_stream_t *b = (buf_stream_t *)ctx;
    if (off + len > b->len) return -1;
    memcpy(dst, b->buf + off, len);
    return (int)len;
}

static void test_slip_roundtrip(void) {
    const uint8_t raw[] = { 0x01, SLIP_END, 0x42, SLIP_ESC, SLIP_ESC_END, SLIP_ESC_ESC, 0xFF };
    uint8_t enc[64];
    size_t elen = slip_encode(raw, sizeof(raw), enc, sizeof(enc));
    assert(elen == sizeof(raw) + 3); /* 2 escaped bytes + trailing SLIP_END */

    uint8_t out[64];
    slip_decoder_t dec;
    slip_decoder_init(&dec, out, sizeof(out));
    size_t dlen = 0;
    bool got = false;
    for (size_t i = 0; i < elen; i++) {
        if (slip_decoder_feed(&dec, enc[i], &dlen)) {
            got = true;
        }
    }
    assert(got);
    assert(dlen == sizeof(raw));
    assert(memcmp(out, raw, sizeof(raw)) == 0);
    printf("[PASS] test_slip_roundtrip\n");
}

static void test_crc32_known_vector(void) {
    const uint8_t msg[] = "123456789";
    uint32_t crc = dfu_crc32_update(0, msg, 9);
    assert(crc == 0xCBF43926U);
    printf("[PASS] test_crc32_known_vector (0x%08X)\n", crc);
}

static void test_full_dfu_transfer(void) {
    mock_nrf_t mock;
    memset(&mock, 0, sizeof(mock));
    slip_decoder_init(&mock.dec, mock.frame_buf, sizeof(mock.frame_buf));

    /* Synthetic 140-byte .dat init packet containing SLIP special bytes */
    uint8_t init_dat[140];
    for (size_t i = 0; i < sizeof(init_dat); i++) {
        init_dat[i] = (uint8_t)((i * 37) ^ 0xC0);
    }

    /* Synthetic 10,000-byte firmware image (spans 3 x 4096-byte objects) */
    uint8_t fw_img[10000];
    for (size_t i = 0; i < sizeof(fw_img); i++) {
        fw_img[i] = (uint8_t)((i * 13 + 7) & 0xFF);
    }

    buf_stream_t bctx = { .buf = fw_img, .len = sizeof(fw_img) };
    dfu_stream_t fw_stream = {
        .total_size = sizeof(fw_img),
        .read_at = buf_read_at,
        .ctx = &bctx,
    };
    dfu_transport_t tp = {
        .write = mock_write,
        .read = mock_read,
        .on_progress = mock_progress,
        .should_cancel = NULL,
        .ctx = &mock,
    };

    dfu_status_t st = nordic_dfu_flash(&tp, init_dat, sizeof(init_dat), &fw_stream);
    assert(st == DFU_OK);
    assert(mock.captured_init_len == sizeof(init_dat));
    assert(memcmp(mock.captured_init, init_dat, sizeof(init_dat)) == 0);
    assert(mock.captured_fw_len == sizeof(fw_img));
    assert(memcmp(mock.captured_fw, fw_img, sizeof(fw_img)) == 0);
    /* 1 execute for init + 3 executes for 10,000 bytes / 4096-byte objects */
    assert(mock.execute_count == 4);
    assert(mock.progress_calls > 10);
    printf("[PASS] test_full_dfu_transfer (%zuB init, %zuB fw, %d objects executed)\n",
           mock.captured_init_len, mock.captured_fw_len, mock.execute_count);
}

int main(void) {
    test_slip_roundtrip();
    test_crc32_known_vector();
    test_full_dfu_transfer();
    printf("All Nordic DFU host unit tests passed.\n");
    return 0;
}
