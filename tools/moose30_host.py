#!/usr/bin/env python3
"""MOOSE30 laptop test tool.

Talks to a MOOSE30 (Atom Lite) over its USB-C serial port, the same way the
Prelude fork will on the Car Thing. Covers build-plan steps 2-6:

  hello   send HELLO, print the IDENT reply (hotspot SSID, passphrase, channel, MAC)
  stats   print the adapter's counters
  bench   echo test: throughput, round-trip time and lost/corrupt frames
  play    stream a 16-bit WAV (44.1 or 48 kHz) as IMA-ADPCM to the aux output
  bridge  Linux only, as root: create a virtual network port (default wlan0)
          carrying MOOSE30's MAC and pass Ethernet frames both ways

Usage examples:
  python3 moose30_host.py --port /dev/ttyUSB0 hello
  python3 moose30_host.py --port COM5 bench --seconds 10
  python3 moose30_host.py --port /dev/ttyUSB0 play song.wav
  sudo python3 moose30_host.py --port /dev/ttyUSB0 bridge --ifname wlan0

Requires: pip install pyserial
"""

from __future__ import annotations

import argparse
import os
import queue
import struct
import sys
import threading
import time
import wave

# ---- protocol (keep in step with firmware/main/protocol.h) -------------------

PROTO_VERSION = 1
START, ESC, ESC_XOR = 0x7E, 0x7D, 0x20
MAX_PAYLOAD = 1600

FRAME_NET, FRAME_AUDIO, FRAME_CTRL, FRAME_HEARTBEAT = 0x01, 0x02, 0x03, 0x04

CMD_HELLO, CMD_IDENT, CMD_LINK_STATE = 0x01, 0x02, 0x03
CMD_ECHO_REQ, CMD_ECHO_REPLY = 0x10, 0x11
CMD_STATS_REQ, CMD_STATS_REPLY = 0x12, 0x13

AUDIO_CODEC_IMA_STEREO = 1
AUDIO_RATE_CODES = {48000: 0, 44100: 1}


def crc16(data: bytes, crc: int = 0xFFFF) -> int:
    """CRC-16/CCITT-FALSE."""
    for byte in data:
        crc ^= byte << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) if crc & 0x8000 else (crc << 1)
            crc &= 0xFFFF
    return crc


def encode_frame(frame_type: int, payload: bytes = b"") -> bytes:
    if len(payload) > MAX_PAYLOAD:
        raise ValueError(f"payload {len(payload)} bytes > {MAX_PAYLOAD}")
    body = bytes([frame_type]) + struct.pack("<H", len(payload)) + payload
    body += struct.pack("<H", crc16(body))
    out = bytearray([START])
    for byte in body:
        if byte in (START, ESC):
            out += bytes([ESC, byte ^ ESC_XOR])
        else:
            out.append(byte)
    return bytes(out)


class Decoder:
    """Byte-stream decoder; calls on_frame(type, payload) per valid frame."""

    def __init__(self, on_frame):
        self.on_frame = on_frame
        self.in_frame = False
        self.escape = False
        self.body = bytearray()
        self.need = 0
        self.frames_ok = 0
        self.crc_errors = 0
        self.resyncs = 0

    def feed(self, data: bytes) -> None:
        for byte in data:
            if byte == START:
                if self.in_frame and self.body:
                    self.resyncs += 1
                self.in_frame, self.escape, self.body, self.need = True, False, bytearray(), 0
                continue
            if not self.in_frame:
                continue
            if byte == ESC:
                self.escape = True
                continue
            if self.escape:
                byte ^= ESC_XOR
                self.escape = False
            self.body.append(byte)
            if len(self.body) == 3:
                plen = self.body[1] | (self.body[2] << 8)
                if plen > MAX_PAYLOAD:
                    self.in_frame = False
                    continue
                self.need = 3 + plen + 2
            if self.need and len(self.body) == self.need:
                body = bytes(self.body)
                self.in_frame = False
                if crc16(body[:-2]) == struct.unpack("<H", body[-2:])[0]:
                    self.frames_ok += 1
                    self.on_frame(body[0], body[3:-2])
                else:
                    self.crc_errors += 1


# ---- IMA-ADPCM (decoder must match firmware/main/adpcm.c exactly) ------------

STEP_TABLE = [
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66,
    73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408,
    449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066,
    2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630,
    9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794,
    32767,
]
INDEX_TABLE = [-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8]


class AdpcmState:
    __slots__ = ("predictor", "index")

    def __init__(self, predictor: int = 0, index: int = 0):
        self.predictor = predictor
        self.index = index


def _advance(state: AdpcmState, nibble: int) -> int:
    step = STEP_TABLE[state.index]
    diff = step >> 3
    if nibble & 1:
        diff += step >> 2
    if nibble & 2:
        diff += step >> 1
    if nibble & 4:
        diff += step
    pred = state.predictor - diff if nibble & 8 else state.predictor + diff
    state.predictor = max(-32768, min(32767, pred))
    state.index = max(0, min(88, state.index + INDEX_TABLE[nibble]))
    return state.predictor


def adpcm_encode_sample(state: AdpcmState, sample: int) -> int:
    step = STEP_TABLE[state.index]
    diff = sample - state.predictor
    nibble = 0
    if diff < 0:
        nibble = 8
        diff = -diff
    if diff >= step:
        nibble |= 4
        diff -= step
    step >>= 1
    if diff >= step:
        nibble |= 2
        diff -= step
    step >>= 1
    if diff >= step:
        nibble |= 1
    _advance(state, nibble)  # keep the encoder in lockstep with the decoder
    return nibble


def adpcm_decode_sample(state: AdpcmState, nibble: int) -> int:
    return _advance(state, nibble)


def encode_audio_chunk(left: AdpcmState, right: AdpcmState, frames: list[tuple[int, int]],
                       rate: int) -> bytes:
    header = struct.pack("<BBhBhB", AUDIO_CODEC_IMA_STEREO, AUDIO_RATE_CODES[rate],
                         left.predictor, left.index, right.predictor, right.index)
    data = bytearray(len(frames))
    for i, (l_sample, r_sample) in enumerate(frames):
        data[i] = adpcm_encode_sample(left, l_sample) | (adpcm_encode_sample(right, r_sample) << 4)
    return header + bytes(data)


def decode_audio_chunk(payload: bytes) -> tuple[int, list[tuple[int, int]]]:
    codec, rate_code, pl, il, pr, ir = struct.unpack("<BBhBhB", payload[:8])
    if codec != AUDIO_CODEC_IMA_STEREO:
        raise ValueError("unknown codec")
    left, right = AdpcmState(pl, il), AdpcmState(pr, ir)
    frames = [(adpcm_decode_sample(left, b & 0x0F), adpcm_decode_sample(right, b >> 4))
              for b in payload[8:]]
    return rate_code, frames


# ---- serial link -------------------------------------------------------------


class Link:
    def __init__(self, port: str, baud: int):
        import serial  # pyserial

        self.ser = serial.Serial()
        self.ser.port = port
        self.ser.baudrate = baud
        self.ser.timeout = 0.02
        # DTR and RTS drive the Atom Lite's auto-reset circuit (EN and GPIO0).
        # The ESP32 only resets when the two lines DIFFER. The OS asserts both on
        # open, so leave both asserted: setting them one after the other (pyserial
        # sets DTR first) briefly makes them differ and resets the board.
        self.ser.dtr = True
        self.ser.rts = True
        self.ser.open()

        self.write_lock = threading.Lock()
        self.ctrl = queue.Queue()
        self.on_net = None
        self.last_heartbeat = 0.0
        self.decoder = Decoder(self._on_frame)
        self.running = True
        threading.Thread(target=self._reader, daemon=True).start()
        threading.Thread(target=self._heartbeat, daemon=True).start()

    def send(self, frame_type: int, payload: bytes = b"") -> None:
        data = encode_frame(frame_type, payload)
        with self.write_lock:
            self.ser.write(data)

    def _reader(self) -> None:
        while self.running:
            data = self.ser.read(4096)
            if data:
                self.decoder.feed(data)

    def _heartbeat(self) -> None:
        while self.running:
            self.send(FRAME_HEARTBEAT)
            time.sleep(0.5)

    def _on_frame(self, frame_type: int, payload: bytes) -> None:
        if frame_type == FRAME_CTRL and payload:
            self.ctrl.put(payload)
        elif frame_type == FRAME_HEARTBEAT:
            self.last_heartbeat = time.monotonic()
        elif frame_type == FRAME_NET and self.on_net:
            self.on_net(payload)

    def wait_ctrl(self, cmd: int, timeout: float) -> bytes | None:
        deadline = time.monotonic() + timeout
        while True:
            left = deadline - time.monotonic()
            if left <= 0:
                return None
            try:
                msg = self.ctrl.get(timeout=left)
            except queue.Empty:
                return None
            if msg[0] == cmd:
                return msg[1:]

    def hello(self, timeout: float = 5.0) -> dict[str, str] | None:
        # Repeat HELLO every 0.5 s: the adapter may still be booting (about 1 s
        # after power-up or a reset), and a HELLO sent during boot is lost.
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            self.send(FRAME_CTRL, bytes([CMD_HELLO]))
            body = self.wait_ctrl(CMD_IDENT, 0.5)
            if body is not None:
                return parse_kv(body)
        return None

    def close(self) -> None:
        self.running = False
        time.sleep(0.05)
        self.ser.close()


def parse_kv(body: bytes) -> dict[str, str]:
    lines = body.decode("utf-8", "replace").strip("\x00").splitlines()
    out = {"magic": lines[0] if lines else ""}
    for line in lines[1:]:
        if "=" in line:
            key, value = line.split("=", 1)
            out[key] = value
    return out


# ---- commands ----------------------------------------------------------------


def cmd_hello(link: Link, args) -> int:
    ident = link.hello()
    if not ident:
        print("No IDENT reply. Check the port, the baud rate and that the firmware is flashed.")
        return 1
    if ident.get("magic") != "MOOSE30":
        print(f"Device answered but is not a MOOSE30: {ident}")
        return 1
    print("MOOSE30 found")
    for key in ("proto", "fw", "ssid", "passphrase", "channel", "mac"):
        print(f"  {key:11} {ident.get(key, '?')}")
    if ident.get("proto") != str(PROTO_VERSION):
        print(f"  warning: firmware speaks protocol {ident.get('proto')}, this tool {PROTO_VERSION}")
    return 0


def cmd_stats(link: Link, args) -> int:
    link.send(FRAME_CTRL, bytes([CMD_STATS_REQ]))
    body = link.wait_ctrl(CMD_STATS_REPLY, 3.0)
    if body is None:
        print("No STATS reply.")
        return 1
    for key, value in parse_kv(b"stats\n" + body).items():
        if key != "magic":
            print(f"  {key:16} {value}")
    print(f"  {'host_crc_errors':16} {link.decoder.crc_errors}")
    print(f"  {'host_resyncs':16} {link.decoder.resyncs}")
    return 0


def cmd_bench(link: Link, args) -> int:
    size = min(args.size, MAX_PAYLOAD)
    window = 4
    sent = received = mismatched = 0
    rtts = []
    pending: dict[int, tuple[bytes, float]] = {}
    end = time.monotonic() + args.seconds
    seq = 0
    while time.monotonic() < end or pending:
        while len(pending) < window and time.monotonic() < end:
            body = struct.pack("<I", seq) + os.urandom(size - 5)
            pending[seq] = (body, time.monotonic())
            link.send(FRAME_CTRL, bytes([CMD_ECHO_REQ]) + body)
            sent += 1
            seq += 1
        reply = link.wait_ctrl(CMD_ECHO_REPLY, 0.05)
        if reply is None:
            # Expire only the requests that have waited too long, so one lost
            # reply never stalls the others still in flight.
            now = time.monotonic()
            for old in [s for s, (_, sent_at) in pending.items() if now - sent_at > 0.5]:
                del pending[old]
            continue
        (rseq,) = struct.unpack("<I", reply[:4])
        entry = pending.pop(rseq, None)
        if entry is None:
            continue
        received += 1
        if reply != entry[0]:
            mismatched += 1
        rtts.append(time.monotonic() - entry[1])
    payload_bytes = received * size * 2  # both directions
    print(f"sent {sent}, echoed {received}, corrupted {mismatched}, lost {sent - received}")
    if rtts:
        rtts.sort()
        print(f"round trip: median {rtts[len(rtts) // 2] * 1000:.1f} ms, "
              f"95th {rtts[int(len(rtts) * 0.95)] * 1000:.1f} ms")
    print(f"throughput: {payload_bytes * 8 / args.seconds / 1e6:.2f} Mbps (both directions combined)")
    print(f"host-side CRC errors {link.decoder.crc_errors}, resyncs {link.decoder.resyncs}")
    return 0 if sent == received and mismatched == 0 else 1


def load_audio_chunks(path: str) -> list[bytes] | None:
    with wave.open(path, "rb") as w:
        rate, channels, width = w.getframerate(), w.getnchannels(), w.getsampwidth()
        if rate not in AUDIO_RATE_CODES or width != 2 or channels not in (1, 2):
            print("Need a 16-bit mono or stereo WAV at 44100 or 48000 Hz.")
            return None
        raw = w.readframes(w.getnframes())
    samples = struct.unpack(f"<{len(raw) // 2}h", raw)
    frames = list(zip(samples[0::2], samples[1::2])) if channels == 2 else [(s, s) for s in samples]
    per_chunk = rate // 100  # 10 ms
    print(f"Encoding {len(frames) / rate:.1f} s of audio (pure Python, may take a while)...")
    left, right = AdpcmState(), AdpcmState()
    chunks = [encode_audio_chunk(left, right, frames[i:i + per_chunk], rate)
              for i in range(0, len(frames), per_chunk)]
    kbps = sum(len(c) for c in chunks) * 8 / (len(frames) / rate) / 1000
    print(f"{len(chunks)} chunks at {kbps:.0f} kbps.")
    return chunks


def stream_chunks(link: Link, chunks: list[bytes], stop: threading.Event) -> None:
    # Chunks are 10 ms each. Send in real time with a small lead so the adapter's
    # buffer stays near its 60 ms target.
    lead = 0.06
    start = time.monotonic()
    for i, chunk in enumerate(chunks):
        if stop.is_set():
            return
        delay = start + i * 0.01 - lead - time.monotonic()
        if delay > 0:
            time.sleep(delay)
        link.send(FRAME_AUDIO, chunk)


def cmd_play(link: Link, args) -> int:
    chunks = load_audio_chunks(args.wav)
    if chunks is None:
        return 1
    print("Streaming. Ctrl+C to stop.")
    stop = threading.Event()
    try:
        stream_chunks(link, chunks, stop)
    except KeyboardInterrupt:
        print("stopped")
    time.sleep(0.3)
    return cmd_stats(link, args)


def cmd_bridge(link: Link, args) -> int:
    if not sys.platform.startswith("linux"):
        print("bridge needs Linux (it creates a TAP network port).")
        return 1
    import fcntl
    import select
    import subprocess

    ident = link.hello()
    if not ident or ident.get("magic") != "MOOSE30":
        print("No MOOSE30 IDENT reply.")
        return 1

    chunks = None
    if args.play:
        chunks = load_audio_chunks(args.play)
        if chunks is None:
            return 1

    TUNSETIFF, IFF_TAP, IFF_NO_PI = 0x400454CA, 0x0002, 0x1000
    tap = os.open("/dev/net/tun", os.O_RDWR)
    # struct ifreq is 40 bytes: 16-byte name, 2-byte flags, padding
    fcntl.ioctl(tap, TUNSETIFF, struct.pack("16sH22x", args.ifname.encode(), IFF_TAP | IFF_NO_PI))
    subprocess.run(["ip", "link", "set", "dev", args.ifname, "address", ident["mac"]], check=True)
    subprocess.run(["ip", "link", "set", "dev", args.ifname, "up"], check=True)
    if args.address:
        subprocess.run(["ip", "addr", "add", args.address, "dev", args.ifname], check=False)

    link.on_net = lambda frame: os.write(tap, frame)
    print(f"{args.ifname} is up with MAC {ident['mac']}.")
    print(f"Phone: join '{ident['ssid']}' with passphrase '{ident['passphrase']}'.")
    print("For DHCP on the test laptop, for example:")
    print(f"  sudo dnsmasq -d -i {args.ifname} --bind-interfaces --dhcp-range=10.47.0.10,10.47.0.50,12h")
    stop = threading.Event()
    if chunks:
        print("Playing audio over the same link while bridging (build-plan step 6).")
        threading.Thread(target=stream_chunks, args=(link, chunks, stop), daemon=True).start()
    print("Ctrl+C to stop.")
    to_air = 0
    try:
        while True:
            ready, _, _ = select.select([tap], [], [], 1.0)
            if ready:
                frame = os.read(tap, 2048)
                if len(frame) <= MAX_PAYLOAD:
                    link.send(FRAME_NET, frame)
                    to_air += 1
    except KeyboardInterrupt:
        print(f"stopped after {to_air} frames to the air")
    stop.set()
    os.close(tap)
    if chunks:
        cmd_stats(link, args)
    return 0


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--port", required=True, help="serial port, e.g. /dev/ttyUSB0 or COM5")
    parser.add_argument("--baud", type=int, default=1_500_000)
    sub = parser.add_subparsers(dest="command", required=True)
    sub.add_parser("hello")
    sub.add_parser("stats")
    bench = sub.add_parser("bench")
    bench.add_argument("--seconds", type=float, default=10)
    bench.add_argument("--size", type=int, default=1200)
    play = sub.add_parser("play")
    play.add_argument("wav")
    bridge = sub.add_parser("bridge")
    bridge.add_argument("--ifname", default="wlan0")
    bridge.add_argument("--address", default="10.47.0.1/24", help="address for the port ('' for none)")
    bridge.add_argument("--play", metavar="WAV", help="also stream this WAV to the aux output")
    args = parser.parse_args()

    link = Link(args.port, args.baud)
    try:
        time.sleep(0.2)
        return {"hello": cmd_hello, "stats": cmd_stats, "bench": cmd_bench,
                "play": cmd_play, "bridge": cmd_bridge}[args.command](link, args)
    finally:
        link.close()


if __name__ == "__main__":
    sys.exit(main())
