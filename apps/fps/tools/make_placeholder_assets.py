#!/usr/bin/env python3
"""Regenerates the FPS sample's placeholder sounds.

The WAV files in ../assets/sounds are checked in so the sample runs without
this script. Run it only to change them (standard library only):

    python3 apps/fps/tools/make_placeholder_assets.py
"""
import math
import random
import struct
import wave
from pathlib import Path

SOUNDS = Path(__file__).resolve().parent.parent / "assets" / "sounds"
RATE = 48000


def write(name, samples):
    SOUNDS.mkdir(parents=True, exist_ok=True)
    with wave.open(str(SOUNDS / name), "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(RATE)
        w.writeframes(b"".join(struct.pack("<h", int(max(-1, min(1, s)) * 32000)) for s in samples))


def shot():
    """A short noise burst with a falling thump under it."""
    rng = random.Random(3)
    n = int(RATE * 0.18)
    out = []
    for i in range(n):
        t = i / RATE
        env = math.exp(-t * 30)
        thump = math.sin(2 * math.pi * (140 - 300 * t) * t) * math.exp(-t * 18)
        out.append(0.6 * env * rng.uniform(-1, 1) + 0.5 * thump)
    return out


def chime():
    """Two rising bell tones."""
    out = []
    for freq, length in ((660, 0.15), (990, 0.35)):
        n = int(RATE * length)
        for i in range(n):
            t = i / RATE
            out.append(0.4 * math.sin(2 * math.pi * freq * t) * math.exp(-t * 6))
    return out


if __name__ == "__main__":
    write("shot.wav", shot())
    write("chime.wav", chime())
