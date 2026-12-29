# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Check the light from a stock editor without comparing platform-specific pixels."""

import struct
import zlib
from pathlib import Path


def linear(c):
    v = c / 255
    return v / 12.92 if v <= 0.04045 else ((v + 0.055) / 1.055) ** 2.4


LIGHT = tuple(map(linear, range(256)))


def luminance(path):
    """Mean relative luminance of the window and of its brightest 56-pixel square."""
    # dsp.preview writes unfiltered 8-bit RGBA rows, with the PNG filter byte first.
    png = Path(path).read_bytes()
    width, height = struct.unpack_from(">II", png, 16)
    if png[24:29] != bytes((8, 6, 0, 0, 0)):
        raise ValueError("expected an RGBA8 preview")
    data = bytearray()
    i = 8
    while i < len(png):
        size, kind = struct.unpack_from(">I4s", png, i)
        if kind == b"IDAT":
            data.extend(png[i + 8:i + 8 + size])
        i += size + 12
    pixels = zlib.decompress(data)
    stride = width * 4 + 1
    if len(pixels) != height * stride or any(pixels[::stride]):
        raise ValueError("expected unfiltered preview rows")

    # One sample per 7 by 7 pixels. Overlap the squares so a panel boundary
    # cannot hide a bright field. Lettering and fine traces occupy little area.
    rows = []
    for y in range(3, height, 7):
        start = y * stride + 1
        rows.append([0.2126 * LIGHT[pixels[i]] + 0.7152 * LIGHT[pixels[i + 1]]
                     + 0.0722 * LIGHT[pixels[i + 2]]
                     for i in range(start + 12, start + 4 * width, 28)])
    mean = sum(map(sum, rows)) / (len(rows) * len(rows[0]))
    peak = 0
    for y in range(0, len(rows) - 7, 4):
        columns = list(map(sum, zip(*rows[y:y + 8])))
        for x in range(0, len(columns) - 7, 4):
            peak = max(peak, sum(columns[x:x + 8]) / 64)
    return mean, peak
