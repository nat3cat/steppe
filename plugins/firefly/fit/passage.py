# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""The same staggered attacks and dynamics for the recordings and the model."""

from fractions import Fraction

import numpy as np
from scipy import signal
import soundfile as sf


def score():
    notes = []

    def add(beat, duration, velocity, *keys):
        for i, key in enumerate(keys):
            notes.append(dict(key=key, velocity=(velocity - (i * 3) % 7) / 127,
                              start_s=beat * 0.51 + i * 0.006, length_s=duration * 0.51 - i * 0.005))

    add(0.03, 0.95, 84, 38)
    add(0.06, 0.68, 78, 53, 60, 64, 69)
    add(0.98, 0.35, 101, 57, 60, 64, 72)
    add(1.46, 0.23, 65, 55, 58, 62, 67)
    add(1.77, 0.21, 66, 45)
    add(2, 0.73, 96, 43)
    add(2.14, 0.57, 88, 53, 59, 64, 69)
    add(2.99, 0.33, 70, 47)
    add(3.29, 0.18, 63, 69)
    add(3.5, 0.25, 101, 71)
    add(3.73, 0.19, 73, 72)
    add(4, 1.36, 90, 36)
    add(4.025, 0.72, 74, 52, 55, 59, 62, 67)
    add(4.97, 0.26, 78, 59, 62, 71)
    add(5.48, 0.36, 86, 57, 60, 64, 69)
    add(6, 0.82, 102, 40)
    add(6.22, 0.45, 85, 56, 62, 65, 71)
    add(7, 0.23, 94, 44)
    add(7.26, 0.19, 75, 48)
    add(7.5, 0.29, 108, 52, 56, 62, 65)
    add(8, 1.4, 89, 45)
    add(8.06, 1.32, 84, 55, 60, 64, 71)
    add(9.52, 0.24, 99, 57, 60, 64, 69)
    add(9.89, 0.17, 66, 67)
    add(10, 0.25, 95, 48, 64)
    add(10.28, 0.18, 79, 57)
    add(10.51, 0.24, 87, 59)
    add(10.8, 0.17, 93, 61)
    add(11, 0.65, 104, 62, 65, 69)
    add(11.55, 0.37, 70, 64)
    add(12, 1.98, 76, 38)
    add(12.08, 1.92, 71, 53, 57, 60, 64, 69)
    return notes, 7.8


def reference(mapping, notes, seconds, sr):
    """Approximate the map in memory. The pad return has no key tracking."""
    mix = np.zeros(round(seconds * sr))
    for note in notes:
        key = note["key"]
        velocity = note["velocity"]
        duration = note["length_s"]
        for take in mapping:
            if not take.low <= key <= take.high:
                continue
            landing = take.layer == "release"
            if not landing and not take.quiet <= round(127 * velocity) <= take.loud:
                continue
            start = round(sr * (note["start_s"] + (duration if landing else 0)))
            length = min(len(mix) - start, round(sr * (0.3 if landing else duration + 0.23)))
            pitch = 1 if landing else 2 ** ((key - take.key + take.tune / 100) / 12)
            clip, rate = sf.read(take.file, start=take.offset, frames=round(length * pitch) + 128)
            ratio = Fraction(sr / (rate * pitch)).limit_denominator(120)
            y = signal.resample_poly(clip, ratio.numerator, ratio.denominator)[:length]
            t = np.arange(len(y)) / sr
            level = take.volume
            if landing:
                level -= 6 * duration
            else:
                y *= np.clip(t / 0.001, 0, 1) * np.exp(-57.6 * np.maximum(0, t - duration))
            n = min(len(y), sr // 250)
            y[-n:] *= np.linspace(1, 0, n)
            mix[start:start + len(y)] += y * velocity ** 2 * 10 ** (level / 20)
    return mix


def summary(x, sr):
    hz, power = signal.welch(x, sr, nperseg=4096)
    centroid = np.dot(hz, power) / power.sum()
    crest = 20 * np.log10(np.max(abs(x)) / np.sqrt(np.mean(x * x)))
    return f"centroid {centroid:.0f} Hz, crest {crest:.1f} dB"
