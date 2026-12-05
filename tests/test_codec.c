// PC-side test of the firmware's frame codec and ADPCM decoder.
// Reads a byte stream on stdin (made by test_crosscheck.py), decodes every frame
// with the firmware code, and prints one line per frame. Audio frames are decoded
// to PCM and printed as a checksum plus the first/last samples.
#include <stdio.h>
#include <stdlib.h>

#include "../firmware/main/adpcm.h"
#include "../firmware/main/frame_codec.h"

static void on_frame(uint8_t type, const uint8_t *payload, size_t len, void *ctx)
{
    (void)ctx;
    if (type == M30_FRAME_AUDIO) {
        static int16_t pcm[2 * M30_MAX_PAYLOAD];
        uint8_t rate = 0;
        int frames = m30_adpcm_decode_chunk(payload, len, pcm, &rate);
        long long sum = 0;
        for (int i = 0; i < 2 * frames; i++) sum += pcm[i] * (long long)(i % 7 + 1);
        printf("audio frames=%d rate=%u sum=%lld first=%d,%d last=%d,%d\n", frames, rate, sum,
               pcm[0], pcm[1], pcm[2 * frames - 2], pcm[2 * frames - 1]);
    } else {
        unsigned long sum = 0;
        for (size_t i = 0; i < len; i++) sum = sum * 31 + payload[i];
        printf("frame type=%u len=%zu hash=%lu\n", type, len, sum);
    }
}

int main(void)
{
    static m30_decoder_t d;
    m30_decoder_init(&d, on_frame, NULL);
    uint8_t buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, stdin)) > 0) {
        m30_decoder_feed(&d, buf, n);
    }

    // Round trip through the firmware encoder too
    uint8_t payload[M30_MAX_PAYLOAD];
    for (int i = 0; i < M30_MAX_PAYLOAD; i++) payload[i] = (uint8_t)(i * 7 + 0x7D);
    static uint8_t enc[M30_MAX_ENCODED];
    size_t elen = m30_encode(M30_FRAME_NET, payload, sizeof payload, enc);
    m30_decoder_feed(&d, enc, elen);

    fprintf(stderr, "ok=%u crc_errors=%u resyncs=%u too_long=%u\n", d.stats.frames_ok,
            d.stats.crc_errors, d.stats.resyncs, d.stats.too_long);
    return 0;
}
