#!/usr/bin/env python3
"""Draws res/app.ico: a monitor whose flickery waveform settles into a steady line.
Needs Pillow. Run from the repository root: python3 tools/make_icon.py"""
import math
from PIL import Image, ImageDraw

S = 1024  # draw large, downscale for smooth edges
FRAME = (140, 152, 172, 255)  # light enough to read on a dark taskbar, dark enough for a light one


def draw():
    img = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    # monitor body and stand
    d.rounded_rectangle((60, 130, S - 60, 760), radius=90, fill=FRAME)
    d.rounded_rectangle((110, 180, S - 110, 710), radius=50, fill=(13, 17, 26, 255))
    d.rectangle((S // 2 - 70, 760, S // 2 + 70, 850), fill=FRAME)
    d.rounded_rectangle((S // 2 - 230, 840, S // 2 + 230, 910), radius=35, fill=FRAME)
    # waveform: jagged on the left, flat on the right
    mid, left, right = 445, 170, S - 170
    points = []
    for x in range(left, right + 1, 4):
        t = (x - left) / (right - left)
        amp = 170 * max(0.0, 1 - t / 0.55) ** 1.3
        points.append((x, mid - amp * math.sin(t * 34)))
    d.line(points, fill=(64, 220, 150, 255), width=58, joint="curve")
    for x, y in (points[0], points[-1]):
        d.ellipse((x - 29, y - 29, x + 29, y + 29), fill=(64, 220, 150, 255))
    return img


if __name__ == "__main__":
    icon = draw()
    sizes = [16, 20, 24, 32, 40, 48, 64, 128, 256]
    icon.save("res/app.ico", sizes=[(s, s) for s in sizes])
    icon.resize((256, 256), Image.LANCZOS).save("res/icon-preview.png")
    print("wrote res/app.ico")
