// The MOOSE30 serial link to the Car Thing over UART0 -> FTDI -> USB-C.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef void (*m30_rx_handler_t)(const uint8_t *payload, size_t len);

typedef struct {
    uint32_t rx_frames;
    uint32_t rx_crc_errors;
    uint32_t rx_resyncs;
    uint32_t rx_too_long;
    uint32_t tx_frames;
    uint32_t tx_drops;
} m30_link_stats_t;

// Handlers can be registered before or after serial_link_start().
void serial_link_set_handler(uint8_t frame_type, m30_rx_handler_t handler);
void serial_link_start(void);

// Queues one frame (payload is copied). High-priority frames (control, heartbeat)
// always leave before queued network frames. Returns false if the frame was dropped.
bool serial_link_send(uint8_t frame_type, const uint8_t *payload, size_t len, bool high_priority);

void serial_link_get_stats(m30_link_stats_t *out);
