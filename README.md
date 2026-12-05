# MOOSE30

MOOSE30 turns an M5Stack Atom Lite into a single adapter for the Spotify Car Thing running the Nocturne Prelude CarPlay hack. It replaces the TP-Link Nano AC600 Wi-Fi stick and the USB-C OTG adapter with PD power, and adds a music-out aux jack.

| Folder | What it is |
| --- | --- |
| `firmware/` | ESP-IDF firmware for the Atom Lite |
| `tools/moose30_host.py` | Laptop test tool that speaks the MOOSE30 protocol (build-plan steps 2–6) |
| `tests/` | PC tests that check the firmware's framing and audio code against the Python tool |

The design and the Prelude fork plan are in the spec doc: *MOOSE30 Adapter — Firmware and Prelude Fork Spec*.

## Status

- **Tested on a PC** (`tests/`, also run by the GitHub workflow):
  - Framing and ADPCM: the firmware's C code cross-checked against the Python tool, bit for bit, including escape-heavy frames, a corrupted frame, boot noise, a truncated frame, and audio at 44.1 and 48 kHz.
  - Fuzz: 200,000 frames, 1 in 20 sent through a damaging line (dropped, inserted and flipped bytes), under AddressSanitizer and UBSan. No crash, no corrupted frame delivered, no clean frame lost.
  - Audio clock drift: the firmware's buffer rules simulated with the two clocks up to 600 ppm apart and 25 ms of delivery jitter. No overflow or underrun.
  - Laptop tool end to end against a simulated adapter on a virtual serial port, including the adapter's boot delay and a lossy line.
- **Not yet built with ESP-IDF or run on hardware.** Push the repo to GitHub and the workflow in `.github/workflows/build.yml` builds it with ESP-IDF v5.3. The ESP-IDF parts (UART, Wi-Fi bridge, I2S, LED) have only been syntax-checked here.

## Hardware

| Part | Notes |
| --- | --- |
| M5Stack Atom Lite | ESP32-PICO-D4, FTDI USB-serial, serial max 1.5 Mbaud |
| PCM5102A I2S DAC board | Music out to 3.5 mm aux |
| SS34 Schottky diode | In series on the car 5V feed |
| Car 5V supply, 2 A+ | Powers the Atom Lite and the Car Thing |

**Wiring**

| From | To |
| --- | --- |
| Car 5V → SS34 (anode to supply) | Atom Lite USB-C VBUS line (D5's input side, or the connector's VBUS pad) |
| Car GND | Atom Lite GND |
| Atom Lite USB-C | Car Thing USB-C (standard C-to-C cable) |
| G19 | PCM5102A BCK |
| G22 | PCM5102A LRCK |
| G23 | PCM5102A DIN |
| 5V / G on the header | PCM5102A VIN / GND |

Do not feed car power into the header 5V pin: diode D5 stops it reaching the USB-C, so the Car Thing would get nothing.

**PCM5102A board jumpers** (most purple boards have solder pads on the back): SCK to GND (the chip makes its own clock from BCK; there is no MCLK), FMT low (I2S), FLT low, DEMP low, and XSMT high. If XSMT is left low the DAC stays muted and you get silence.

For bench work, plug the Atom Lite into your laptop with USB-C as normal; no harness needed.

## Build and flash

Use ESP-IDF v5.3. The Wi-Fi bridge uses ESP-IDF's internal frame hooks (`esp_wifi_internal_reg_rxcb`, `esp_wifi_internal_tx`, the same ones its own `eth2ap` example uses), which can change between versions, so stay on v5.3 unless you re-test.

```
cd firmware
idf.py set-target esp32
idf.py menuconfig        # MOOSE30 menu: SSID, passphrase, channel, baud, LED brightness
idf.py build
idf.py -p <PORT> flash   # e.g. /dev/ttyUSB0 or COM5
```

The first build downloads the `espressif/led_strip` component.

**No serial monitor:** the USB-C serial port *is* the MOOSE30 link, so all logging is turned off (`sdkconfig.defaults`). `idf.py monitor` shows nothing useful. Use `tools/moose30_host.py stats` instead.

## Status LED

| Colour | Meaning |
| --- | --- |
| White | Booting |
| Blue | Hotspot up, Car Thing not linked |
| Yellow | Car Thing linked, no phone on the hotspot |
| Green | Car Thing linked and a phone joined |
| Magenta | Music playing |
| Red | Wi-Fi failed to start |

## Name the FTDI chip "MOOSE30" (one time)

The Prelude fork recognises MOOSE30 by its USB product name before the handshake.

- **Windows:** FTDI's FT_PROG → scan → USB String Descriptors → Product Description = `MOOSE30` → Program.
- **Linux:** libftdi's `ftdi_eeprom` with `product="MOOSE30"` in its config file, then `ftdi_eeprom --flash-eeprom <config>`.

First confirm the FTDI chip model on your board allows it (FT231X and FT232R do). If it doesn't, the fork falls back to detecting the FTDI chip plus the HELLO handshake.

## Testing with the laptop tool

```
pip install -r tools/requirements.txt
python3 tools/moose30_host.py --port <PORT> <command>
```

| Step | Command | Pass when |
| --- | --- | --- |
| 2. Serial link | `bench --seconds 30` | 0 lost, 0 corrupted. If not, lower the baud in menuconfig and with `--baud` |
| 3. Handshake | `hello` | Prints MOOSE30, SSID, passphrase, channel, MAC |
| 4. Audio | `play song.wav` (16-bit, 44.1 or 48 kHz) | Clean music from the aux jack; `audio_underruns` stays near 0 |
| 5. Wi-Fi bridge | `sudo ... bridge`, then run dnsmasq as printed | Phone joins the hotspot and gets a 10.47.0.x address |
| 6. Together | `sudo ... bridge --play song.wav` | No skips while the phone is connected; `audio_underruns` stays near 0 |

**DTR and RTS:** these two serial lines drive the Atom Lite's auto-reset circuit, and the ESP32 resets when they differ. The tool leaves both asserted, as the OS sets them on open. The Prelude fork must do the same; changing them one at a time resets the adapter.

## Protocol

One frame format both ways: `0x7E` start byte, then the escaped body `type | length (2, LE) | payload | CRC-16/CCITT-FALSE (2, LE)`. `0x7E` and `0x7D` inside the body are sent as `0x7D, byte ^ 0x20`.

| Type | Payload |
| --- | --- |
| `0x01` network | One raw Ethernet frame |
| `0x02` audio | IMA-ADPCM chunk: 8-byte header (codec, rate, left/right predictor and index), then one byte per stereo frame (low nibble left, high nibble right). 10 ms per chunk |
| `0x03` control | First byte is the command: HELLO `0x01`, IDENT `0x02`, LINK_STATE `0x03`, ECHO `0x10/0x11`, STATS `0x12/0x13` |
| `0x04` heartbeat | Empty, every 500 ms each way. Three missed → link down |

IDENT body (text lines): `MOOSE30`, `proto=1`, `fw=0.1.0`, `ssid=…`, `passphrase=…`, `channel=…`, `mac=…`. The Prelude fork gives its virtual `wlan0` that MAC, so frames it sends look like they come from the hotspot itself.

`firmware/main/protocol.h` is the source of truth; keep `tools/moose30_host.py` in step with it.

## Running the PC tests

```
gcc -std=c11 -Wall -Wextra -O2 -o tests/test_codec tests/test_codec.c firmware/main/frame_codec.c firmware/main/adpcm.c
python3 tests/test_crosscheck.py
gcc -std=c11 -O1 -g -fsanitize=address,undefined -o tests/fuzz_codec tests/fuzz_codec.c firmware/main/frame_codec.c firmware/main/adpcm.c && ./tests/fuzz_codec
python3 tests/sim_device.py
python3 tests/sim_audio_drift.py 20
```

## Known limits

- CRC-16 lets roughly 1 in 65,000 corrupted frames through. Network frames are still protected by their own IP/TCP checksums; for audio it would be one short click.
- Wi-Fi traffic above about 1.2 Mbps queues, then drops at the adapter (48 frames of queue). TCP backs off on its own.
- The adapter only reports `LINK_STATE` when a phone joins or leaves; the Prelude fork should not rely on it for anything else.
