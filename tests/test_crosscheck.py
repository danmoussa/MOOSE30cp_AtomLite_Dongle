"""Cross-checks the Python host tool against the firmware C code.

1. Builds a byte stream with the Python encoder: normal frames, frames full of
   0x7E/0x7D, a corrupted frame, boot-banner noise, a truncated frame, and audio.
2. Runs the C decoder (tests/test_codec) on it.
3. Checks the C output matches what Python expects, including bit-exact ADPCM.
"""

import math
import os
import random
import struct
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "tools"))
import moose30_host as m  # noqa: E402


def frame_line(frame_type, payload):
    h = 0
    for b in payload:
        h = (h * 31 + b) & 0xFFFFFFFFFFFFFFFF
    return f"frame type={frame_type} len={len(payload)} hash={h}"


def audio_line(payload):
    rate, frames = m.decode_audio_chunk(payload)
    flat = [s for pair in frames for s in pair]
    total = sum(s * (i % 7 + 1) for i, s in enumerate(flat))
    return (f"audio frames={len(frames)} rate={rate} sum={total} "
            f"first={flat[0]},{flat[1]} last={flat[-2]},{flat[-1]}")


def main():
    rng = random.Random(30)
    stream = bytearray(b"ets Jun  8 2016 00:22:57\r\nrst:0x1 (POWERON_RESET)\r\n")  # boot noise
    expected = []

    for size in (0, 1, 13, 600, 1600):
        payload = bytes(rng.randrange(256) for _ in range(size))
        stream += m.encode_frame(m.FRAME_NET, payload)
        expected.append(frame_line(m.FRAME_NET, payload))

    nasty = bytes([0x7E, 0x7D] * 400)
    stream += m.encode_frame(m.FRAME_CTRL, nasty)
    expected.append(frame_line(m.FRAME_CTRL, nasty))

    bad = bytearray(m.encode_frame(m.FRAME_NET, b"hello corrupted"))
    bad[6] ^= 0x01
    stream += bad  # must be rejected by CRC

    stream += m.encode_frame(m.FRAME_NET, b"x" * 50)[:20]  # truncated, then a new start byte
    stream += m.encode_frame(m.FRAME_HEARTBEAT)
    expected.append(frame_line(m.FRAME_HEARTBEAT, b""))

    # Audio: a 1 kHz tone + noise, both rates, several chunks to check state carry-over
    for rate in (48000, 44100):
        left, right = m.AdpcmState(), m.AdpcmState()
        per = rate // 100
        for c in range(5):
            frames = []
            for i in range(per):
                t = (c * per + i) / rate
                l_s = int(12000 * math.sin(2 * math.pi * 1000 * t)) + rng.randrange(-500, 500)
                r_s = int(9000 * math.sin(2 * math.pi * 440 * t))
                frames.append((max(-32768, min(32767, l_s)), r_s))
            chunk = m.encode_audio_chunk(left, right, frames, rate)
            stream += m.encode_frame(m.FRAME_AUDIO, chunk)
            expected.append(audio_line(chunk))

            # quality check: decoded vs original
            _, dec = m.decode_audio_chunk(chunk)
            err = max(abs(a - b) for (a, _), (b, _) in zip(frames, dec))
            if c > 0 and err > 2500:
                raise SystemExit(f"ADPCM error too large: {err}")

    # firmware encoder round trip appended by test_codec.c itself
    fw_payload = bytes(((i * 7 + 0x7D) & 0xFF) for i in range(1600))
    expected.append(frame_line(m.FRAME_NET, fw_payload))

    exe = os.path.join(HERE, "test_codec")
    result = subprocess.run([exe], input=bytes(stream), capture_output=True, check=True)
    got = result.stdout.decode().splitlines()
    stats = result.stderr.decode().strip()

    ok = got == expected
    for i, (g, e) in enumerate(zip(got, expected)):
        if g != e:
            print(f"MISMATCH line {i}:\n  C:      {g}\n  Python: {e}")
    if len(got) != len(expected):
        print(f"line count C={len(got)} Python={len(expected)}")
    print(f"C decoder stats: {stats}")
    print(f"{len(expected)} frames compared: {'PASS' if ok else 'FAIL'}")
    if "crc_errors=1" not in stats:
        print("expected exactly one CRC error (the corrupted frame)")
        ok = False
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
