#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Supple Audio
"""Builds the application icon (assets/icon/) from the geometry below.

Four blades lean into the wind and rise with the levels on the master meter.
The three variants share one silhouette, with wider gaps at very small sizes.
Standard library only. Rasterize with resvg or rsvg-convert, then commit the
SVGs, PNGs and desktop icon bundles together.

    python3 tools/icon/build.py [--out assets/icon]
"""
import argparse
import math
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

SIZE = 1024
BLADES = 4


def squircle(cx=512.0, cy=512.0, half=412.0, n=5.0, steps=240):
    """The tile: a superellipse on Apple's 824-of-1024 icon grid."""
    pts = []
    for i in range(steps):
        t = 2 * math.pi * i / steps
        c, s = math.cos(t), math.sin(t)
        pts.append((cx + half * math.copysign(abs(c) ** (2 / n), c),
                    cy + half * math.copysign(abs(s) ** (2 / n), s)))
    return "M" + " L".join(f"{x:.1f},{y:.1f}" for x, y in pts) + " Z"


def mark(small):
    """Same silhouette as Icon::Mark in the DAW, optically centred on the tile."""
    for i in range(BLADES):
        if small:
            # Pixel-aligned roots at 16 px.
            x, base = 128 + 192 * i, 768
            h, w, slant, cut = 240 + 120 * i, 128, 96, 86
        else:
            x, base = 140 + 166 * i, 771
            h, w, slant, cut = 242 + 120 * i, 116, 108, 106
        tip = base - h
        path = f"M{x} {base} h{w} L{x + w + slant} {tip} L{x + slant - 10} {tip + cut} Z"
        yield f'<path d="{path}" fill="url(#blades)"/>'
        if not small:
            # A narrow facet along the leading edge of each blade.
            edge = (f"M{x + w + slant} {tip} L{x + slant - 10} {tip + cut} "
                    f"L{x + w + slant - 3} {tip + 16} Z")
            yield f'<path d="{edge}" fill="#fff" fill-opacity=".48"/>'


def icon(half, scale=1.0, small=False):
    tile = squircle(half=half)
    return "\n".join([
        f'<svg xmlns="http://www.w3.org/2000/svg" width="{SIZE}" height="{SIZE}" viewBox="0 0 {SIZE} {SIZE}">',
        "<defs>",
        '<radialGradient id="case" cx=".33" cy="0" r="1">',
        '<stop stop-color="#364751"/><stop offset=".63" stop-color="#1B222C"/>',
        '<stop offset="1" stop-color="#10151D"/></radialGradient>',
        '<linearGradient id="edge" x2="0" y2="1">',
        '<stop stop-color="#56646F"/><stop offset=".55" stop-color="#2A353F"/>',
        '<stop offset="1" stop-color="#171C25"/></linearGradient>',
        '<linearGradient id="blades" gradientUnits="userSpaceOnUse" x1="540" y1="184" x2="384" y2="886">',
        '<stop stop-color="#C8FFDE"/><stop offset=".52" stop-color="#71F7D2"/>',
        '<stop offset="1" stop-color="#27CBBC"/></linearGradient>',
        "</defs>",
        f'<path d="{tile}" fill="url(#case)"/>',
        *([] if small else [f'<path d="{tile}" fill="none" stroke="url(#edge)" stroke-width="8"/>']),
        f'<g transform="translate(512 512) scale({scale:g}) translate(-512 -512)">',
        *mark(small),
        "</g>",
        "</svg>",
        "",
    ])


PNG_SIZES = [16, 24, 32, 48, 64, 128, 256, 512, 1024]
SMALL_MAX = 32  # sizes up to this use app-small.svg
ICO_SIZES = [16, 24, 32, 48, 64, 256]
# ICNS element types and the PNG size each holds.
ICNS_TYPES = [(b"icp4", 16), (b"icp5", 32), (b"ic07", 128), (b"ic08", 256), (b"ic09", 512),
              (b"ic10", 1024), (b"ic11", 32), (b"ic12", 64), (b"ic13", 256), (b"ic14", 512)]


def rasterize(svg: Path, png: Path, size: int):
    if shutil.which("resvg"):
        cmd = ["resvg", "-w", str(size), "-h", str(size), str(svg), str(png)]
    elif shutil.which("rsvg-convert"):
        cmd = ["rsvg-convert", "-w", str(size), "-h", str(size), "-o", str(png), str(svg)]
    else:
        sys.exit("build.py: needs resvg or rsvg-convert")
    subprocess.run(cmd, check=True)


def write_ico(path: Path, pngs: dict):
    # Every entry stored as PNG, which Windows Vista and later read at any size.
    header = struct.pack("<HHH", 0, 1, len(ICO_SIZES))
    entries, blobs, offset = b"", b"", 6 + 16 * len(ICO_SIZES)
    for size in ICO_SIZES:
        data = pngs[size]
        dim = 0 if size >= 256 else size
        entries += struct.pack("<BBBBHHII", dim, dim, 0, 0, 1, 32, len(data), offset)
        blobs += data
        offset += len(data)
    path.write_bytes(header + entries + blobs)


def write_icns(path: Path, pngs: dict):
    body = b"".join(kind + struct.pack(">I", 8 + len(pngs[size])) + pngs[size]
                    for kind, size in ICNS_TYPES)
    path.write_bytes(b"icns" + struct.pack(">I", 8 + len(body)) + body)


def check_icns(path: Path):
    data = path.read_bytes()
    assert data[:4] == b"icns" and struct.unpack(">I", data[4:8])[0] == len(data)
    pos, seen = 8, []
    while pos < len(data):
        kind, length = data[pos:pos + 4], struct.unpack(">I", data[pos + 4:pos + 8])[0]
        assert data[pos + 8:pos + 16] == b"\x89PNG\r\n\x1a\n", kind
        seen.append(kind)
        pos += length
    assert pos == len(data) and seen == [k for k, _ in ICNS_TYPES]


def main():
    root = Path(__file__).resolve().parents[2]
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--out", type=Path, default=root / "assets" / "icon")
    out = parser.parse_args().out
    (out / "png").mkdir(parents=True, exist_ok=True)
    master, square, small = out / "app.svg", out / "app-square.svg", out / "app-small.svg"
    # macOS uses the 824-of-1024 grid. Linux and Windows use the full tile.
    master.write_text(icon(half=412, scale=0.82))
    square.write_text(icon(half=484))
    small.write_text(icon(half=498, small=True))

    def render(svg, sizes):
        with tempfile.TemporaryDirectory() as tmp:
            out_pngs = {}
            for size in sizes:
                png = Path(tmp) / f"{size}.png"
                rasterize(small if size <= SMALL_MAX else svg, png, size)
                out_pngs[size] = png.read_bytes()
            return out_pngs
    desktop = render(square, PNG_SIZES)
    for size in PNG_SIZES:
        (out / "png" / f"app-{size}.png").write_bytes(desktop[size])
    write_ico(out / "app.ico", desktop)
    write_icns(out / "app.icns", render(master, sorted({s for _, s in ICNS_TYPES})))
    check_icns(out / "app.icns")


if __name__ == "__main__":
    main()
