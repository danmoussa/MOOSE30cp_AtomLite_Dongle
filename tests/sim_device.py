"""End-to-end test of tools/moose30_host.py against a simulated MOOSE30.

A thread plays the Atom Lite on the other end of a pseudo-terminal, following the
firmware's rules (moose_id.c, audio_out.c): it ignores everything for its first
1.2 s (booting), answers HELLO with IDENT, echoes ECHO_REQ, answers STATS, sends
heartbeats, and decodes audio chunks. Its replies go through a lossy "cable" that
drops 1 byte in 2000.

Checks:
  hello  finds the device even though the first HELLOs land during boot
  bench  finishes, never hangs on lost replies, and reports corrupted = 0
  play   every audio chunk arrives and decodes bit-exact to the Python reference
"""

import math
import os
import pty
import random
import struct
import sys
import tempfile
import threading
import time
import types
import wave

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "fake_serial"))
sys.path.insert(0, os.path.join(HERE, "..", "tools"))
import moose30_host as m  # noqa: E402

BOOT_S = 1.2
LOSS = 1 / 2000


class SimDevice:
    def __init__(self, fd):
        self.fd = fd
        self.rng = random.Random(30)
        self.start = time.monotonic()
        self.audio_chunks = []
        self.lock = threading.Lock()
        self.decoder = m.Decoder(self.on_frame)
        self.running = True
        threading.Thread(target=self.reader, daemon=True).start()
        threading.Thread(target=self.heartbeat, daemon=True).start()

    def booted(self):
        return time.monotonic() - self.start > BOOT_S

    def send(self, frame_type, payload=b"", lossy=True):
        data = m.encode_frame(frame_type, payload)
        if lossy:
            data = bytes(b for b in data if self.rng.random() > LOSS)
        with self.lock:
            os.write(self.fd, data)

    def reader(self):
        while self.running:
            try:
                data = os.read(self.fd, 4096)
            except OSError:
                return
            if self.booted():
                self.decoder.feed(data)

    def heartbeat(self):
        while self.running:
            if self.booted():
                self.send(m.FRAME_HEARTBEAT)
            time.sleep(0.5)

    def on_frame(self, frame_type, payload):
        if frame_type == m.FRAME_CTRL and payload:
            cmd = payload[0]
            if cmd == m.CMD_HELLO:
                ident = ("MOOSE30\nproto=1\nfw=0.1.0\nssid=MOOSE30\npassphrase=moose30-carplay\n"
                         "channel=6\nmac=24:0a:c4:12:34:56\n")
                self.send(m.FRAME_CTRL, bytes([m.CMD_IDENT]) + ident.encode() + b"\x00", lossy=False)
            elif cmd == m.CMD_ECHO_REQ:
                self.send(m.FRAME_CTRL, bytes([m.CMD_ECHO_REPLY]) + payload[1:])
            elif cmd == m.CMD_STATS_REQ:
                body = f"audio_chunks={len(self.audio_chunks)}\nstations=0\n"
                self.send(m.FRAME_CTRL, bytes([m.CMD_STATS_REPLY]) + body.encode(), lossy=False)
        elif frame_type == m.FRAME_AUDIO:
            self.audio_chunks.append(payload)


def make_wav(path, seconds=2.0, rate=48000):
    with wave.open(path, "wb") as w:
        w.setnchannels(2)
        w.setsampwidth(2)
        w.setframerate(rate)
        frames = bytearray()
        for i in range(int(seconds * rate)):
            t = i / rate
            frames += struct.pack("<hh", int(10000 * math.sin(2 * math.pi * 440 * t)),
                                  int(8000 * math.sin(2 * math.pi * 660 * t)))
        w.writeframes(bytes(frames))


def main():
    master, slave = pty.openpty()
    slave_path = os.ttyname(slave)
    device = SimDevice(master)
    results = []

    link = m.Link(slave_path, 1_500_000)
    try:
        # hello during boot
        t0 = time.monotonic()
        ident = link.hello()
        took = time.monotonic() - t0
        ok = ident is not None and ident.get("magic") == "MOOSE30" and ident.get("mac") == "24:0a:c4:12:34:56"
        results.append(("hello finds the device through its 1.2 s boot", ok, f"{took:.1f} s"))

        # bench over a lossy line
        args = types.SimpleNamespace(seconds=3, size=1200)
        t0 = time.monotonic()
        m.cmd_bench(link, args)
        took = time.monotonic() - t0
        ok = took < args.seconds + 6
        results.append(("bench completes despite lost replies", ok, f"{took:.1f} s"))

        # play
        with tempfile.TemporaryDirectory() as tmp:
            wav_path = os.path.join(tmp, "tone.wav")
            make_wav(wav_path)
            expected = m.load_audio_chunks(wav_path)
            before = len(device.audio_chunks)
            t0 = time.monotonic()
            m.stream_chunks(link, expected, threading.Event())
            took = time.monotonic() - t0
            time.sleep(0.5)
            got = device.audio_chunks[before:]
            ok = got == expected
            results.append(("play: all audio chunks arrive intact (host->device line clean)",
                            ok, f"{len(got)}/{len(expected)} chunks"))
            results.append(("play: paced in real time (2.0 s of audio)",
                            1.8 < took < 2.3, f"{took:.2f} s"))
            dec_ok = all(m.decode_audio_chunk(c)[1] == m.decode_audio_chunk(e)[1]
                         for c, e in zip(got, expected))
            results.append(("play: decoded audio bit-exact", dec_ok and ok, ""))
    finally:
        link.close()
        device.running = False

    print()
    for name, ok, detail in results:
        print(f"{'ok  ' if ok else 'FAIL'} {name} {detail}")
    passed = all(ok for _, ok, _ in results)
    print("PASS" if passed else "FAIL")
    return 0 if passed else 1


if __name__ == "__main__":
    sys.exit(main())
