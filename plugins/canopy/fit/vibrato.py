# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Use a player's own vibrato to probe the slopes of individual body modes."""

import argparse
import tempfile
from pathlib import Path

import numpy as np
import soundfile as sf
from scipy.ndimage import gaussian_filter1d
from scipy.optimize import least_squares
from scipy.signal import resample_poly
from scipy.sparse import csr_matrix

from compare import Render, settings
from measure import DYNAMIC, db, library, pitches


def partials(path, key):
    """Measure the partials while following, rather than averaging over, vibrato."""
    with sf.SoundFile(path) as source:
        rate = source.samplerate
        source.seek(round(rate * .35))
        y = source.read(round(rate * 4.9), always_2d=True)
    hz = 440 * 2 ** ((key - 69) / 12)
    stride = max(1, rate // 14000)
    y = resample_poly(y, 1, stride)
    rate /= stride
    pitch, hop = pitches(y.mean(axis=1), rate, hz)
    pitch = np.clip(pitch, -47, 47)
    # Integrate pitch once. A single pitch per window would make a partial
    # appear quieter where it moves through the most bins in that window.
    centers = np.arange(len(pitch)) * hop
    centers += ((len(y) - 1) / rate - centers[-1]) * .5
    cents = np.interp(np.arange(len(y)) / rate, centers, pitch)
    phase = (2 * np.pi * hz / rate) * np.cumsum(2 ** (cents / 1200))
    n = round(rate * max(.034, 4.5 / hz))
    starts = np.rint(centers * rate).astype(int) - n // 2
    take = np.flatnonzero((starts >= 0) & (starts + n <= len(y)))[::3]
    pitch = pitch[take]
    columns = starts[take, None] + np.arange(n)
    windows = csr_matrix((np.tile(np.hanning(n), len(take)), columns.ravel(),
                          np.arange(len(take) + 1) * n), shape=(len(take), len(y)))
    harmonic = np.arange(1, min(61, int(5700 / hz)) + 1)
    carrier = np.exp(1j * phase[:, None] * harmonic[None, :])
    power = np.mean([abs(windows @ (carrier * channel[:, None])) ** 2 for channel in y.T],
                    axis=0)

    # Ignore bow changes where little pitch is left. Remove drift on a
    # longer scale than a pitch cycle and shorter than a typical bow stroke.
    active = power.sum(axis=1) > power.sum(axis=1).max() * .015
    sigma = .08 / (3 * hop)
    pitch = pitch[active]
    power = power[active]
    if len(pitch) < 6:
        raise ValueError(f"Too little sustained pitch in {path}")
    level = db(power.mean(axis=0) / power.sum(axis=1).mean())
    motion = db(power) - gaussian_filter1d(db(power), sigma, axis=0)
    dx = pitch - gaussian_filter1d(pitch, sigma)
    slope = dx @ motion / max(dx @ dx, 1e-12)
    swing = motion.std(axis=0)
    correlation = slope * dx.std() / np.maximum(swing, 1e-9)
    frequency = harmonic * hz * 2 ** (np.median(pitch) / 1200)
    return np.column_stack((frequency, np.full(len(harmonic), dx.std()),
                            level, swing, 15 * slope, correlation))


def suggest(rows, count):
    """Find a small set of resonances explaining a mismatch across pitches."""
    mic, synth, note, layer = map(np.asarray, zip(*rows))
    frequency = np.sqrt(mic[:, 0] * synth[:, 0])
    weight = (.64 + .36 * layer) * 10 ** ((mic[:, 2] + synth[:, 2]) / 100)
    confidence = np.minimum(1, .18 * np.minimum(mic[:, 1], synth[:, 1]))
    confidence *= np.minimum(1, .15 + .8 * abs(mic[:, 5]) + .26 * abs(synth[:, 5]))
    gradient = np.clip(mic[:, 4] - synth[:, 4], -7, 7)
    # Eliminate the unknown gain of each stroke in both the target and
    # prediction. Never equalise a note merely because it was played harder.
    def relative(y):
        sums = np.bincount(note, weights=weight**2 * y)
        return y - sums[note] / np.bincount(note, weights=weight**2)[note]

    target = relative(np.clip(mic[:, 2] - synth[:, 2], -8, 8))
    cents = np.linspace(-21, 21, 7)
    probe = frequency[:, None] * 2 ** (cents / 1200)
    mean = np.array([1, 3, 6, 8, 6, 3, 1]) / 28
    slope = 15 * mean * cents / (mean @ (cents**2))

    def response(mode):
        f, q, gain = mode
        a = 10 ** (gain / 20)
        ratio = probe / f
        x = (q * (ratio - 1 / ratio)) ** 2
        levels = db((x + a) / (x + 1 / a))
        return np.r_[weight * relative(levels @ mean),
                     weight * .92 * confidence * (levels @ slope)]

    desired = np.r_[weight * target, weight * .92 * confidence * gradient]

    def residual(params):
        modes = params.reshape(-1, 3)
        delta = sum(map(response, modes)) - desired
        return np.r_[delta, .24 * modes[:, 2], .015 * modes[:, 1]]

    candidates = np.array([(f * 2 ** (offset / 1200), q, gain)
                           for f in np.unique(np.round(frequency))
                           for offset in (-17, 0, 17) for q in (8, 28, 52)
                           for gain in (-9, -5, -3, 3, 5, 9)])
    predictions = np.array([response(mode) for mode in candidates])
    cost = (np.sum(predictions**2, axis=1) + (.24 * candidates[:, 2])**2
            + (.015 * candidates[:, 1])**2)
    modes = np.empty((0, 3))
    for _ in range(count):
        error = residual(modes)[:len(desired)]
        change = cost + 2 * (predictions @ error)
        if change.min() >= 0:
            break
        modes = np.vstack((modes, candidates[change.argmin()]))
        low = modes * [2 ** (-35 / 1200), 0, 0] + [0, 5, -13]
        high = modes * [2 ** (35 / 1200), 0, 0] + [0, 70, 9]
        fit = least_squares(residual, modes.ravel(), bounds=(low.ravel(), high.ravel()),
                            loss="soft_l1", f_scale=2)
        modes = fit.x.reshape(-1, 3)
    return modes


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("library", type=Path)
    parser.add_argument("--sandbox", type=Path, required=True)
    parser.add_argument("--plugin", type=Path, required=True)
    parser.add_argument("--part", choices=("solo", "bass"), default="solo")
    parser.add_argument("--key", type=int, help="print only this key, still fit across all keys")
    parser.add_argument("--modes", type=int, default=0, help="suggest additional resonances")
    args = parser.parse_args()
    print("key layer partial    Hz    pitch sd    level dB   swing dB   dB/15ct       r")
    rows = []
    with tempfile.TemporaryDirectory() as tmp:
        render = Render(args.sandbox, args.plugin, Path(tmp))
        for index, ((part, style, layer, key), path) in enumerate(library(args.library)):
            if part != args.part or style != "arco":
                continue
            if not args.modes and args.key is not None and args.key != key:
                continue
            wav = render([(key, DYNAMIC[layer], 0, 5.42)], settings(part, style), 5.5)
            for i, (a, b) in enumerate(zip(partials(path, key), partials(wav, key)), 1):
                if max(a[2], b[2]) < -29:
                    continue
                rows.append((a, b, index, layer))
                if args.key is None or args.key == key:
                    readings = " ".join(f"{u:5.1f}/{v:5.1f}" for u, v in zip(a[1:], b[1:]))
                    print(f"{key:3} {layer:4} {i:5} {a[0]:8.1f} {readings}")
    if not rows:
        parser.error("No matching takes")
    if args.modes:
        print("Candidate corrections across the register")
        print("       Hz     Q    dB")
        for f, q, gain in suggest(rows, args.modes):
            print(f"{f:9.1f} {q:5.1f} {gain:5.1f}")


if __name__ == "__main__":
    main()
