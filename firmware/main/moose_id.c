#include "moose_id.h"

#include <stdio.h>
#include <string.h>

#include "audio_out.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "protocol.h"
#include "sdkconfig.h"
#include "serial_link.h"
#include "status_led.h"
#include "wifi_ap.h"

#define HEARTBEAT_MS 500
#define LINK_TIMEOUT_US (3 * HEARTBEAT_MS * 1000)

static volatile bool s_linked;
static volatile int64_t s_last_rx_us;

bool moose_id_linked(void)
{
    return s_linked;
}

static void mark_alive(void)
{
    s_last_rx_us = esp_timer_get_time();
    if (!s_linked) {
        s_linked = true;
        status_set_linked(true);
    }
}

static void send_ident(void)
{
    static char msg[256];
    uint8_t mac[6];
    wifi_ap_get_mac(mac);
    msg[0] = (char)M30_CMD_IDENT;
    int n = snprintf(msg + 1, sizeof msg - 1,
                     "MOOSE30\n"
                     "proto=%d\n"
                     "fw=%s\n"
                     "ssid=%s\n"
                     "passphrase=%s\n"
                     "channel=%d\n"
                     "mac=%02x:%02x:%02x:%02x:%02x:%02x\n",
                     M30_PROTO_VERSION, M30_FW_VERSION, CONFIG_MOOSE30_SSID,
                     CONFIG_MOOSE30_PASSPHRASE, CONFIG_MOOSE30_CHANNEL, mac[0], mac[1], mac[2],
                     mac[3], mac[4], mac[5]);
    if (n > 0) {
        serial_link_send(M30_FRAME_CTRL, (const uint8_t *)msg, (size_t)n + 1, true);
    }
}

static void send_stats(void)
{
    static char msg[384];
    m30_link_stats_t link;
    m30_audio_stats_t audio;
    serial_link_get_stats(&link);
    audio_out_get_stats(&audio);
    msg[0] = (char)M30_CMD_STATS_REPLY;
    int n = snprintf(msg + 1, sizeof msg - 1,
                     "rx_frames=%lu\nrx_crc_errors=%lu\nrx_resyncs=%lu\nrx_too_long=%lu\n"
                     "tx_frames=%lu\ntx_drops=%lu\n"
                     "audio_chunks=%lu\naudio_bad=%lu\naudio_overflows=%lu\naudio_underruns=%lu\n"
                     "audio_drift_drops=%lu\naudio_drift_repeats=%lu\n"
                     "stations=%d\nuptime_s=%lu\n",
                     (unsigned long)link.rx_frames, (unsigned long)link.rx_crc_errors,
                     (unsigned long)link.rx_resyncs, (unsigned long)link.rx_too_long,
                     (unsigned long)link.tx_frames, (unsigned long)link.tx_drops,
                     (unsigned long)audio.chunks, (unsigned long)audio.bad_chunks,
                     (unsigned long)audio.overflows, (unsigned long)audio.underruns,
                     (unsigned long)audio.drift_drops, (unsigned long)audio.drift_repeats,
                     wifi_ap_station_count(), (unsigned long)(esp_timer_get_time() / 1000000));
    if (n > 0) {
        serial_link_send(M30_FRAME_CTRL, (const uint8_t *)msg, (size_t)n + 1, true);
    }
}

static void on_ctrl(const uint8_t *payload, size_t len)
{
    if (len == 0) {
        return;
    }
    switch (payload[0]) {
    case M30_CMD_HELLO:
        mark_alive();
        send_ident();
        break;
    case M30_CMD_ECHO_REQ: {
        // Echo the body back for the link bench test
        static uint8_t reply[M30_MAX_PAYLOAD];
        size_t n = len <= M30_MAX_PAYLOAD ? len : M30_MAX_PAYLOAD;
        memcpy(reply, payload, n);
        reply[0] = M30_CMD_ECHO_REPLY;
        serial_link_send(M30_FRAME_CTRL, reply, n, true);
        break;
    }
    case M30_CMD_STATS_REQ:
        send_stats();
        break;
    default:
        break;
    }
}

static void on_heartbeat(const uint8_t *payload, size_t len)
{
    (void)payload;
    (void)len;
    mark_alive();
}

static void heartbeat_task(void *arg)
{
    (void)arg;
    for (;;) {
        serial_link_send(M30_FRAME_HEARTBEAT, NULL, 0, true);
        if (s_linked && (esp_timer_get_time() - s_last_rx_us) > LINK_TIMEOUT_US) {
            s_linked = false;
            status_set_linked(false);
        }
        vTaskDelay(pdMS_TO_TICKS(HEARTBEAT_MS));
    }
}

void moose_id_start(void)
{
    serial_link_set_handler(M30_FRAME_CTRL, on_ctrl);
    serial_link_set_handler(M30_FRAME_HEARTBEAT, on_heartbeat);
    xTaskCreatePinnedToCore(heartbeat_task, "m30_hb", 3072, NULL, 5, NULL, 0);
}
