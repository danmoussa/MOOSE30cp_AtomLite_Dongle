// Music out: IMA-ADPCM chunks from the Car Thing -> PCM -> I2S -> PCM5102A -> aux jack.
#pragma once

#include <stdint.h>

void audio_out_start(void);

typedef struct {
    uint32_t chunks;
    uint32_t bad_chunks;
    uint32_t overflows;   // chunk arrived with the buffer full and was dropped
    uint32_t underruns;   // buffer ran dry while playing
    uint32_t drift_drops;    // one sample frame dropped to correct clock drift
    uint32_t drift_repeats;  // one sample frame repeated to correct clock drift
} m30_audio_stats_t;

void audio_out_get_stats(m30_audio_stats_t *out);
