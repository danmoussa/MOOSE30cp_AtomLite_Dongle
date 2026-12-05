#include "serial_link.h"

#include <stdlib.h>
#include <string.h>

#include "driver/uart.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "frame_codec.h"
#include "sdkconfig.h"

#define LINK_UART UART_NUM_0
#define LINK_TX_PIN 1   // to the FTDI chip on the Atom Lite
#define LINK_RX_PIN 3
#define UART_RX_BUF 16384
#define UART_TX_BUF 16384
#define HI_QUEUE_DEPTH 32
#define NET_QUEUE_DEPTH 48
#define MAX_HANDLERS 8

typedef struct {
    uint8_t type;
    uint16_t len;
    uint8_t data[];
} out_frame_t;

static QueueHandle_t s_hi_queue;
static QueueHandle_t s_net_queue;
static SemaphoreHandle_t s_tx_ready;  // counts frames waiting in either queue
static m30_rx_handler_t s_handlers[MAX_HANDLERS];
static m30_decoder_t s_decoder;
static uint8_t s_tx_buf[M30_MAX_ENCODED];
static volatile uint32_t s_tx_frames;
static volatile uint32_t s_tx_drops;

void serial_link_set_handler(uint8_t frame_type, m30_rx_handler_t handler)
{
    if (frame_type < MAX_HANDLERS) {
        s_handlers[frame_type] = handler;
    }
}

bool serial_link_send(uint8_t frame_type, const uint8_t *payload, size_t len, bool high_priority)
{
    // s_tx_ready is created last in serial_link_start(), so once it is set both
    // queues exist. Anything sent before then is dropped, never dereferenced.
    if (len > M30_MAX_PAYLOAD || s_tx_ready == NULL) {
        s_tx_drops++;
        return false;
    }
    out_frame_t *f = malloc(sizeof(out_frame_t) + len);
    if (f == NULL) {
        s_tx_drops++;
        return false;
    }
    f->type = frame_type;
    f->len = (uint16_t)len;
    if (len) {
        memcpy(f->data, payload, len);
    }
    QueueHandle_t q = high_priority ? s_hi_queue : s_net_queue;
    if (xQueueSend(q, &f, 0) != pdTRUE) {
        free(f);
        s_tx_drops++;
        return false;
    }
    xSemaphoreGive(s_tx_ready);
    return true;
}

static void tx_task(void *arg)
{
    (void)arg;
    for (;;) {
        xSemaphoreTake(s_tx_ready, portMAX_DELAY);
        out_frame_t *f = NULL;
        if (xQueueReceive(s_hi_queue, &f, 0) != pdTRUE) {
            xQueueReceive(s_net_queue, &f, 0);
        }
        if (f == NULL) {
            continue;
        }
        size_t n = m30_encode(f->type, f->data, f->len, s_tx_buf);
        if (n) {
            uart_write_bytes(LINK_UART, s_tx_buf, n);
            s_tx_frames++;
        }
        free(f);
    }
}

static void on_frame(uint8_t type, const uint8_t *payload, size_t len, void *ctx)
{
    (void)ctx;
    if (type < MAX_HANDLERS && s_handlers[type]) {
        s_handlers[type](payload, len);
    }
}

static void rx_task(void *arg)
{
    (void)arg;
    static uint8_t buf[1024];
    for (;;) {
        int n = uart_read_bytes(LINK_UART, buf, sizeof buf, pdMS_TO_TICKS(2));
        if (n > 0) {
            m30_decoder_feed(&s_decoder, buf, (size_t)n);
        }
    }
}

void serial_link_start(void)
{
    s_hi_queue = xQueueCreate(HI_QUEUE_DEPTH, sizeof(out_frame_t *));
    s_net_queue = xQueueCreate(NET_QUEUE_DEPTH, sizeof(out_frame_t *));
    m30_decoder_init(&s_decoder, on_frame, NULL);
    s_tx_ready = xSemaphoreCreateCounting(HI_QUEUE_DEPTH + NET_QUEUE_DEPTH, 0);

    const uart_config_t cfg = {
        .baud_rate = CONFIG_MOOSE30_UART_BAUD,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    ESP_ERROR_CHECK(uart_driver_install(LINK_UART, UART_RX_BUF, UART_TX_BUF, 0, NULL, 0));
    ESP_ERROR_CHECK(uart_param_config(LINK_UART, &cfg));
    ESP_ERROR_CHECK(uart_set_pin(LINK_UART, LINK_TX_PIN, LINK_RX_PIN, UART_PIN_NO_CHANGE,
                                 UART_PIN_NO_CHANGE));

    // RX and TX on core 1, away from the Wi-Fi stack on core 0
    xTaskCreatePinnedToCore(rx_task, "m30_rx", 4096, NULL, 20, NULL, 1);
    xTaskCreatePinnedToCore(tx_task, "m30_tx", 4096, NULL, 19, NULL, 1);
}

void serial_link_get_stats(m30_link_stats_t *out)
{
    out->rx_frames = s_decoder.stats.frames_ok;
    out->rx_crc_errors = s_decoder.stats.crc_errors;
    out->rx_resyncs = s_decoder.stats.resyncs;
    out->rx_too_long = s_decoder.stats.too_long;
    out->tx_frames = s_tx_frames;
    out->tx_drops = s_tx_drops;
}
