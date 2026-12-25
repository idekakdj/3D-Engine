#!/usr/bin/env python3
"""Synthesizes the engine's sample sounds (original, public domain). Standard library only.

    python3 content/sounds/generate_sounds.py      # rewrites the .wav files next to this script
"""
import math
import os
import random
import struct
import wave

RATE = 22050


def write(name, samples):
    peak = max(abs(s) for s in samples) or 1.0
    scale = min(1.0, 0.8 / peak)
    path = os.path.join(os.path.dirname(os.path.abspath(__file__)), name)
    with wave.open(path, "wb") as f:
        f.setnchannels(1)
        f.setsampwidth(2)
        f.setframerate(RATE)
        f.writeframes(b"".join(struct.pack("<h", int(round(s * scale * 32767))) for s in samples))


def tone(seconds, freq, decay, attack=0.004):
    """Sine with a swept frequency freq(t), exponential decay and a short attack / release."""
    n = int(seconds * RATE)
    phase, out = 0.0, []
    for i in range(n):
        t = i / RATE
        phase += 2.0 * math.pi * freq(t) / RATE
        env = min(1.0, t / attack) * math.exp(-t * decay) * min(1.0, (seconds - t) / 0.01)
        out.append(math.sin(phase) * env)
    return out


def hop():
    return tone(0.18, lambda t: 260.0 + 2400.0 * t, 14.0)


def hit():
    rng = random.Random(1)
    body = tone(0.22, lambda t: 140.0 - 300.0 * t, 18.0, 0.001)
    return [b + rng.uniform(-1.0, 1.0) * 0.6 * math.exp(-i / RATE * 45.0) for i, b in enumerate(body)]


def coin():
    return tone(0.07, lambda t: 988.0, 6.0) + tone(0.33, lambda t: 1319.0, 9.0)


def click():
    return tone(0.04, lambda t: 1800.0, 120.0, 0.001)


def ambient():
    """A 4 s drone that loops seamlessly: every partial completes whole cycles in the clip."""
    seconds = 4.0
    partials = [(110.0, 0.5, 0), (165.0, 0.3, 1), (220.25, 0.2, 2), (330.0, 0.08, 3)]
    out = []
    for i in range(int(seconds * RATE)):
        t = i / RATE
        s = 0.0
        for freq, amp, lfo in partials:
            swell = 0.7 + 0.3 * math.sin(2.0 * math.pi * (t / seconds + lfo / 4.0))
            s += amp * swell * math.sin(2.0 * math.pi * freq * t)
        out.append(s * 0.35)
    return out


if __name__ == "__main__":
    for filename, make in (("hop.wav", hop), ("hit.wav", hit), ("coin.wav", coin), ("click.wav", click),
                           ("ambient_loop.wav", ambient)):
        write(filename, make())
