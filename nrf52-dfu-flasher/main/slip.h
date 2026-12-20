#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

/* SLIP special bytes used by Nordic USB Serial DFU */
#define SLIP_END        0xC0
#define SLIP_ESC        0xDB
#define SLIP_ESC_END    0xDC
#define SLIP_ESC_ESC    0xDD

/* Encode raw payload into SLIP frame terminated with SLIP_END.
 * Returns encoded length, or 0 if dst_cap is insufficient. */
size_t slip_encode(const uint8_t *src, size_t src_len, uint8_t *dst, size_t dst_cap);

typedef struct {
    uint8_t *buf;
    size_t cap;
    size_t len;
    bool escaped;
    bool overflow;
} slip_decoder_t;

void slip_decoder_init(slip_decoder_t *dec, uint8_t *buf, size_t cap);
/* Feed one byte into the decoder.
 * Returns true when a complete non-empty frame has been received (length in *out_len). */
bool slip_decoder_feed(slip_decoder_t *dec, uint8_t byte, size_t *out_len);
