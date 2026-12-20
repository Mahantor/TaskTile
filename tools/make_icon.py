# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 SaeID/Rz (Mahantor) - https://github.com/Mahantor/TaskTile
"""Generate the TaskTile icon set.

Mark: a squircle "tile" with the 2x2 dot grid used in the app itself, so the icon and the
on-screen tile read as the same object. Built on a 4x supersampled grid for clean edges at
every size, then written as a multi-resolution ICO plus a PNG preview.

    python tools/make_icon.py
"""

import math
import os
import struct
import zlib

SIZES = [16, 20, 24, 32, 40, 48, 64, 128, 256]
SUPERSAMPLE = 4

TOP = (0x7B, 0xD8, 0xFF)
BOTTOM = (0x0F, 0x6F, 0xD6)
RIM = (0x0A, 0x4E, 0x9C)


def rounded_rect_coverage(x, y, size, radius, inset):
    """Analytic coverage of a rounded rect (grid units) at point (x, y)."""
    left = inset
    top = inset
    right = size - inset
    bottom = size - inset
    cx = min(max(x, left + radius), right - radius)
    cy = min(max(y, top + radius), bottom - radius)
    inside_box = (left <= x <= right) and (top <= y <= bottom)
    if not inside_box:
        return 0.0
    # Points in the corner squares are governed by the circle distance.
    in_corner = (x < left + radius or x > right - radius) and (
        y < top + radius or y > bottom - radius
    )
    if not in_corner:
        return 1.0
    distance = math.hypot(x - cx, y - cy)
    return max(0.0, min(1.0, radius + 0.5 - distance))


def render(size):
    hi = size * SUPERSAMPLE
    radius = hi * 0.235
    inset = hi * 0.045
    dot = hi * 0.190
    gap = hi * 0.088
    total = dot * 2 + gap
    origin = (hi - total) / 2.0
    dot_radius = dot * 0.30

    # 1. Base gradient tile.
    pixels = [[(0, 0, 0, 0)] * hi for _ in range(hi)]
    for y in range(hi):
        t = y / max(1, hi - 1)
        # Ease the gradient so the light stays at the top like a lit surface.
        e = t * t * (3.0 - 2.0 * t)
        base = tuple(int(round(a + (b - a) * e)) for a, b in zip(TOP, BOTTOM))
        for x in range(hi):
            cover = rounded_rect_coverage(x + 0.5, y + 0.5, hi, radius, inset)
            if cover <= 0.0:
                continue
            r, g, b = base
            # Top bevel highlight, bottom shading: depth without a second colour.
            if y < inset + hi * 0.10:
                lift = (1.0 - y / (inset + hi * 0.10)) * 0.16
                r, g, b = (min(255, int(v + (255 - v) * lift)) for v in (r, g, b))
            elif y > hi - inset - hi * 0.22:
                drop = (y - (hi - inset - hi * 0.22)) / (hi * 0.22) * 0.22
                r, g, b = (max(0, int(v * (1.0 - drop))) for v in (r, g, b))
            # Rim: a slightly darker 1px edge keeps the icon crisp on pale wallpapers.
            rim = 1.0 - min(1.0, cover)
            if rim > 0.0:
                r = int(round(r * (1 - rim) + RIM[0] * rim))
                g = int(round(g * (1 - rim) + RIM[1] * rim))
                b = int(round(b * (1 - rim) + RIM[2] * rim))
            pixels[y][x] = (r, g, b, int(round(255 * cover)))

    # 2. Dot grid: rounded squares, sized up on tiny icons so they stay visible.
    scale = 1.0 if size >= 32 else 1.18
    dot_s = dot * scale
    gap_s = gap * (1.0 if size >= 32 else 0.86)
    total_s = dot_s * 2 + gap_s
    origin = (hi - total_s) / 2.0
    dot_radius = dot_s * 0.32
    for row in range(2):
        for col in range(2):
            x0 = origin + col * (dot_s + gap_s)
            y0 = origin + row * (dot_s + gap_s)
            for y in range(int(y0), int(math.ceil(y0 + dot_s))):
                for x in range(int(x0), int(math.ceil(x0 + dot_s))):
                    if not (0 <= x < hi and 0 <= y < hi):
                        continue
                    cover = rounded_rect_coverage(x + 0.5 - x0, y + 0.5 - y0, dot_s, dot_radius, 0.0)
                    if cover <= 0.0:
                        continue
                    r, g, b, a = pixels[y][x]
                    alpha = cover * 0.97
                    r = int(round(r * (1 - alpha) + 255 * alpha))
                    g = int(round(g * (1 - alpha) + 255 * alpha))
                    b = int(round(b * (1 - alpha) + 255 * alpha))
                    pixels[y][x] = (r, g, b, a)

    # 3. Box-downsample to the requested size.
    out = []
    count = SUPERSAMPLE * SUPERSAMPLE
    for y in range(size):
        row = []
        for x in range(size):
            r = g = b = a = 0.0
            for sy in range(SUPERSAMPLE):
                for sx in range(SUPERSAMPLE):
                    pr, pg, pb, pa = pixels[y * SUPERSAMPLE + sy][x * SUPERSAMPLE + sx]
                    w = pa / 255.0
                    r += pr * w
                    g += pg * w
                    b += pb * w
                    a += pa
            alpha = a / count
            if a > 0:
                row.append((int(round(r * 255.0 / a)), int(round(g * 255.0 / a)),
                            int(round(b * 255.0 / a)), int(round(alpha))))
            else:
                row.append((0, 0, 0, 0))
        out.append(row)
    return out


def bmp_bytes(pixels, size):
    header = struct.pack("<IiiHHIIiiII", 40, size, size * 2, 1, 32, 0, size * size * 4, 0, 0, 0, 0)
    body = bytearray()
    for y in range(size - 1, -1, -1):
        for x in range(size):
            r, g, b, a = pixels[y][x]
            body += bytes((b, g, r, a))
    mask_row = ((size + 31) // 32) * 4
    return header + bytes(body) + bytes(mask_row * size)


def png_bytes(pixels):
    size = len(pixels)
    raw = bytearray()
    for row in pixels:
        raw.append(0)
        for r, g, b, a in row:
            raw += bytes((r, g, b, a))

    def chunk(tag, data):
        payload = tag + data
        return struct.pack(">I", len(data)) + payload + struct.pack(">I", zlib.crc32(payload))

    ihdr = struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0)
    return (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", ihdr)
        + chunk(b"IDAT", zlib.compress(bytes(raw), 9))
        + chunk(b"IEND", b"")
    )


def main():
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    rendered = [(size, render(size)) for size in SIZES]

    header = struct.pack("<HHH", 0, 1, len(rendered))
    offset = 6 + 16 * len(rendered)
    entries = bytearray()
    blob = bytearray()
    for size, pixels in rendered:
        data = bmp_bytes(pixels, size)
        entries += struct.pack("<BBBBHHII", size % 256, size % 256, 0, 0, 1, 32, len(data), offset)
        blob += data
        offset += len(data)

    ico = os.path.join(root, "resources", "tasktile.ico")
    with open(ico, "wb") as handle:
        handle.write(header + bytes(entries) + bytes(blob))

    preview_dir = os.path.join(root, "docs", "images")
    os.makedirs(preview_dir, exist_ok=True)
    for size in (256, 48, 16):
        pixels = dict(rendered)[size]
        with open(os.path.join(preview_dir, f"icon-{size}.png"), "wb") as handle:
            handle.write(png_bytes(pixels))

    print(f"wrote {ico} ({os.path.getsize(ico)} bytes) and docs/images/icon-*.png")


if __name__ == "__main__":
    main()
