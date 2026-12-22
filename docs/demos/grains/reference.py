#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Supple Audio
"""Independent NumPy replay of cloud.lua and freeze.lua.

Written from the contracts in docs/specs/music-buffers.md and
docs/specs/music-buffers.md#parts-made-one-at-a-time, not from Steppe's code. Input is raw 32-bit
float mono at 48 kHz (convert with
`ffmpeg -i in.flac -ac 1 -f f32le -acodec pcm_f32le in.f32`).

    python3 reference.py cloud  in.f32 [left.f32 right.f32]
    python3 reference.py freeze in.f32 [out.f32]

With rendered channels (raw f32 from a 48 kHz preview) it prints the
difference; otherwise it writes the reference as .npy next to the input.
"""
import sys
import numpy as np

SR = 48000.0


def catmull_rom(src, frame):
    """b:read / b:play: Catmull-Rom between neighbours, zero outside [0, n)."""
    out = np.zeros_like(frame)
    ok = (frame >= 0) & (frame < len(src))
    i = np.floor(frame[ok]).astype(np.int64)
    t = frame[ok] - i
    pad = np.concatenate([[0.0], src, [0.0, 0.0]])
    p0, p1, p2, p3 = pad[i], pad[i + 1], pad[i + 2], pad[i + 3]
    out[ok] = 0.5 * (2 * p1 + (p2 - p0) * t + (2 * p0 - 5 * p1 + 4 * p2 - p3) * t ** 2
                     + (3 * p1 - p0 - 3 * p2 + p3) * t ** 3)
    return out


def cloud(x):
    n_grains, glen = 900, int(np.floor(0.09 * SR))
    n_out = int(np.floor(12 * SR))
    semis = [0, 7, 12, -12, 19]
    times = np.arange(glen) / SR
    window = np.hanning(glen)  # symmetric, like buffer.hann
    left, right = np.zeros(n_out), np.zeros(n_out)
    for i in range(n_grains):
        start = np.floor((0.1 + 0.8 * i / n_grains) * len(x)
                         + ((i * 0.6180339887498949) % 1 - 0.5) * 0.25 * SR)
        at = max(0, int(np.floor(i * (n_out - glen) / n_grains
                                 + ((i * 0.7548776662466927) % 1 - 0.5) * 0.02 * SR)))
        ratio = 2 ** (semis[i % 5] / 12)
        gain = 0.12 + 0.08 * ((i * 0.5698402909980532) % 1)
        pan = (i * 0.4142135623730951) % 1
        y = catmull_rom(x, (times * ratio + start / SR) * SR) * window
        end = min(n_out, at + glen)
        left[at:end] += gain * np.cos(pan * np.pi / 2) * y[:end - at]
        right[at:end] += gain * np.sin(pan * np.pi / 2) * y[:end - at]
    return left, right


def freeze(x):
    x = x[:int(round(4 * SR))]
    size, hop = 2048, 512
    w = 0.5 - 0.5 * np.cos(2 * np.pi * np.arange(size) / size)  # periodic Hann
    count = -(-len(x) // hop) + 1                                 # ceil(n / hop) + 1
    padded = np.concatenate([np.zeros(size // 2), x, np.zeros(size + hop)])
    spectra = np.array([np.fft.rfft(padded[k * hop:k * hop + size] * w) for k in range(count)])
    mags, angles = np.abs(spectra), np.angle(spectra)
    steps = angles[1:] - angles[:-1]
    frames = int(np.floor(20 * SR / hop))
    knots = np.array([0, 0.1, 0.25, 0.55, 0.7, 1])
    places = np.array([0, 0.5, 0.6, 0.6, 0.7, 0.95])
    length = (frames - 1) * hop
    total, weight = np.zeros(length), np.zeros(length)
    phase = angles[0].copy()
    for k in range(1, frames + 1):
        p = 1 + np.interp((k - 1) / (frames - 1), knots, places) * (count - 2)
        j = int(np.floor(p))
        f = p - j
        spectrum = (mags[j - 1] * (1 - f) + mags[j] * f) * np.exp(1j * phase)
        phase = phase + steps[j - 1]
        start = (k - 1) * hop - size // 2
        lo, hi = max(0, start), min(length, start + size)
        if hi > lo:
            y = np.fft.irfft(spectrum, size)
            total[lo:hi] += y[lo - start:hi - start] * w[lo - start:hi - start]
            weight[lo:hi] += w[lo - start:hi - start] ** 2
    y = total / weight
    return (y / np.abs(y).max() * 0.8,)


def compare(reference, path):
    got = np.fromfile(path, dtype=np.float32).astype(np.float64)
    after = got[len(reference):]
    # The renderer fades the last 2 ms of a note; compare up to 5 ms before.
    body = len(reference) - 240
    err = got[:body] - reference[:body]
    snr = 20 * np.log10(np.sqrt(np.mean(reference[:body] ** 2)) / max(1e-300, np.sqrt(np.mean(err ** 2))))
    print(f"{path}: {body} frames, max |error| {np.abs(err).max():.2e}, SNR {snr:.1f} dB, "
          f"after the end {np.abs(after).max() if len(after) else 0:.0e}")


def main():
    kind, source = sys.argv[1], sys.argv[2]
    x = np.fromfile(source, dtype=np.float32).astype(np.float64)
    channels = {"cloud": cloud, "freeze": freeze}[kind](x)
    if len(sys.argv) > 3:
        for reference, path in zip(channels, sys.argv[3:]):
            compare(reference, path)
    else:
        for c, reference in enumerate(channels):
            np.save(f"{source}.{kind}{c}.npy", reference)


if __name__ == "__main__":
    main()
