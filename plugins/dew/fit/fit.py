# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Fit the concert harp's stiffness, loss and bridge coupling.

Run with Python and NumPy. Pass the VSCO CE root and redirect stdout to
script/scale.h, then use clang-format. No phase, audio or impulse response
is stored. The output is one set of string parameters per reference key.
"""

import argparse
import sys
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "common" / "fit"))
from vsco import db, envelope, notes, peaks, rms, table  # noqa: E402


def stiffness(x, rate, hz):
    """Fit f(n)^2/n^2 = f(1)^2 (1 + B (n^2 - 1)) robustly.

    The fundamental is sometimes 30 dB down. Match several upper partials
    together. Outliers include the soundboard modes and the room.
    """
    size = round(rate * np.clip(125 / hz, .18, .95))
    freq, gain = peaks(x[:size], rate)
    mode = np.arange(1., min(36, int(12200 / hz) + 1))
    X = np.column_stack([np.ones_like(mode), mode ** 2 - 1])
    scale = np.array([1., 0.00005])
    for _ in range(7):
        target = mode * np.sqrt(X @ scale)
        distance = np.abs(freq[None, :] / hz - target[:, None])
        present = distance < np.clip(.035 * mode[:, None], .08, .37)
        level = gain[None, :] * present
        choice = np.argmax(level, axis=1)
        pitch = (freq[choice] / (hz * mode)) ** 2
        error = (pitch - X @ scale) * 850
        weight = level.max(axis=1) / np.hypot(1., error) / (1 + .04 * mode) ** 2
        # A slight pull towards a flexible string if the treble contains
        # only one identifiable partial.
        normal = X.T @ (weight[:, None] * X) + np.diag([.0001, .0005])
        scale = np.linalg.solve(normal, X.T @ (weight * pitch) + [.0001, .00000005])
        scale = np.clip(scale, [.94, 0], [1.05, .003])
    return np.sqrt(scale[0]), scale[1] / scale[0]


def falloff(x, rate, hz):
    """Joint robust fit of the two string polarizations' decay rates.

    Use peak-smoothed energy at log-spaced times to keep the start and
    late decay in balance. Do not chase a beat minimum or the room floor.
    """
    size = round(rate * np.clip(2 / hz, .006, .035))
    env = db(envelope(x, size))
    top = np.argmax(env[:max(2, round(.06 * rate / size))])
    t = np.arange(len(env) - top) * size / rate
    curve = env[top:] - env[top]
    noise = np.median(curve[-max(4, len(curve) // 9):])
    mask = (t < 5.5) & (curve > max(-52., noise + 7))
    if mask.sum() < 3:
        raise ValueError("No usable ring after the pluck")
    times = np.geomspace(.006, t[mask][-1], 32)
    y = np.interp(times, t[mask], curve[mask])
    loss = np.geomspace(1.35, 130., 34)
    fast = np.geomspace(5., 450., 38)
    share = np.linspace(.05, .95, 19)
    a, b, s = np.meshgrid(fast, loss, share, indexing="ij")
    keep = a >= 1.6 * b
    a, b, s = [v[keep] for v in (a, b, s)]
    late = 10 ** (-b[:, None] * times / 20.0)
    early = 10 ** (-a[:, None] * times / 20.0)
    estimate = db((1 - s[:, None]) * early + s[:, None] * late)
    prior = .032 * np.log(a / (6 * b)) ** 2 + .13 * (s - .48) ** 2
    cost = np.mean(np.hypot(2, estimate - y), axis=1) + prior
    best = np.argmin(cost)
    return a[best], b[best], s[best]


def coupling(x, rate, hz, stiff):
    """Project the release onto candidate modes, fit a short drive law.

    Resolve the seven lowest modes and their relative losses. The rest
    use octave power and a cap on odd/even asymmetry.
    """
    n = np.arange(1, min(45, int(14800 / hz) + 1), dtype=float)
    f = n * hz * np.sqrt(1. + stiff * (n ** 2 - 1))
    n, f = n[f < 17800], f[f < 17800]
    win = round(rate * np.clip(3.7 / hz, .012, .085))
    normalized = np.arange(win) / rate
    w = np.hanning(win)
    kernel = np.exp(-2j * np.pi * f[:, None] * normalized) * w * 2 / w.sum()
    starts = np.round(np.arange(0, .068, .006) * rate).astype(int)
    amp = np.array([rms(kernel @ x[i:i + win], axis=1) for i in starts])
    measured = np.quantile(amp, .80, axis=0)
    # Take the very short-lived modes of the wire strings into account.
    levels = db(.72 * measured + .28 * np.max(amp, axis=0))
    levels = np.maximum(-65., levels - np.max(levels))
    odds = n % 2 == 1
    penalty = 0.
    if len(n) >= 9:
        even = np.flatnonzero(~odds & (n >= 4) & (n <= min(14, len(n) - 1)))
        penalty = np.clip(np.median(.5 * (levels[even-1] + levels[even+1]) - levels[even]), -3, 18)
    groups = []
    for center in (7., 14., 28.):
        which = (n >= max(8., center / 1.4)) & (n < center * 1.4)
        if not np.any(which):
            groups.append(max(-68., groups[-1] - 13.) if groups else -55.)
        else:
            corrected = levels[which] + penalty * (~odds[which])
            groups.append(db(rms(10 ** (corrected / 20.0))))
    low = np.pad(levels[:7], (0, max(0, 7 - len(levels))), constant_values=-62.)
    # A weakly coupled direction can outlive the strongest partial. Its
    # share is set by the departure from the *common* decay of the note.
    t = min(.36, 180. / hz)
    idx = np.round(rate * np.linspace(t * .79, t * 1.22, 11)).astype(int)
    ringing = np.array([rms(kernel @ x[i:i + win], axis=1) for i in idx])
    late = np.percentile(ringing, 75, axis=0)
    shift = db(late / np.maximum(measured, 1e-10)) - db(rms(late) / rms(measured))
    weight = np.minimum(1., measured / (np.max(measured) * .04))
    weight *= np.clip((1.6 - f / 1450.), 0., 1.)
    keep = np.pad((weight * np.clip(shift, -13, 11))[:7], (0, max(0, 7-len(levels))))
    return [*low, *groups, penalty, *keep]


def impact(x, rate, hz):
    """Energy below the string's fundamental from the board's first kick."""
    n = round(.047 * rate)
    freqs = np.fft.rfftfreq(n, d=1 / rate)
    mag = np.fft.rfft(x[:n] * np.hanning(n)[:, None], axis=0)
    power = (np.abs(mag) ** 2).sum(axis=1)
    tones = (freqs > 80) & (freqs < min(.83 * hz, 1440))
    return np.clip(db(np.sqrt(power[tones].sum() / power.sum())), -39, -4)


def contact(x, rate, hz):
    """Relative strength of the short, non-tonal finger release."""
    n = round(rate * .015)
    z = x[:n * 6].reshape(6, n, 2)
    power = np.abs(np.fft.rfft(z * np.hanning(n)[None, :, None], axis=1)) ** 2
    f = np.fft.rfftfreq(n, 1. / rate)
    distance = np.abs(f - np.round(f / hz) * hz)
    mask = (f > 2200) & (f < 12400) & (distance > min(.21 * hz, 210))
    early = np.max(power[:2, mask].sum(axis=(1, 2)))
    later = np.mean(power[3:, mask].sum(axis=(1, 2)))
    return np.clip(db(np.sqrt(max(1e-16, early - later) / power.sum(axis=(1, 2)).max())), -48, -7)


def fit(root):
    anchors = []
    for key, nominal, x, rate in notes(root, "Harp"):
        width = round(rate * .003)
        env = envelope(x, width)[:120]
        start = np.argmax(env > .105 * env.max())
        x = x[start * width:]
        tuning, stiff = stiffness(x, rate, nominal)
        hz = nominal * tuning
        early, late, mix = falloff(x, rate, hz)
        anchors.append([key, 1200 * np.log2(tuning), 1e6 * stiff, early, late, mix,
                        contact(x, rate, hz), impact(x, rate, hz), *coupling(x, rate, hz, stiff)])
    data = np.asarray(anchors)
    if data.shape != (23, 26):
        raise ValueError("Expected the 23 single-note harp recordings")
    # A new string shares a board with its neighbours. Regularize the
    # single-velocity fits without smoothing across the change of material.
    for first, last in [(0, 5), (5, 15), (15, 23)]:
        group = data[first:last]
        w = np.exp(-.5 * ((group[:, 0, None] - group[:, 0]) / 4.6) ** 2)
        w /= w.sum(axis=1, keepdims=True)
        for i in range(1, data.shape[1]):
            share = .4 if i in (2, 3, 4, 5, 6) else .20
            group[:, i] += share * (w @ group[:, i] - group[:, i])
    return data


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("root", type=Path, help="VSCO CE folder containing Harp.sfz")
    rows = fit(cli.parse_args().root)
    print("// SPDX-License-Identifier: MIT\n// Copyright (c) 2026 Supple Audio")
    print("// Fitted by fit/fit.py. One knot per measured string.\n// clang-format off")
    print(table("law", rows[:, :8], "Key, cents, stiffness (ppm), two losses (dB/s), slow share, contact and impact (dB)."))
    print(table("drive", rows[:, 8:19], "Seven modal couplings, three register levels and even-mode loss (dB)."))
    print(table("hold", rows[:, 19:], "Excess sustain of the two directions combined (dB)."), end="")
    print("// clang-format on")


if __name__ == "__main__":
    main()
