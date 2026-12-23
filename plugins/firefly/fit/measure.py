# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Estimate the action and pickup of each take in Greg Sullivan's E-Pianos.

Pass --sandbox, --plugin and --work together to compare the same notes with
the built instrument. See docs/specs/firefly.md and the adjacent README.
"""

import argparse
from dataclasses import dataclass
from pathlib import Path
import re
import sys
from tempfile import TemporaryDirectory

import numpy as np
from scipy import fft, optimize, signal
import soundfile as sf


def align(x):
    # Offsets in the map remove padding but leave different amounts of lead-in.
    return x[np.argmax(abs(x) > 0.07 * np.max(abs(x))):]


@dataclass
class Take:
    kind: str
    key: int
    layer: str
    file: Path
    offset: int
    low: int
    high: int
    quiet: int
    loud: int
    tune: int
    volume: float

    @property
    def velocity(self):
        return round((self.quiet + self.loud) / 2)

    def read(self):
        x, sr = sf.read(self.file, start=self.offset)
        return align(x), sr


def render(sandbox, plugin, params, notes, seconds, sr):
    args = dict(plugin=str(plugin), patch=dict(params=params), sample_rate=sr, seconds=seconds,
                signals=["notes"], notes=notes, save=True)
    result = sandbox.exec(dict(command="dsp.test", args=args))
    if result.get("problems"):
        raise ValueError(result["problems"])
    y, rate = sf.read(result["signals"][0]["path"], always_2d=True)
    if rate != sr:
        raise ValueError(f"Expected {sr} Hz, got {rate} Hz")
    return y[:round(sr * seconds)].mean(axis=1)


def regions(root):
    """Read only this bank's group and region conventions."""
    for sfz in sorted(root.glob("*/*.sfz")):
        stem = sfz.stem.lower()
        kind = "hammer" if stem.endswith("ep200") else {"cp80": "grand", "pianet t": "pluck"}.get(stem)
        if not kind:
            continue
        for line in sfz.read_text(encoding="utf-8").splitlines():
            if line.startswith("lovel="):
                lo = int(line.split("=")[1])
            elif line.startswith("hivel="):
                hi = int(line.split("=")[1])
            elif line.startswith("group_label="):
                layer = line.split("=")[1].lower()
            elif line.startswith("<region>"):
                region = dict(re.findall(r"(\w+)=(\S+)", line))
                name = region["sample"].replace("$EXT", "flac")
                path = sfz.parent / "Samples" / name
                key = int(region.get("pitch_keycenter", name.split("_")[0]))
                yield Take(kind, key, layer, path, int(region.get("offset", 0)),
                           int(region["lokey"]), int(region["hikey"]), lo, hi,
                           int(region.get("tune", 0)), float(region.get("volume", 0)))


def db(x):
    return 20 * np.log10(np.maximum(1e-10, abs(x)))


def spectrum(x, sr):
    n = fft.next_fast_len(4 * len(x))
    window = np.hanning(len(x))
    return fft.rfftfreq(n, 1 / sr), fft.rfft(x * window, n) * (2 / window.sum())


def peaks(x, sr):
    hz, y = spectrum(x, sr)
    idx, _ = signal.find_peaks(abs(y), height=np.max(abs(y)) * 0.001)
    a, b, c = db(y[idx - 1]), db(y[idx]), db(y[idx + 1])
    shift = 0.5 * (a - c) / (a + c - 2 * b)
    level = b - 0.25 * (a - c) * shift
    order = np.argsort(-level)
    return (idx + shift)[order] * hz[1], level[order]


def wire(x, sr, f):
    """Fit one stiffness to the stretch of as many of the first 12 modes as resolve."""
    freq, level = peaks(x[:int(sr * (0.24 + 60 / f))], sr)
    fundamental = freq[abs(freq / f - 1) < 0.04][0]
    h = np.arange(2, 13)
    b = np.geomspace(0.00005, 0.04, 900)[:, None]
    predicted = fundamental * h * np.sqrt((1 + b * h * h) / (1 + b))
    error = 1200 * np.log2(predicted[:, :, None] / freq[:30])
    strength = np.clip((level[:30] - level[0] + 48) / 22, 0, 1)
    # A missing partial or an unrelated peak mustn't outweigh several good matches.
    score = np.max(strength / (1 + (error / 3) ** 2), axis=2).sum(axis=1)
    return fundamental, b[np.argmax(score), 0] if max(score) > 0.4 else np.nan


H = np.arange(1, 17)
THETA = 2 * np.pi * np.arange(256) / 256
PROJECT = np.cos(THETA[:, None] * H) * H * (2 / len(THETA))


def load(freq, hammer):
    """Approximate pole locations from relative harmonic phase across the keyboard."""
    s = 1j * freq
    if hammer:
        return (s / (s + 31.5)) ** 3 / (1 + s / 5386) / (1 + s / 2072 / 0.333 + (s / 2072) ** 2)
    return s / (s + 32) / (1 + s / 1000 / 0.714 + (s / 1000) ** 2)


def reed_windows(x, sr, f, hammer):
    length = round(sr * max(8 / f, 0.07))
    window = np.hanning(length)
    seconds = np.arange(length) / sr
    for t in (0.008, 0.075, 0.2, 0.4, 0.7, 1.1, 1.6, 2.2, 3, 4.4, 6, 8):
        start = round(t * sr)
        clip = x[start:start + length]
        if len(clip) != length or np.max(abs(clip)) < 0.001:
            break
        # The fundamental can almost disappear as the tip crosses a lip.
        strong = peaks(clip, sr)[0][0]
        f1 = strong / max(1, round(strong / f))
        if abs(1200 * np.log2(f1 / f)) > 35:
            continue
        y = (clip * window) @ np.exp(-2j * np.pi * f1 * seconds[:, None] * H) * (2 / window.sum())
        response = load(f1 * H, hammer)
        phase = np.angle(y / response) - np.pi / 2
        angle = phase - H * phase[0]
        # On removing the load and the unknown phase, each sine has just a sign.
        weight = (abs(y) / np.max(abs(y))) ** 0.55
        delta = optimize.least_squares(lambda d: weight * np.sin(angle - H * d), [0], bounds=(-0.5, 0.5))
        signed = abs(y) * np.sign(np.cos(angle - H * delta.x[0]))
        yield t + length / (2 * sr), f1, signed, abs(response)


def reed(x, sr, f, take):
    """Fit one decaying motion and a fixed pickup across the life of a note."""
    hammer = take.kind == "hammer"
    times, freqs, observed, loaded = map(np.array, zip(*reed_windows(x, sr, f, hammer)))
    weights = np.sqrt((0.015 + np.linalg.norm(observed, axis=1)[:, None]) * (0.07 + abs(observed)))

    def lip(z):
        field = 1 / (1 + z * z)
        return field + 0.05 * field ** 3

    def residual(params):
        travel, offset, loss, gain, rim = params
        amp = travel * np.exp(-loss * times[:, None])
        if hammer:
            z = amp * np.cos(THETA) - offset
            capacitance = lip(z) + rim * lip((z - 1.48) / 1.88)
            voltage = capacitance @ PROJECT
            prior = [0.4 * (rim - 0.55), 0.45 * (offset - 0.8)]
        else:
            b = amp / (np.hypot(1, amp) + 1)
            voltage = 2 * b ** H * np.tile([1, offset, -1, -offset], len(H) // 4)
            prior = [1.2 * (offset - 1.38), rim - 0.55]
        return np.r_[((gain * voltage * loaded - observed) / weights).ravel(), prior]

    speed = take.velocity / 127
    travel = np.interp(take.key, [30, 55, 84], [8, 4.5, 0.5]) * speed
    start = [travel, 0.85 if hammer else 1.38, 0.2 + (take.key - 29) * 0.02, 0.2, 0.55]
    bounds = ([0.01, 0.15, 0.01, 0.001, 0.15], [16, 3, 12, 10, 1.6])
    fit = optimize.least_squares(residual, start, bounds=bounds, loss="soft_l1", f_scale=0.25)
    travel, offset, loss, _, rim = fit.x
    row = (freqs[0], travel, loss, offset)
    return (*row, rim) if hammer else row


def measures(x, sr, f):
    def level(start, end):
        clip = x[round(start * sr):round(end * sr)]
        return db(np.sqrt(np.mean(clip * clip))) if len(clip) else np.nan

    hz, y = spectrum(x[round(0.015 * sr):round(0.19 * sr)], sr)
    power = abs(y) ** 2
    centroid = np.dot(hz, power) / power.sum()
    freq, _ = peaks(x[:int(sr * min(1.5, 0.23 + 48 / f))], sr)
    f1 = freq[abs(freq / f - 1) < 0.05]
    pitch = 1200 * np.log2(f1[0] / f) if len(f1) else np.nan
    body = level(0.035, 0.16)
    return np.array([pitch, 12 * np.log2(centroid), level(0, 0.012) - body,
                     level(0.38, 0.63) - body, level(0.95, 1.2) - body])


def report(args, sandbox=None):
    mapping = list(regions(args.bank))
    # Repeated regions play across the keyboard but count only once in the fit.
    bank = {}
    for take in mapping:
        bank.setdefault(take.file, take)
    for kind in args.mechanism or ["hammer", "pluck", "grand"]:
        group = [t for t in bank.values() if t.kind == kind and t.layer != "release"]
        if not group:
            raise ValueError(f"No {kind} regions in {args.bank}")
        print(f"{kind} ({len(group)} attacks)")
        if args.rows:
            title = "         B" if kind == "grand" else "    travel    loss/s    offset"
            print("key layer        Hz" + title + ("       rim" if kind == "hammer" else ""))
        differences = []
        for take in group:
            x, sr = take.read()
            f = 440 * 2 ** ((take.key - 69) / 12)
            if args.rows:
                row = wire(x, sr, f) if kind == "grand" else reed(x, sr, f, take)
                print(f"{take.key:3} {take.layer:5}", " ".join(f"{v:9.5g}" for v in row))
            if sandbox:
                note = dict(key=take.key, velocity=take.velocity / 127, start_s=0, length_s=1.6)
                y = align(render(sandbox, args.plugin, dict(mechanism=kind, width=0), [note], 1.65, sr))
                differences.append((take.key, abs(measures(y, sr, f) - measures(x, sr, f))))
        if differences:
            print("median absolute error by key and count")
            print(" " * 13 + "      cents centroid(st)  attack(dB)    0.5s(dB)    1.1s(dB)")
            for low, high in [(0, 49), (50, 66), (67, 127), (0, 127)]:
                rows = np.array([d for key, d in differences if low <= key <= high])
                medians = np.nanmedian(rows, axis=0)
                print(f"{low:3}-{high:3} ({len(rows):2})", " ".join(f"{v:11.2f}" for v in medians))
        if args.rows and kind == "pluck":
            print("key return (Hz)")
            for take in bank.values():
                if take.kind == kind and take.layer == "release":
                    x, sr = take.read()
                    print(f"{take.key:3} {peaks(x, sr)[0][0]:9.1f}")
        if args.passage:
            from passage import reference, score, summary
            notes, seconds = score()
            original = reference([t for t in mapping if t.kind == kind], notes, seconds, 44100)
            model = render(sandbox, args.plugin, dict(mechanism=kind), notes, seconds, 44100)
            print("passage, recordings ", summary(original, 44100))
            print("passage, instrument ", summary(model, 44100))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("bank", type=Path)
    parser.add_argument("--mechanism", action="append", choices=["hammer", "pluck", "grand"])
    parser.add_argument("--rows", action="store_true", help="print the individual pickup and string fits")
    parser.add_argument("--passage", action="store_true", help="also compare the syncopated phrase")
    parser.add_argument("--sandbox", type=Path)
    parser.add_argument("--plugin", type=Path)
    parser.add_argument("--work", type=Path)
    args = parser.parse_args()
    if not any((args.sandbox, args.plugin, args.work, args.passage)):
        args.rows = True
        report(args)
        return
    if not all((args.sandbox, args.plugin, args.work)):
        parser.error("give --sandbox, --plugin and --work together")
    sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "stock" / "response"))
    sys.dont_write_bytecode = True
    from harness import Sandbox
    args.plugin = args.plugin.resolve()
    args.work.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(dir=args.work.resolve()) as folder:
        report(args, Sandbox(args.sandbox.resolve(), folder))


if __name__ == "__main__":
    main()
