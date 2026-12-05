// MOOSE30 serial link protocol, shared with the Prelude fork's moose30 crate.
// Keep this file and tools/moose30_host.py in step.
#pragma once

#include <stdint.h>

#define M30_PROTO_VERSION 1
#define M30_FW_VERSION "0.1.0"

// Framing: 0x7E start byte, then the escaped body:
//   type (1) | length (2, little-endian) | payload (length) | CRC-16 (2, little-endian)
// CRC-16/CCITT-FALSE over type, length and payload.
// Inside the body, 0x7E and 0x7D are sent as 0x7D followed by (byte ^ 0x20).
#define M30_START 0x7E
#define M30_ESC 0x7D
#define M30_ESC_XOR 0x20
#define M30_MAX_PAYLOAD 1600

// Frame types
#define M30_FRAME_NET 0x01        // one raw Ethernet frame, either direction
#define M30_FRAME_AUDIO 0x02      // Car Thing -> MOOSE30: one IMA-ADPCM audio chunk
#define M30_FRAME_CTRL 0x03       // control message: first payload byte is the command
#define M30_FRAME_HEARTBEAT 0x04  // empty payload, both directions every 500 ms

// Control commands (first byte of a CTRL payload)
#define M30_CMD_HELLO 0x01        // Car Thing -> MOOSE30, no body
#define M30_CMD_IDENT 0x02        // MOOSE30 -> Car Thing, body = key=value lines (see moose_id.c)
#define M30_CMD_LINK_STATE 0x03   // MOOSE30 -> Car Thing, body = u8 station count
#define M30_CMD_ECHO_REQ 0x10     // either direction, body echoed back in ECHO_REPLY
#define M30_CMD_ECHO_REPLY 0x11
#define M30_CMD_STATS_REQ 0x12    // Car Thing -> MOOSE30
#define M30_CMD_STATS_REPLY 0x13  // body = key=value lines

// Audio chunk payload (M30_FRAME_AUDIO):
//   codec (1)       1 = IMA-ADPCM, stereo, 4 bits per sample
//   rate (1)        0 = 48000 Hz, 1 = 44100 Hz
//   pred_l (2, LE, signed) | index_l (1)
//   pred_r (2, LE, signed) | index_r (1)
//   data            one byte per stereo frame: low nibble = left, high nibble = right
// pred/index are the encoder state BEFORE the first sample of this chunk, so every
// chunk decodes on its own and a lost chunk costs only its own 10 ms.
#define M30_AUDIO_HEADER_LEN 8
#define M30_AUDIO_CODEC_IMA_STEREO 1
#define M30_AUDIO_RATE_48000 0
#define M30_AUDIO_RATE_44100 1
