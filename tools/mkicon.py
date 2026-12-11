#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Draws the app's icons: a small CRT monitor with a "C:\>" prompt and a
# cursor block, drawn in light grey on a dark blue screen.
# Run from the repository root: tools/mkicon.py
from PIL import Image, ImageDraw


def icon(size, scale=8):
    n = size * scale
    img = Image.new("RGBA", (n, n), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    # the case and the stand
    d.rounded_rectangle([n * 0.04, n * 0.08, n * 0.96, n * 0.80], radius=n * 0.10,
                        fill=(0xC8, 0xC4, 0xB4, 255), outline=(0x60, 0x5C, 0x50, 255), width=max(1, n // 40))
    d.rectangle([n * 0.36, n * 0.80, n * 0.64, n * 0.88], fill=(0x90, 0x8C, 0x7C, 255))
    d.rounded_rectangle([n * 0.22, n * 0.86, n * 0.78, n * 0.95], radius=n * 0.03, fill=(0xA8, 0xA4, 0x94, 255))
    # the screen
    d.rounded_rectangle([n * 0.13, n * 0.16, n * 0.87, n * 0.70], radius=n * 0.06, fill=(0x00, 0x00, 0x30, 255))
    # "C:\>" as blocks, then the cursor
    fg = (0xE0, 0xE0, 0xE0, 255)
    u = n * 0.035
    x0, y0 = n * 0.20, n * 0.30
    # C
    d.rectangle([x0, y0, x0 + 3 * u, y0 + u], fill=fg)
    d.rectangle([x0, y0, x0 + u, y0 + 5 * u], fill=fg)
    d.rectangle([x0, y0 + 4 * u, x0 + 3 * u, y0 + 5 * u], fill=fg)
    # :
    x = x0 + 4 * u
    d.rectangle([x, y0 + u, x + u, y0 + 2 * u], fill=fg)
    d.rectangle([x, y0 + 3 * u, x + u, y0 + 4 * u], fill=fg)
    # \ as three steps
    x = x0 + 6 * u
    for i in range(3):
        d.rectangle([x + i * u, y0 + i * 1.6 * u, x + (i + 1) * u, y0 + (i + 1) * 1.6 * u], fill=fg)
    # >
    x = x0 + 10 * u
    d.polygon([(x, y0 + 0.5 * u), (x + 2.5 * u, y0 + 2.5 * u), (x, y0 + 4.5 * u)], fill=fg)
    # cursor
    x = x0 + 13.5 * u
    d.rectangle([x, y0 + 4 * u, x + 3 * u, y0 + 5 * u], fill=fg)
    return img.resize((size, size), Image.LANCZOS)


for s in (16, 32, 64):
    icon(s).save(f"metadata/icon{s}.png")
