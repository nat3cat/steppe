# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Offline measurements for the harp and pipe ranks in VSCO Community Edition.

Only reads the SFZ fields used by these single-layer banks. The two channels
stay separate through measurement, including in the estimate of pitch.
"""

import re
import wave
from pathlib import Path

import numpy as np


def header():
    """Carry this source file's licence into the C++ tables."""
    for line in Path(__file__).read_text(encoding="utf-8").splitlines()[:2]:
        print("//" + line.removeprefix("#"))


def regions(root, bank):
    text = (Path(root) / (bank + ".sfz")).read_text(encoding="utf-8").replace("\\", "/")
    folder = root / re.search(r"default_path=([^\n]+)", text)[1].strip()
    files = {}
    for region in text.split("<region>")[1:]:
        key = int(re.search(r"pitch_keycenter=(\d+)", region)[1])
        path = folder / re.search(r"sample=([^\n]+)", region)[1].strip()
        if key in files:
            raise ValueError(f"{bank} has more than one layer at {key}")
        files[key] = path
    yield from sorted(files.items())


def notes(root, bank):
    for key, path in regions(root, bank):
        with wave.open(str(path), "rb") as f:
            if f.getsampwidth() != 2 or f.getnchannels() != 2:
                raise ValueError(f"Expected stereo PCM16 in {path}")
            x = np.frombuffer(f.readframes(f.getnframes()), dtype="<i2").reshape(-1, 2) / 32768.0
            yield key, 440.0 * 2 ** ((key - 69) / 12), x, f.getframerate()


def db(x):
    return 20 * np.log10(np.maximum(x, 1e-10))


def rms(x, axis=None):
    return np.sqrt(np.mean(np.abs(x) ** 2, axis=axis))


def envelope(x, count):
    return rms(x[:len(x) // count * count].reshape(-1, count * 2), axis=1)


def peaks(x, rate):
    # Resolve a pair of nearby partials without requiring either microphone
    # to hear them in phase. Fit the top of the peak in log amplitude.
    size = 2 ** int(np.ceil(np.log2(max(3 * len(x), 4 * rate))))
    spectrum = rms(np.fft.rfft(x * np.hanning(len(x))[:, None], n=size, axis=0), axis=1)
    p = np.flatnonzero((spectrum[1:-1] >= spectrum[:-2]) &
                       (spectrum[1:-1] > spectrum[2:])) + 1
    p = p[spectrum[p] > np.max(spectrum) * .0001]
    left, mid, right = [db(spectrum[p + i]) for i in (-1, 0, 1)]
    offset = .5 * (right - left) / np.maximum(1e-8, 2 * mid - left - right)
    return (p + offset) * rate / size, spectrum[p] / spectrum.max()


def track(x, rate, frequencies, seconds, hop):
    # The projections are only used to fit decay and excitation. Windows
    # always contain both channels of the same complete span of time.
    n = int(round(rate * seconds))
    stride = int(round(rate * hop))
    win = np.hanning(n)
    image = np.lib.stride_tricks.sliding_window_view(x, n, axis=0)[::stride]
    weights = 2 * win * np.exp(-2j * np.pi * frequencies[:, None] * np.arange(n) / rate) / win.sum()
    z = np.array([weights @ image[:, c, :].T.copy() for c in range(2)])
    return (np.arange(len(image)) * stride + n * .5) / rate, z


def table(name, data, title):
    """A script Array with one line of fitted coefficients per anchor."""
    rows = np.asarray(data)
    body = [", ".join(f"{v:.4f}" for v in row) + "," for row in rows]
    return (f"// {title}\nArray<double, {rows.size}> {name} = {{\n    " +
            "\n    ".join(body) + "\n};\n")
