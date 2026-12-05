// Fuzz test for the firmware frame codec and ADPCM decoder.
// Sends many random frames through a "bad cable" that drops, flips and inserts
// bytes, then checks:
//   1. the decoder never crashes or reads out of bounds (run with -fsanitize)
//   2. every frame it delivers is exactly one that was sent (no corrupt frame gets through)
//   3. it recovers: frames sent after damage still arrive
// Also feeds random bytes straight into the ADPCM chunk decoder.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../firmware/main/adpcm.h"
#include "../firmware/main/frame_codec.h"

#define FRAMES 200000

static uint64_t rng_state = 0x30303030u;
static uint32_t rnd(void)
{
    rng_state ^= rng_state << 13;
    rng_state ^= rng_state >> 7;
    rng_state ^= rng_state << 17;
    return (uint32_t)rng_state;
}

// Each payload starts with its 4-byte sequence number; the rest is derived from it,
// so a delivered frame can be checked against what was sent without storing it.
static void make_payload(uint32_t seq, uint8_t *p, size_t len)
{
    uint64_t s = seq * 2654435761u + 1;
    for (size_t i = 0; i < len; i++) {
        s = s * 6364136223846793005ull + 1442695040888963407ull;
        p[i] = (uint8_t)(s >> 56);
    }
    if (len >= 4) memcpy(p, &seq, 4);
}

static size_t len_for(uint32_t seq)
{
    // mix of tiny, typical and maximum frames, with plenty of 0x7E/0x7D bytes
    switch (seq % 5) {
    case 0: return 4;
    case 1: return 64;
    case 2: return 1514;
    case 3: return M30_MAX_PAYLOAD;
    default: return 4 + seq % 900;
    }
}

static uint32_t delivered, bad_delivered, last_seq_seen;
static uint8_t seen_after_damage;

static void on_frame(uint8_t type, const uint8_t *payload, size_t len, void *ctx)
{
    (void)ctx;
    static uint8_t want[M30_MAX_PAYLOAD];
    uint32_t seq;
    if (type != M30_FRAME_NET || len < 4) {
        bad_delivered++;
        return;
    }
    memcpy(&seq, payload, 4);
    if (seq >= FRAMES || len != len_for(seq)) {
        bad_delivered++;
        return;
    }
    make_payload(seq, want, len);
    if (memcmp(want, payload, len) != 0) {
        bad_delivered++;
        return;
    }
    delivered++;
    last_seq_seen = seq;
    seen_after_damage = 1;
}

int main(void)
{
    static m30_decoder_t d;
    static uint8_t payload[M30_MAX_PAYLOAD];
    static uint8_t enc[M30_MAX_ENCODED];
    static uint8_t wire[M30_MAX_ENCODED * 2];
    m30_decoder_init(&d, on_frame, NULL);

    uint32_t damaged = 0, clean = 0, clean_lost = 0;
    for (uint32_t seq = 0; seq < FRAMES; seq++) {
        size_t len = len_for(seq);
        make_payload(seq, payload, len);
        size_t n = m30_encode(M30_FRAME_NET, payload, len, enc);

        // 1 in 20 frames goes through a damaging cable
        size_t w = 0;
        int damage = (rnd() % 20) == 0;
        for (size_t i = 0; i < n; i++) {
            if (damage) {
                uint32_t r = rnd() % 1000;
                if (r < 3) continue;                           // drop a byte
                if (r < 6) { wire[w++] = (uint8_t)rnd(); }     // insert a byte
                if (r < 9) { wire[w++] = enc[i] ^ (uint8_t)(1u << (rnd() % 8)); continue; }  // flip a bit
            }
            wire[w++] = enc[i];
        }
        // feed in random-sized pieces, like UART reads
        size_t pos = 0;
        while (pos < w) {
            size_t piece = 1 + rnd() % 300;
            if (piece > w - pos) piece = w - pos;
            uint32_t before = delivered;
            m30_decoder_feed(&d, wire + pos, piece);
            (void)before;
            pos += piece;
        }
        if (damage) {
            damaged++;
        } else {
            clean++;
            if (last_seq_seen != seq) clean_lost++;
        }
    }

    // ADPCM decoder on random garbage: must never crash or write out of bounds
    static int16_t pcm[2 * M30_MAX_PAYLOAD];
    for (int i = 0; i < 20000; i++) {
        size_t len = rnd() % (M30_MAX_PAYLOAD + 1);
        for (size_t j = 0; j < len; j++) payload[j] = (uint8_t)rnd();
        if (len > 0 && (rnd() & 1)) payload[0] = M30_AUDIO_CODEC_IMA_STEREO;
        uint8_t rate;
        (void)m30_adpcm_decode_chunk(payload, len, pcm, &rate);
    }

    printf("sent %u frames: %u clean, %u damaged\n", FRAMES, clean, damaged);
    printf("delivered %u correct frames, %u corrupt frames delivered\n", delivered, bad_delivered);
    printf("clean frames lost: %u\n", clean_lost);
    printf("decoder: ok=%u crc_errors=%u resyncs=%u too_long=%u\n", d.stats.frames_ok,
           d.stats.crc_errors, d.stats.resyncs, d.stats.too_long);

    int pass = bad_delivered == 0 && clean_lost == 0;
    printf("%s\n", pass ? "PASS" : "FAIL");
    return pass ? 0 : 1;
}
