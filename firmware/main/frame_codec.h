// Frame encode/decode with no ESP-IDF dependency, so it can be unit tested on a PC.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "protocol.h"

// Worst case: start byte + every body byte escaped.
#define M30_MAX_ENCODED (1 + 2 * (1 + 2 + M30_MAX_PAYLOAD + 2))

uint16_t m30_crc16(const uint8_t *data, size_t len, uint16_t crc);

// Encodes one frame into out (at least M30_MAX_ENCODED bytes). Returns bytes written,
// or 0 if len is larger than M30_MAX_PAYLOAD.
size_t m30_encode(uint8_t type, const uint8_t *payload, size_t len, uint8_t *out);

typedef struct {
    uint32_t frames_ok;
    uint32_t crc_errors;
    uint32_t resyncs;     // a start byte arrived in the middle of a frame
    uint32_t too_long;    // length field above M30_MAX_PAYLOAD
} m30_decoder_stats_t;

typedef void (*m30_frame_cb_t)(uint8_t type, const uint8_t *payload, size_t len, void *ctx);

typedef struct {
    bool in_frame;
    bool escape;
    size_t have;          // body bytes collected so far
    size_t need;          // total body bytes for this frame, 0 until the header is in
    uint8_t body[1 + 2 + M30_MAX_PAYLOAD + 2];
    m30_frame_cb_t cb;
    void *ctx;
    m30_decoder_stats_t stats;
} m30_decoder_t;

void m30_decoder_init(m30_decoder_t *d, m30_frame_cb_t cb, void *ctx);

// Feed raw bytes as they arrive; cb runs once per valid frame.
void m30_decoder_feed(m30_decoder_t *d, const uint8_t *data, size_t len);
