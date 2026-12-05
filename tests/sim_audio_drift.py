"""Simulates the firmware's audio buffer (audio_out.c) over a long drive.

The Car Thing sends a 10 ms chunk every 10 ms by ITS clock, with delivery jitter;
the ESP32's I2S plays 48 kHz by ITS clock. The clocks differ by up to a few hundred
ppm. Same thresholds and rules as the firmware:
  - start playing once 60 ms is buffered; underrun -> stop and re-buffer
  - above 100 ms buffered: drop one sample frame from the incoming chunk
  - below 30 ms (while playing): repeat one sample frame
  - a chunk that does not fit in the 200 ms buffer is dropped (overflow)
Pass = no overflows and no underruns after the start, for every clock offset.
"""

import random
import sys

RATE = 48000
CHUNK = 480
BUFFER = RATE * 200 // 1000
PREBUFFER = RATE * 60 // 1000
HIGH = RATE * 100 // 1000
LOW = RATE * 30 // 1000


def simulate(ppm_sender: float, ppm_i2s: float, minutes: float, jitter_ms: float, seed: int):
    rng = random.Random(seed)
    step = 0.001  # 1 ms simulation step
    t = 0.0
    level = 0  # sample frames buffered
    playing = False
    next_chunk_idx = 0
    pending = []  # arrival times of chunks in flight
    play_acc = 0.0
    stats = dict(overflows=0, underruns=0, drops=0, repeats=0, min_level=10**9, max_level=0)
    end = minutes * 60
    lead = 0.06
    while t < end:
        # sender: chunk i is sent at its own clock time i*10ms - lead
        send_time = (next_chunk_idx * 0.01) * (1 + ppm_sender / 1e6)
        while send_time <= t:
            pending.append(send_time + rng.uniform(0, jitter_ms / 1000))
            next_chunk_idx += 1
            send_time = (next_chunk_idx * 0.01) * (1 + ppm_sender / 1e6)
        pending.sort()
        while pending and pending[0] <= t:
            pending.pop(0)
            frames = CHUNK
            if playing and level > HIGH:
                frames -= 1
                stats["drops"] += 1
            elif playing and level < LOW:
                frames += 1
                stats["repeats"] += 1
            if BUFFER - level < frames:
                stats["overflows"] += 1
            else:
                level += frames
        # I2S consumer
        if not playing:
            if level >= PREBUFFER:
                playing = True
        else:
            play_acc += RATE * (1 + ppm_i2s / 1e6) * step
            take = int(play_acc)
            play_acc -= take
            if take > level:
                stats["underruns"] += 1
                level = 0
                playing = False
            else:
                level -= take
            if t > 1.0:
                stats["min_level"] = min(stats["min_level"], level)
                stats["max_level"] = max(stats["max_level"], level)
        t += step
    return stats


def main():
    ok = True
    # (sender ppm, I2S ppm). A positive sender ppm means the Car Thing's clock runs
    # slow (chunks arrive late -> buffer drains); a negative I2S ppm means the ESP32
    # plays slow (buffer fills). Same-sign pairs cancel, so pairs push one way.
    cases = [
        (0, 0),
        (300, 300),     # sender slow + I2S fast: strongest drain
        (-300, -300),   # sender fast + I2S slow: strongest fill
        (500, 0),
        (-500, 0),
        (0, -500),
        (150, -50),
    ]
    minutes = float(sys.argv[1]) if len(sys.argv) > 1 else 20
    for ps, pi in cases:
        s = simulate(ps, pi, minutes, jitter_ms=25, seed=ps * 7 + pi)
        good = s["overflows"] == 0 and s["underruns"] == 0
        ok &= good
        print(f"sender {ps:+4d} ppm, I2S {pi:+4d} ppm, {minutes:.0f} min, 25 ms jitter: "
              f"overflows {s['overflows']}, underruns {s['underruns']}, "
              f"drift drops {s['drops']}, repeats {s['repeats']}, "
              f"buffer {s['min_level'] * 1000 // RATE}-{s['max_level'] * 1000 // RATE} ms "
              f"-> {'ok' if good else 'FAIL'}")
    print("PASS" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
