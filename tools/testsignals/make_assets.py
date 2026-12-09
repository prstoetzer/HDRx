#!/usr/bin/env python3
"""
make_assets.py - synthesize license-free audio and pictures for hdgen.py.

    make_assets.py                       # audio/music.wav, audio/tones.wav,
                                         # images/album_art.jpg, images/logo.png
    make_assets.py --logo WAMU out.png   # a station logo with a call sign
    make_assets.py --art "Title" out.jpg # an album cover

The music is a seeded random melody over a bass line with drum hits, so its
envelope is irregular (good for checking analog/digital time alignment), and
the two channels differ (good for checking FM stereo separation).
"""

import argparse
import math
import os
import random
import struct
import wave

HERE = os.path.dirname(os.path.abspath(__file__))
RATE = 44100


def write_wav(path, left, right):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with wave.open(path, "wb") as w:
        w.setnchannels(2)
        w.setsampwidth(2)
        w.setframerate(RATE)
        frames = bytearray()
        for l, r in zip(left, right):
            frames += struct.pack("<hh", max(-32767, min(32767, int(l * 32767))),
                                  max(-32767, min(32767, int(r * 32767))))
        w.writeframes(bytes(frames))


def note(buf, start, freq, dur, amp, harmonics=(1.0, 0.5, 0.25, 0.12), decay=3.0):
    n = int(dur * RATE)
    for i in range(n):
        t = i / RATE
        env = amp * math.exp(-decay * t) * min(1.0, t * 200)
        s = 0.0
        for h, a in enumerate(harmonics):
            s += a * math.sin(2 * math.pi * freq * (h + 1) * t)
        j = start + i
        if j < len(buf):
            buf[j] += env * s


def drum(buf, start, amp, rng, dur=0.12):
    n = int(dur * RATE)
    for i in range(n):
        j = start + i
        if j < len(buf):
            buf[j] += amp * math.exp(-30 * i / RATE) * (rng.random() * 2 - 1)


def music(seconds, seed):
    rng = random.Random(seed)
    n = int(seconds * RATE)
    left = [0.0] * n
    right = [0.0] * n
    scale = [261.63, 293.66, 329.63, 392.00, 440.00, 523.25, 587.33, 659.25]
    t = 0.0
    while t < seconds:
        beat = rng.choice([0.125, 0.25, 0.25, 0.375, 0.5])
        if rng.random() > 0.15:
            note(left, int(t * RATE), rng.choice(scale), beat * 2.5, 0.22)
        t += beat
    t = 0.0
    while t < seconds:
        f = rng.choice([65.41, 73.42, 82.41, 98.00, 110.0])
        note(right, int(t * RATE), f, 0.9, 0.35, harmonics=(1.0, 0.6, 0.3), decay=2.0)
        t += rng.choice([0.5, 0.5, 1.0])
    t = 0.0
    while t < seconds:
        start = int(t * RATE)
        a = rng.choice([0.25, 0.4, 0.1])
        drum(left, start, a, rng)
        drum(right, start, a, rng)
        t += rng.choice([0.25, 0.5, 0.5, 0.75])
    # quiet gaps make the envelope easy to correlate
    for _ in range(int(seconds / 4)):
        g0 = int(rng.uniform(0, seconds - 0.4) * RATE)
        for j in range(g0, min(n, g0 + int(0.25 * RATE))):
            left[j] *= 0.05
            right[j] *= 0.05
    peak = max(max(abs(x) for x in left), max(abs(x) for x in right))
    return [x * 0.7 / peak for x in left], [x * 0.7 / peak for x in right]


def tones(seconds):
    # a slow sweep in the left channel, 1 kHz bursts in the right: easy to tell apart
    n = int(seconds * RATE)
    left = [0.0] * n
    right = [0.0] * n
    ph = 0.0
    for i in range(n):
        t = i / RATE
        f = 300 + 2700 * (0.5 - 0.5 * math.cos(2 * math.pi * t / 8.0))
        ph += 2 * math.pi * f / RATE
        left[i] = 0.5 * math.sin(ph)
        right[i] = 0.5 * math.sin(2 * math.pi * 1000 * t) if (t % 1.0) < 0.5 else 0.0
    return left, right


def font(size):
    from PIL import ImageFont
    for p in ["/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
              "/System/Library/Fonts/Supplemental/Arial Bold.ttf",
              os.path.join(HERE, "..", "..", "third_party", "fonts", "Roboto-Medium.ttf")]:
        if os.path.exists(p):
            return ImageFont.truetype(p, size)
    return ImageFont.load_default()


def logo(text, path, hue=210):
    from PIL import Image, ImageDraw
    import colorsys
    im = Image.new("RGBA", (200, 200), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    r, g, b = [int(255 * c) for c in colorsys.hsv_to_rgb(hue / 360, 0.75, 0.85)]
    d.ellipse((8, 8, 192, 192), fill=(r, g, b, 255), outline=(255, 255, 255, 255), width=6)
    f = font(44 if len(text) <= 4 else 34)
    w = d.textlength(text, font=f)
    d.text(((200 - w) / 2, 70), text, font=f, fill=(255, 255, 255, 255))
    f2 = font(20)
    w2 = d.textlength("HD Radio test", font=f2)
    d.text(((200 - w2) / 2, 130), "HD Radio test", font=f2, fill=(255, 255, 255, 220))
    os.makedirs(os.path.dirname(path) or ".", exist_ok=True)
    im.save(path)


def art(title, path, seed=7):
    from PIL import Image, ImageDraw
    rng = random.Random(seed)
    im = Image.new("RGB", (200, 200))
    d = ImageDraw.Draw(im)
    c1 = [rng.randint(40, 200) for _ in range(3)]
    c2 = [rng.randint(40, 200) for _ in range(3)]
    for y in range(200):
        a = y / 199
        d.line([(0, y), (199, y)], fill=tuple(int(c1[i] * (1 - a) + c2[i] * a) for i in range(3)))
    for _ in range(12):
        x, y, s = rng.randint(0, 200), rng.randint(0, 200), rng.randint(10, 60)
        d.ellipse((x - s, y - s, x + s, y + s), outline=(255, 255, 255), width=2)
    f = font(24)
    w = d.textlength(title, font=f)
    d.rectangle((0, 150, 200, 190), fill=(0, 0, 0))
    d.text(((200 - w) / 2, 156), title, font=f, fill=(255, 255, 255))
    os.makedirs(os.path.dirname(path) or ".", exist_ok=True)
    im.save(path, quality=88)


def main():
    ap = argparse.ArgumentParser(description=__doc__,
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--logo", nargs=2, metavar=("TEXT", "OUT"))
    ap.add_argument("--art", nargs=2, metavar=("TITLE", "OUT"))
    ap.add_argument("--hue", type=float, default=210)
    ap.add_argument("--seed", type=int, default=7)
    ap.add_argument("--seconds", type=float, default=24)
    a = ap.parse_args()
    if a.logo:
        logo(a.logo[0], a.logo[1], a.hue)
    if a.art:
        art(a.art[0], a.art[1], a.seed)
    if a.logo or a.art:
        return
    l, r = music(a.seconds, 1)
    write_wav(os.path.join(HERE, "audio", "music.wav"), l, r)
    l, r = music(a.seconds, 2)
    write_wav(os.path.join(HERE, "audio", "music2.wav"), l, r)
    l, r = tones(a.seconds)
    write_wav(os.path.join(HERE, "audio", "tones.wav"), l, r)
    art("Test Title One", os.path.join(HERE, "images", "album_art.jpg"))
    logo("WXYZ", os.path.join(HERE, "images", "logo.png"))
    print("assets written under", HERE)


if __name__ == "__main__":
    main()
