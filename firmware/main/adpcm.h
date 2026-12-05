// IMA-ADPCM decoder for MOOSE30 audio chunks (no ESP-IDF dependency).
#pragma once

#include <stddef.h>
#include <stdint.h>

typedef struct {
    int16_t predictor;
    uint8_t index;
} m30_adpcm_state_t;

int16_t m30_adpcm_decode_nibble(m30_adpcm_state_t *s, uint8_t nibble);

// Decodes one MOOSE30 audio chunk payload (header + data) into interleaved
// 16-bit stereo PCM. Returns the number of stereo frames written, or -1 if the
// header is invalid. out must hold 2 * (len - M30_AUDIO_HEADER_LEN) samples.
// rate_code receives the header's rate byte.
int m30_adpcm_decode_chunk(const uint8_t *payload, size_t len, int16_t *out, uint8_t *rate_code);
