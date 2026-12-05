#include "frame_codec.h"

#include <string.h>

uint16_t m30_crc16(const uint8_t *data, size_t len, uint16_t crc)
{
    // CRC-16/CCITT-FALSE: poly 0x1021, init 0xFFFF (pass 0xFFFF for a fresh CRC)
    for (size_t i = 0; i < len; i++) {
        crc ^= (uint16_t)data[i] << 8;
        for (int b = 0; b < 8; b++) {
            crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021) : (uint16_t)(crc << 1);
        }
    }
    return crc;
}

static size_t put_escaped(uint8_t *out, size_t pos, uint8_t byte)
{
    if (byte == M30_START || byte == M30_ESC) {
        out[pos++] = M30_ESC;
        out[pos++] = byte ^ M30_ESC_XOR;
    } else {
        out[pos++] = byte;
    }
    return pos;
}

size_t m30_encode(uint8_t type, const uint8_t *payload, size_t len, uint8_t *out)
{
    if (len > M30_MAX_PAYLOAD) {
        return 0;
    }
    uint8_t header[3] = {type, (uint8_t)(len & 0xFF), (uint8_t)(len >> 8)};
    uint16_t crc = m30_crc16(header, sizeof header, 0xFFFF);
    crc = m30_crc16(payload, len, crc);

    size_t pos = 0;
    out[pos++] = M30_START;
    for (size_t i = 0; i < sizeof header; i++) {
        pos = put_escaped(out, pos, header[i]);
    }
    for (size_t i = 0; i < len; i++) {
        pos = put_escaped(out, pos, payload[i]);
    }
    pos = put_escaped(out, pos, (uint8_t)(crc & 0xFF));
    pos = put_escaped(out, pos, (uint8_t)(crc >> 8));
    return pos;
}

void m30_decoder_init(m30_decoder_t *d, m30_frame_cb_t cb, void *ctx)
{
    memset(d, 0, sizeof *d);
    d->cb = cb;
    d->ctx = ctx;
}

static void start_frame(m30_decoder_t *d)
{
    d->in_frame = true;
    d->escape = false;
    d->have = 0;
    d->need = 0;
}

static void finish_frame(m30_decoder_t *d)
{
    size_t len = d->need - 5;
    uint16_t want = m30_crc16(d->body, 3 + len, 0xFFFF);
    uint16_t got = (uint16_t)d->body[3 + len] | ((uint16_t)d->body[4 + len] << 8);
    if (want == got) {
        d->stats.frames_ok++;
        if (d->cb) {
            d->cb(d->body[0], &d->body[3], len, d->ctx);
        }
    } else {
        d->stats.crc_errors++;
    }
    d->in_frame = false;
}

void m30_decoder_feed(m30_decoder_t *d, const uint8_t *data, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        uint8_t byte = data[i];

        if (byte == M30_START) {
            if (d->in_frame && d->have > 0) {
                d->stats.resyncs++;
            }
            start_frame(d);
            continue;
        }
        if (!d->in_frame) {
            continue;  // noise between frames (for example the ROM boot banner)
        }
        if (byte == M30_ESC) {
            d->escape = true;
            continue;
        }
        if (d->escape) {
            byte ^= M30_ESC_XOR;
            d->escape = false;
        }

        d->body[d->have++] = byte;

        if (d->have == 3) {
            size_t plen = (size_t)d->body[1] | ((size_t)d->body[2] << 8);
            if (plen > M30_MAX_PAYLOAD) {
                d->stats.too_long++;
                d->in_frame = false;
                continue;
            }
            d->need = 3 + plen + 2;
        }
        if (d->need != 0 && d->have == d->need) {
            finish_frame(d);
        }
    }
}
