#!/usr/bin/env python3
"""Draw the HDRx icon and write tools/macos/HDRx.icns (and a 512 px PNG).

Needs Pillow. The .icns is checked in, so building the app does not need this;
run it again only to change the icon:  python3 tools/macos/make_icon.py
"""

import io
import os
import struct
import sys

from PIL import Image, ImageDraw, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
FONT = os.path.join(ROOT, "third_party", "fonts", "Roboto-Medium.ttf")


def lerp(a, b, t):
    return tuple(int(round(a[i] + (b[i] - a[i]) * t)) for i in range(len(a)))


def draw(size=1024):
    S = 4  # supersampling for clean edges
    W = size * S
    img = Image.new("RGBA", (W, W), (0, 0, 0, 0))

    # body: the macOS icon grid puts an 824 px rounded square in a 1024 canvas
    inset = int(W * 100 / 1024)
    body = (inset, inset, W - inset, W - inset)
    radius = int(W * 185 / 1024)
    grad = Image.new("RGBA", (W, W))
    gd = ImageDraw.Draw(grad)
    top, bottom = (38, 56, 86, 255), (12, 18, 30, 255)
    for y in range(W):
        gd.line([(0, y), (W, y)], fill=lerp(top, bottom, y / (W - 1)))
    mask = Image.new("L", (W, W), 0)
    ImageDraw.Draw(mask).rounded_rectangle(body, radius=radius, fill=255)
    img.paste(grad, (0, 0), mask)

    d = ImageDraw.Draw(img)
    # radio waves over a mast
    cx, cy = W // 2, int(W * 0.50)
    colors = [(62, 207, 142), (76, 154, 255), (240, 160, 48)]   # digital, accent, analog (the app's palette)
    stroke = int(W * 0.040)
    for i, r in enumerate([0.12, 0.20, 0.28]):
        R = int(W * r)
        box = (cx - R, cy - R, cx + R, cy + R)
        a0, a1 = 222, 318
        d.arc(box, a0, a1, fill=colors[i] + (255,), width=stroke)
        # round caps
        import math
        for a in (a0, a1):
            rad = math.radians(a)
            rr = R - stroke / 2
            px, py = cx + rr * math.cos(rad), cy + rr * math.sin(rad)
            d.ellipse((px - stroke / 2, py - stroke / 2, px + stroke / 2, py + stroke / 2), fill=colors[i] + (255,))
    dot = int(W * 0.035)
    d.ellipse((cx - dot, cy - dot, cx + dot, cy + dot), fill=(235, 240, 248, 255))

    # "HD"
    font = ImageFont.truetype(FONT, int(W * 0.25))
    text = "HD"
    tb = d.textbbox((0, 0), text, font=font)
    tw, th = tb[2] - tb[0], tb[3] - tb[1]
    tx = cx - tw / 2 - tb[0]
    ty = int(W * 0.60) - tb[1]
    d.text((tx, ty), text, font=font, fill=(240, 244, 250, 255))

    return img.resize((size, size), Image.LANCZOS)


def png_bytes(img, size):
    b = io.BytesIO()
    img.resize((size, size), Image.LANCZOS).save(b, format="PNG", optimize=True)
    return b.getvalue()


def write_icns(path, master):
    # the PNG-capable entries that iconutil writes
    entries = [("icp4", 16), ("ic11", 32), ("icp5", 32), ("ic12", 64), ("ic07", 128), ("ic13", 256),
               ("ic08", 256), ("ic14", 512), ("ic09", 512), ("ic10", 1024)]
    chunks = b""
    for kind, px in entries:
        data = png_bytes(master, px)
        chunks += kind.encode("ascii") + struct.pack(">I", len(data) + 8) + data
    with open(path, "wb") as f:
        f.write(b"icns" + struct.pack(">I", len(chunks) + 8) + chunks)


def main():
    master = draw(1024)
    out = os.path.join(HERE, "HDRx.icns")
    write_icns(out, master)
    master.resize((512, 512), Image.LANCZOS).save(os.path.join(HERE, "HDRx-512.png"))
    print("wrote", out)
    return 0


if __name__ == "__main__":
    sys.exit(main())
