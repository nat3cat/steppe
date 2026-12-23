# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Measure the same strokes in a local VSCO 2 CE library or in Canopy."""

import argparse
import math
import re
from collections import defaultdict
from pathlib import Path

import numpy as np
import soundfile as sf
from scipy.fft import rfft, rfftfreq


SOURCES = {
    "solo": ("SViolin", "Vib"),
    "violin": ("ViolinEns", "SusVib"),
    "viola": ("ViolaEns", "SusVib"),
    "cello": ("CelloEns", "SusVib"),
    "bass": ("Contrabass", "SusVB"),
}
STROKES = ("arco", "pizzicato", "spiccato", "tremolo")
DYNAMIC = (0.35, 0.87)


def library(root):
    """Use sounding pitch from the maps. The file names use two octave conventions."""
    for part, (stem, sustained) in SOURCES.items():
        for style, suffix in zip(STROKES, (sustained, "Pizz", "Spic", "Trem")):
            text = (root / (stem + suffix + ".sfz")).read_text(encoding="utf-8-sig")
            directory = root / re.search(r"default_path=(.*)", text)[1].strip().replace("\\", "/")
            for region in text.split("<region>")[1:]:
                props = dict(re.findall(r"(\w+)=(\S+)", region))
                key = int(props["pitch_keycenter"])
                layer = int(int(props["hivel"]) > 64)
                yield (part, style, layer, key), directory / props["sample"]


def db(power):
    return 10 * np.log10(np.maximum(power, 1e-18))


def spectrum(x, rate):
    """Both microphones contribute power, even when their pressures cancel."""
    window = np.hanning(len(x))
    length = 1 << math.ceil(math.log2(len(x)) + 1)
    p = abs(rfft(window[:, None] * x, n=length, axis=0)) ** 2
    return rfftfreq(length, 1 / rate), 2 * p.mean(axis=1) / (length * np.sum(window**2))


def pitches(x, rate, expected):
    """Find instantaneous pitch from peaks near the first eight harmonics."""
    hop = round(rate * 0.006)
    win = round(rate * min(0.125, max(0.047, 7 / expected)))
    nfft = 1 << math.ceil(math.log2(win) + 1)
    frames = np.lib.stride_tricks.sliding_window_view(x, win)[::hop]
    spec = abs(rfft(frames * np.hanning(win), n=nfft, axis=1)) ** 2
    center = expected * nfft / rate
    lo = np.arange(1, 9) * center
    p = np.zeros((len(frames), len(lo)))
    w = np.zeros_like(p)
    idx = np.arange(len(frames))
    for h, at in enumerate(lo):
        start = math.floor(0.957 * at)
        end = math.ceil(1.045 * at)
        if end >= spec.shape[1] - 1:
            break
        j = np.argmax(spec[:, start:end], axis=1) + start
        left, mid, right = (db(spec[idx, j + d]) for d in (-1, 0, 1))
        frac = np.clip(0.5 * (right - left) / np.maximum(2 * mid - left - right, 1e-10), -0.5, 0.5)
        p[:, h] = 1200 * np.log2((j + frac) / at)
        w[:, h] = spec[idx, j]
    return (w * p).sum(axis=1) / np.maximum(w.sum(axis=1), 1e-15), hop / rate


def modulation(curve, dt, low, high):
    x = (curve - np.mean(curve)) * np.hanning(len(curve))
    f = rfftfreq(4096, dt)
    band = (f >= low) & (f < high)
    p = abs(rfft(x, n=4096)) ** 2
    if p.sum() < 1e-14:
        return 0.0, 0.0
    return f[band][p[band].argmax()], 100 * p[band].sum() / p.sum()


def motion(path, key):
    """Sustained motion, excluding the attack and the end of the shortest take."""
    data, rate = sf.read(path, always_2d=True)

    def level(first, last):
        part = data[round(rate * first):round(rate * last)]
        return db(np.mean(part ** 2))

    established = level(2, 5.8)
    catch = level(0, .05) - established
    draw = level(.2, .35) - established
    swell = level(.65, 1.15) - established
    data = data[round(rate * .45):round(rate * 5.8)]
    hop = round(rate * .01)
    length = 5 * hop
    frames = np.lib.stride_tricks.sliding_window_view(data, length, axis=0)[::hop]
    spec = abs(rfft(frames * np.hanning(length), axis=2)) ** 2
    f = rfftfreq(length, 1 / rate)
    power = spec.mean(axis=1)
    total = power.sum(axis=1)
    centers = (power @ f) / total
    high = db(power[:, f > 2500].sum(axis=1) / total)
    f0 = 440 * 2 ** ((key - 69) / 12)
    cents, step = pitches(data.mean(axis=1), rate, f0)
    pulse, share = modulation(cents, step, 3.5, 8)
    return dict(catch=catch, draw=draw, swell=swell,
                level=np.std(db(total)), color=100 * np.std(centers) / np.mean(centers),
                treble=np.std(high), wand=np.std(cents), vib=pulse, vshare=share)


def features(path, style, key):
    data, rate = sf.read(path, always_2d=True)
    f0 = 440 * 2 ** ((key - 69) / 12)
    hop = round(rate * 0.005)
    data = data[:round(rate * 2.65)]
    energy = (data[:len(data) // hop * hop] ** 2).reshape(-1, hop * data.shape[1]).mean(axis=1)
    env = db(np.convolve(energy, np.ones(5) / 5, mode="same"))
    short = style in ("pizzicato", "spiccato")
    peak = np.max(env[:140]) if short else np.percentile(env[45:275], 75)
    t = np.arange(len(env)) * (hop / rate)

    def rise(threshold):
        hits = np.flatnonzero(env >= peak + threshold)
        return hits[0] if len(hits) else len(env) - 1

    start = rise(-26)
    top = rise(-3)
    fall = np.flatnonzero((env < peak - 20) & (t > t[top]))
    end = fall[0] if len(fall) else len(t) - 1
    a, b = (t[start], t[start] + (0.12 if style == "pizzicato" else 0.19)) if short else (0.3, 1.55)
    clip = data[round(a * rate):round(b * rate)]
    f, p = spectrum(clip, rate)
    p[f < 30] = 0
    total = p.sum()
    m = clip.mean(axis=1)
    side = clip - m[:, None]
    high = p[f >= 3000].sum()
    line = {}
    line["dB"] = db(total)
    line["start"] = 1000 * t[start]
    line["t3"] = 1000 * t[top]
    line["rise"] = 1000 * (t[top] - t[start])
    line["t20"] = 1000 * (t[end] - t[top])
    line["side"] = db(np.mean(side**2) / np.mean(m**2))
    line["cent"] = np.dot(p, f) / total
    line["high"] = db(high / total)
    line["crest"] = db(np.max(clip**2) / total)
    if not short:
        line["flutter"] = np.std(env[60:310])
        curve, dt = pitches(m, rate, f0)
        line["bias"] = np.median(curve)
        line["wand"] = np.std(curve)
        line["vib"], line["vshare"] = modulation(curve, dt, 3.5, 8)
        line["bow"], line["bshare"] = modulation(env[50:400], hop / rate, 6, 18)
    else:
        line["tail"] = np.median(env[top+24:top+30]) - peak
    n = np.round(f / f0).astype(int)
    mask = (n > 0) & (np.abs(f - n * f0) < np.minimum(0.4 * f0, 0.031 * f + 2 / (b - a)))
    harmonics = np.bincount(n[mask], weights=p[mask], minlength=65)[:65]
    line["fund"] = db(harmonics[1] / total)
    line["resid"] = db(np.maximum(total - p[mask].sum(), 1e-18) / total)
    return line, harmonics


def report(entries):
    rows = defaultdict(list)
    for (part, style, layer, key), path in entries:
        stats, _ = features(path, style, key)
        rows[style, part, layer].append(stats)
    for style in STROKES:
        columns = ["dB", "start", "t3", "rise", "side", "cent", "high", "crest", "fund", "resid"]
        if style in ("arco", "tremolo"):
            columns += ["flutter", "bias", "wand", "vib", "vshare", "bow", "bshare"]
        else:
            columns += ["t20", "tail"]
        print(f"{style:9} {'n':>2}", "".join(f"{c:>8}" for c in columns))
        for part in SOURCES:
            for layer in range(2):
                group = rows.get((style, part, layer))
                if group:
                    print(f"{part:6} {'pf'[layer]} {len(group):3}",
                          "".join(f"{np.median([r[c] for r in group]):8.2f}" for c in columns))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("library", type=Path)
    args = parser.parse_args()
    report(library(args.library))
