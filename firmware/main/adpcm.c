#include "adpcm.h"

#include "protocol.h"

static const int16_t step_table[89] = {
    7,     8,     9,     10,    11,    12,    13,    14,    16,    17,    19,    21,    23,
    25,    28,    31,    34,    37,    41,    45,    50,    55,    60,    66,    73,    80,
    88,    97,    107,   118,   130,   143,   157,   173,   190,   209,   230,   253,   279,
    307,   337,   371,   408,   449,   494,   544,   598,   658,   724,   796,   876,   963,
    1060,  1166,  1282,  1411,  1552,  1707,  1878,  2066,  2272,  2499,  2749,  3024,  3327,
    3660,  4026,  4428,  4871,  5358,  5894,  6484,  7132,  7845,  8630,  9493,  10442, 11487,
    12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767,
};

static const int8_t index_table[16] = {-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8};

int16_t m30_adpcm_decode_nibble(m30_adpcm_state_t *s, uint8_t nibble)
{
    int step = step_table[s->index];
    int diff = step >> 3;
    if (nibble & 1) diff += step >> 2;
    if (nibble & 2) diff += step >> 1;
    if (nibble & 4) diff += step;

    int pred = s->predictor;
    pred = (nibble & 8) ? pred - diff : pred + diff;
    if (pred > 32767) pred = 32767;
    if (pred < -32768) pred = -32768;
    s->predictor = (int16_t)pred;

    int index = (int)s->index + index_table[nibble & 0x0F];
    if (index < 0) index = 0;
    if (index > 88) index = 88;
    s->index = (uint8_t)index;

    return s->predictor;
}

int m30_adpcm_decode_chunk(const uint8_t *payload, size_t len, int16_t *out, uint8_t *rate_code)
{
    if (len < M30_AUDIO_HEADER_LEN || payload[0] != M30_AUDIO_CODEC_IMA_STEREO) {
        return -1;
    }
    if (payload[4] > 88 || payload[7] > 88) {
        return -1;
    }
    *rate_code = payload[1];

    m30_adpcm_state_t left = {
        .predictor = (int16_t)((uint16_t)payload[2] | ((uint16_t)payload[3] << 8)),
        .index = payload[4],
    };
    m30_adpcm_state_t right = {
        .predictor = (int16_t)((uint16_t)payload[5] | ((uint16_t)payload[6] << 8)),
        .index = payload[7],
    };

    size_t frames = len - M30_AUDIO_HEADER_LEN;
    const uint8_t *data = payload + M30_AUDIO_HEADER_LEN;
    for (size_t i = 0; i < frames; i++) {
        out[2 * i] = m30_adpcm_decode_nibble(&left, data[i] & 0x0F);
        out[2 * i + 1] = m30_adpcm_decode_nibble(&right, data[i] >> 4);
    }
    return (int)frames;
}
