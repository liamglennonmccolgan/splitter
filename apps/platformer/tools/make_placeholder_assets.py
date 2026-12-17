#!/usr/bin/env python3
"""Regenerates the platformer sample's placeholder art and sounds.

The PNG and audio files in ../assets are build-free source assets, checked in
so the sample runs without this script. Run it only to change them:

    python3 apps/platformer/tools/make_placeholder_assets.py

Needs Pillow (pip install pillow). The music track also needs ffmpeg with
libvorbis on PATH; without it the existing music.ogg is left alone.
"""
import math
import random
import shutil
import struct
import subprocess
import tempfile
import wave
from pathlib import Path

from PIL import Image

ASSETS = Path(__file__).resolve().parent.parent / "assets"
T = 16  # tile size in pixels
RATE = 48000


def rgb(hex_color):
    hex_color = hex_color.lstrip("#")
    return tuple(int(hex_color[i:i + 2], 16) for i in (0, 2, 4)) + (255,)


def speckle(img, x0, y0, w, h, colors, count, rng):
    for _ in range(count):
        img.putpixel((x0 + rng.randrange(w), y0 + rng.randrange(h)), rng.choice(colors))


def tiles():
    """Tileset, 4 columns: grass, dirt, brick, wooden platform."""
    rng = random.Random(7)
    img = Image.new("RGBA", (T * 4, T), (0, 0, 0, 0))
    dirt, dirt_dark, dirt_light = rgb("8a5a35"), rgb("6b4226"), rgb("a8724a")
    grass, grass_dark, grass_light = rgb("4caf50"), rgb("2e7d32"), rgb("81c784")

    # 0: grass on dirt
    for y in range(T):
        for x in range(T):
            img.putpixel((x, y), dirt)
    speckle(img, 0, 5, T, T - 5, [dirt_dark, dirt_light], 26, rng)
    for x in range(T):
        depth = 4 + (1 if (x * 7) % 5 == 0 else 0)
        for y in range(depth):
            img.putpixel((x, y), grass)
        img.putpixel((x, 0), grass_light)
        img.putpixel((x, depth), grass_dark)

    # 1: dirt
    for y in range(T):
        for x in range(T):
            img.putpixel((T + x, y), dirt)
    speckle(img, T, 0, T, T, [dirt_dark, dirt_light], 34, rng)

    # 2: brick
    brick, brick_dark, mortar = rgb("b5523b"), rgb("8e3b2a"), rgb("d9c7b0")
    for y in range(T):
        for x in range(T):
            row = y // 4
            offset = 4 if row % 2 else 0
            is_mortar = y % 4 == 3 or (x + offset) % 8 == 7
            img.putpixel((2 * T + x, y), mortar if is_mortar else (brick_dark if y % 4 == 2 else brick))

    # 3: wooden platform (top half of the tile)
    wood, wood_dark, wood_light = rgb("c08a4b"), rgb("8d6232"), rgb("deb27a")
    for y in range(8):
        for x in range(T):
            c = wood_light if y == 0 else (wood_dark if y in (7, 3) or x in (0, 15) else wood)
            img.putpixel((3 * T + x, y), c)
    img.save(ASSETS / "textures" / "tiles.png")


def sprites():
    """Sprite sheet: player (0,0), coin (16,0), goal flag (32,0)."""
    img = Image.new("RGBA", (T * 3, T), (0, 0, 0, 0))
    body, body_dark, skin, eye = rgb("3f7fd9"), rgb("2a5aa3"), rgb("ffd7a8"), rgb("1b1b1b")
    # Player, facing right: head on top, body below, two feet.
    for y in range(2, 8):
        for x in range(4, 12):
            img.putpixel((x, y), skin)
    for x in range(3, 13):
        img.putpixel((x, 1), body_dark)  # cap
        img.putpixel((x, 2), body_dark)
    img.putpixel((13, 2), body_dark)  # cap brim, points forward
    img.putpixel((9, 4), eye)
    img.putpixel((10, 4), eye)
    for y in range(8, 13):
        for x in range(4, 12):
            img.putpixel((x, y), body if x < 11 else body_dark)
    for x in (4, 5, 6, 9, 10, 11):
        img.putpixel((x, 13), rgb("3b2a1a"))
        img.putpixel((x, 14), rgb("3b2a1a"))

    # Coin
    gold, gold_dark, shine = rgb("ffc83d"), rgb("c98f00"), rgb("fff3b0")
    for y in range(T):
        for x in range(T):
            d = math.hypot(x - 7.5, y - 7.5)
            if d <= 5.5:
                img.putpixel((T + x, y), gold_dark if d > 4.5 else gold)
    for x, y in ((6, 5), (6, 6), (7, 5)):
        img.putpixel((T + x, y), shine)

    # Goal flag
    pole, flag = rgb("e0e0e0"), rgb("e53935")
    for y in range(1, T):
        img.putpixel((2 * T + 4, y), pole)
    for y in range(1, 7):
        for x in range(5, 5 + (7 - abs(y - 4))):
            img.putpixel((2 * T + x, y), flag)
    img.save(ASSETS / "textures" / "sprites.png")


def write_wav(path, samples):
    with wave.open(str(path), "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(RATE)
        w.writeframes(b"".join(struct.pack("<h", int(max(-1, min(1, s)) * 32000)) for s in samples))


def square(freq, t):
    return 1.0 if math.sin(2 * math.pi * freq * t) >= 0 else -1.0


def jump_sound():
    n = int(RATE * 0.16)
    out = []
    for i in range(n):
        t = i / RATE
        freq = 300 + 500 * (t / 0.16)
        out.append(0.25 * square(freq, t) * (1 - t / 0.16))
    return out


def coin_sound():
    out = []
    for freq, length in ((988, 0.06), (1319, 0.18)):
        n = int(RATE * length)
        for i in range(n):
            t = i / RATE
            out.append(0.22 * square(freq, t) * (1 - i / n) ** 0.5)
    return out


def music_samples():
    """An eight-second arpeggio loop in C major."""
    bpm, bars = 120, 4
    beat = 60 / bpm
    chords = [(261.63, 329.63, 392.0), (220.0, 261.63, 329.63), (174.61, 220.0, 261.63),
              (196.0, 246.94, 293.66)]
    out = []
    for bar in range(bars):
        notes = chords[bar % 4]
        for step in range(8):
            freq = notes[step % 3] * (2 if step >= 4 else 1)
            n = int(RATE * beat / 2)
            for i in range(n):
                t = i / RATE
                env = math.exp(-6 * t)
                tri = 2 / math.pi * math.asin(math.sin(2 * math.pi * freq * t))
                bass = 0.5 * square(notes[0] / 2, t)
                out.append(0.18 * tri * env + 0.06 * bass)
    return out


def main():
    tiles()
    sprites()
    write_wav(ASSETS / "sounds" / "jump.wav", jump_sound())
    write_wav(ASSETS / "sounds" / "coin.wav", coin_sound())
    if shutil.which("ffmpeg"):
        with tempfile.TemporaryDirectory() as tmp:
            wav = Path(tmp) / "music.wav"
            write_wav(wav, music_samples())
            subprocess.run(["ffmpeg", "-y", "-loglevel", "error", "-i", str(wav), "-c:a", "libvorbis",
                            "-q:a", "1", str(ASSETS / "sounds" / "music.ogg")], check=True)
    else:
        print("ffmpeg not found; leaving music.ogg unchanged")
    print("Wrote placeholder assets to", ASSETS)


if __name__ == "__main__":
    main()
