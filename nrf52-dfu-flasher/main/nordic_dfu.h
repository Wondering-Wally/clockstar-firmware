#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

/* Nordic Secure / Open USB Serial DFU opcodes */
#define NRF_DFU_OP_PROTOCOL_VERSION 0x00
#define NRF_DFU_OP_OBJECT_CREATE    0x01
#define NRF_DFU_OP_RECEIPT_NOTIF    0x02
#define NRF_DFU_OP_CRC_GET          0x03
#define NRF_DFU_OP_OBJECT_EXECUTE   0x04
#define NRF_DFU_OP_OBJECT_SELECT    0x06
#define NRF_DFU_OP_MTU_GET          0x07
#define NRF_DFU_OP_OBJECT_WRITE     0x08
#define NRF_DFU_OP_PING             0x09
#define NRF_DFU_OP_RESPONSE         0x60

#define NRF_DFU_OBJ_COMMAND         0x01 /* Init packet (.dat) */
#define NRF_DFU_OBJ_DATA            0x02 /* Firmware image (.bin) */

#define NRF_DFU_RES_SUCCESS         0x01

typedef enum {
    DFU_OK = 0,
    DFU_ERR_IO,
    DFU_ERR_TIMEOUT,
    DFU_ERR_PROTOCOL,
    DFU_ERR_REMOTE_REJECTED,
    DFU_ERR_CRC_MISMATCH,
    DFU_ERR_READ_FILE,
    DFU_ERR_CANCELLED,
} dfu_status_t;

typedef struct {
    /* Write raw bytes to USB CDC-ACM IN/OUT endpoint. Returns bytes written or <0. */
    int (*write)(void *ctx, const uint8_t *data, size_t len, uint32_t timeout_ms);
    /* Read up to cap raw bytes from USB CDC-ACM. Returns bytes read (>0), 0 on timeout, <0 on error. */
    int (*read)(void *ctx, uint8_t *buf, size_t cap, uint32_t timeout_ms);
    /* Optional progress callback (stage: "INIT" / "FLASH" / "DONE", percent: 0..100). */
    void (*on_progress)(void *ctx, const char *stage, int percent);
    /* Optional cancel check. */
    bool (*should_cancel)(void *ctx);
    void *ctx;
} dfu_transport_t;

/* Streaming reader for firmware files (avoids holding entire 500KB image in RAM) */
typedef struct {
    size_t total_size;
    int (*read_at)(void *ctx, size_t offset, uint8_t *buf, size_t len);
    void *ctx;
} dfu_stream_t;

uint32_t dfu_crc32_update(uint32_t crc, const uint8_t *data, size_t len);
const char *dfu_status_str(dfu_status_t st);

/* Execute full Nordic USB Serial DFU update:
 *   1. Ping + Set PRN = 0 + Get MTU
 *   2. Transfer & execute Init packet (.dat)
 *   3. Transfer & execute Firmware binary (.bin) in bootloader max_size objects
 */
dfu_status_t nordic_dfu_flash(
    const dfu_transport_t *tp,
    const uint8_t *init_dat,
    size_t init_dat_len,
    const dfu_stream_t *fw_stream
);
