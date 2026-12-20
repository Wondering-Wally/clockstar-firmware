#include "slip.h"

size_t slip_encode(const uint8_t *src, size_t src_len, uint8_t *dst, size_t dst_cap) {
    size_t out = 0;
    for (size_t i = 0; i < src_len; i++) {
        uint8_t b = src[i];
        if (b == SLIP_END) {
            if (out + 2 > dst_cap) return 0;
            dst[out++] = SLIP_ESC;
            dst[out++] = SLIP_ESC_END;
        } else if (b == SLIP_ESC) {
            if (out + 2 > dst_cap) return 0;
            dst[out++] = SLIP_ESC;
            dst[out++] = SLIP_ESC_ESC;
        } else {
            if (out + 1 > dst_cap) return 0;
            dst[out++] = b;
        }
    }
    if (out + 1 > dst_cap) return 0;
    dst[out++] = SLIP_END;
    return out;
}

void slip_decoder_init(slip_decoder_t *dec, uint8_t *buf, size_t cap) {
    dec->buf = buf;
    dec->cap = cap;
    dec->len = 0;
    dec->escaped = false;
    dec->overflow = false;
}

bool slip_decoder_feed(slip_decoder_t *dec, uint8_t byte, size_t *out_len) {
    if (byte == SLIP_END) {
        bool valid = (dec->len > 0) && !dec->overflow;
        if (valid && out_len) {
            *out_len = dec->len;
        }
        dec->len = 0;
        dec->escaped = false;
        dec->overflow = false;
        return valid;
    }

    if (dec->overflow) {
        return false;
    }

    if (dec->escaped) {
        dec->escaped = false;
        if (byte == SLIP_ESC_END) {
            byte = SLIP_END;
        } else if (byte == SLIP_ESC_ESC) {
            byte = SLIP_ESC;
        } else {
            /* Protocol error: drop frame */
            dec->overflow = true;
            return false;
        }
    } else if (byte == SLIP_ESC) {
        dec->escaped = true;
        return false;
    }

    if (dec->len < dec->cap) {
        dec->buf[dec->len++] = byte;
    } else {
        dec->overflow = true;
    }
    return false;
}
