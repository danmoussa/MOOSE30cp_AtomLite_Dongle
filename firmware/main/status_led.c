#include "status_led.h"

#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "led_strip.h"
#include "sdkconfig.h"

#define LED_GPIO 27
#define AUDIO_ACTIVE_US (500 * 1000)

static volatile bool s_ap_up;
static volatile int s_stations;
static volatile bool s_linked;
static volatile bool s_error;
static volatile int64_t s_last_audio_us;

void status_set_ap_up(bool up) { s_ap_up = up; }
void status_set_stations(int count) { s_stations = count; }
void status_set_linked(bool linked) { s_linked = linked; }
void status_note_audio(void) { s_last_audio_us = esp_timer_get_time(); }
void status_set_error(bool error) { s_error = error; }

static void scale(uint8_t *r, uint8_t *g, uint8_t *b)
{
    const uint32_t k = CONFIG_MOOSE30_LED_BRIGHTNESS;
    *r = (uint8_t)((*r * k) / 255);
    *g = (uint8_t)((*g * k) / 255);
    *b = (uint8_t)((*b * k) / 255);
}

static void led_task(void *arg)
{
    led_strip_handle_t strip = (led_strip_handle_t)arg;
    for (;;) {
        uint8_t r, g, b;
        bool audio = (esp_timer_get_time() - s_last_audio_us) < AUDIO_ACTIVE_US;

        if (s_error) {
            r = 255; g = 0; b = 0;
        } else if (s_linked && audio) {
            r = 255; g = 0; b = 255;
        } else if (s_linked && s_stations > 0) {
            r = 0; g = 255; b = 0;
        } else if (s_linked) {
            r = 255; g = 180; b = 0;
        } else if (s_ap_up) {
            r = 0; g = 0; b = 255;
        } else {
            r = 255; g = 255; b = 255;
        }
        scale(&r, &g, &b);
        led_strip_set_pixel(strip, 0, r, g, b);
        led_strip_refresh(strip);
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

void status_led_start(void)
{
    led_strip_config_t strip_config = {
        .strip_gpio_num = LED_GPIO,
        .max_leds = 1,
        .led_pixel_format = LED_PIXEL_FORMAT_GRB,
        .led_model = LED_MODEL_SK6812,
        .flags.invert_out = false,
    };
    led_strip_rmt_config_t rmt_config = {
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = 10 * 1000 * 1000,
        .flags.with_dma = false,
    };
    led_strip_handle_t strip = NULL;
    if (led_strip_new_rmt_device(&strip_config, &rmt_config, &strip) != ESP_OK) {
        return;  // no LED is not worth stopping the adapter for
    }
    xTaskCreatePinnedToCore(led_task, "m30_led", 2560, strip, 1, NULL, 0);
}
