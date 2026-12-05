#include "audio_out.h"

#include <string.h>

#include "adpcm.h"
#include "driver/i2s_std.h"
#include "freertos/FreeRTOS.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"
#include "protocol.h"
#include "serial_link.h"
#include "status_led.h"

#define I2S_BCK_GPIO 19
#define I2S_WS_GPIO 22
#define I2S_DOUT_GPIO 23

#define BYTES_PER_FRAME 4                                  // 16-bit stereo
#define MS_BYTES(ms) (48 * BYTES_PER_FRAME * (ms))          // bytes for ms at 48 kHz
#define BUFFER_BYTES MS_BYTES(200)
#define PREBUFFER_BYTES MS_BYTES(60)                       // fill before (re)starting
#define DRIFT_HIGH_BYTES MS_BYTES(100)                     // above: drop one frame per chunk
#define DRIFT_LOW_BYTES MS_BYTES(30)                       // below: repeat one frame per chunk
#define WRITE_BYTES MS_BYTES(10)

static StreamBufferHandle_t s_pcm;
static i2s_chan_handle_t s_tx;
static volatile uint32_t s_rate = 48000;
static volatile uint32_t s_requested_rate = 48000;
static volatile bool s_playing;
static m30_audio_stats_t s_stats;

static void on_audio_chunk(const uint8_t *payload, size_t len)
{
    // +1 stereo frame of room for drift correction
    static int16_t pcm[2 * (M30_MAX_PAYLOAD + 1)];
    uint8_t rate_code = 0;
    int frames = m30_adpcm_decode_chunk(payload, len, pcm, &rate_code);
    if (frames < 0) {
        s_stats.bad_chunks++;
        return;
    }
    s_stats.chunks++;
    s_requested_rate = (rate_code == M30_AUDIO_RATE_44100) ? 44100 : 48000;

    // Clock drift: the Car Thing's audio clock and the ESP32's I2S clock never run
    // at exactly the same speed, so over minutes the buffer creeps full or empty.
    // Nudge it back one sample at a time (inaudible) instead of dropping a whole
    // chunk or running dry.
    size_t level = xStreamBufferBytesAvailable(s_pcm);
    if (s_playing && level > DRIFT_HIGH_BYTES && frames > 1) {
        frames--;
        s_stats.drift_drops++;
    } else if (s_playing && level < DRIFT_LOW_BYTES && frames > 0) {
        pcm[2 * frames] = pcm[2 * frames - 2];
        pcm[2 * frames + 1] = pcm[2 * frames - 1];
        frames++;
        s_stats.drift_repeats++;
    }

    size_t bytes = (size_t)frames * BYTES_PER_FRAME;
    if (xStreamBufferSpacesAvailable(s_pcm) < bytes) {
        s_stats.overflows++;
        return;
    }
    xStreamBufferSend(s_pcm, pcm, bytes, 0);
    status_note_audio();
}

static void set_rate(uint32_t rate)
{
    i2s_std_clk_config_t clk = I2S_STD_CLK_DEFAULT_CONFIG(rate);
    i2s_channel_disable(s_tx);
    i2s_channel_reconfig_std_clock(s_tx, &clk);
    i2s_channel_enable(s_tx);
    s_rate = rate;
}

static void i2s_task(void *arg)
{
    (void)arg;
    static uint8_t buf[WRITE_BYTES];
    for (;;) {
        if (s_requested_rate != s_rate) {
            s_playing = false;
            xStreamBufferReset(s_pcm);
            set_rate(s_requested_rate);
        }
        if (!s_playing) {
            if (xStreamBufferBytesAvailable(s_pcm) < PREBUFFER_BYTES) {
                vTaskDelay(pdMS_TO_TICKS(5));
                continue;  // the I2S driver plays silence meanwhile (auto_clear)
            }
            s_playing = true;
        }
        size_t n = xStreamBufferReceive(s_pcm, buf, sizeof buf, pdMS_TO_TICKS(30));
        if (n == 0) {
            s_stats.underruns++;
            s_playing = false;
            continue;
        }
        n -= n % BYTES_PER_FRAME;
        size_t written = 0;
        i2s_channel_write(s_tx, buf, n, &written, portMAX_DELAY);
    }
}

void audio_out_start(void)
{
    s_pcm = xStreamBufferCreate(BUFFER_BYTES, BYTES_PER_FRAME);

    i2s_chan_config_t chan = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    chan.auto_clear = true;
    chan.dma_desc_num = 6;
    chan.dma_frame_num = 240;
    ESP_ERROR_CHECK(i2s_new_channel(&chan, &s_tx, NULL));

    i2s_std_config_t std = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(48000),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED,  // PCM5102A makes its own clock from BCK
            .bclk = I2S_BCK_GPIO,
            .ws = I2S_WS_GPIO,
            .dout = I2S_DOUT_GPIO,
            .din = I2S_GPIO_UNUSED,
            .invert_flags = {.mclk_inv = false, .bclk_inv = false, .ws_inv = false},
        },
    };
    ESP_ERROR_CHECK(i2s_channel_init_std_mode(s_tx, &std));
    ESP_ERROR_CHECK(i2s_channel_enable(s_tx));

    serial_link_set_handler(M30_FRAME_AUDIO, on_audio_chunk);
    xTaskCreatePinnedToCore(i2s_task, "m30_i2s", 4096, NULL, 18, NULL, 1);
}

void audio_out_get_stats(m30_audio_stats_t *out)
{
    *out = s_stats;
}
