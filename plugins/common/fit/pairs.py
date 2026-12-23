# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Prepare repeatable, optionally blind comparisons with the native instrument."""

import argparse
from collections import defaultdict
import csv
from fnmatch import fnmatchcase
from fractions import Fraction
import json
import math
from pathlib import Path
import random
import sys
import tempfile

import numpy as np
from scipy.signal import resample_poly
import soundfile as sf

from banks import FAMILIES, trials

RATE = 48000
PLUGINS = Path(__file__).resolve().parents[2]


def read(path, seconds, offset=0, tune=0):
    """Keep the first contact and correct any declared cents at the source."""
    with sf.SoundFile(path) as f:
        f.seek(offset)
        x = f.read(round((seconds + .7) * f.samplerate), always_2d=True)
        if len(x) < f.samplerate * .02 or x.shape[1] not in (1, 2) or not np.isfinite(x).all():
            raise ValueError(f"Bad microphone take {path}")
        ratio = Fraction(RATE / (f.samplerate * 2 ** (tune / 1200))).limit_denominator(512)
        if ratio != 1:
            x = resample_poly(x, ratio.numerator, ratio.denominator, axis=0)
    if x.shape[1] == 1:
        x = x.repeat(2, axis=1)
    # Never trigger on a mono sum. Even on a quiet note the two sides of
    # a stereo pair can start with opposite polarity.
    power = np.mean(x ** 2, axis=1)
    ms = RATE // 1000
    p = power[:len(power) // ms * ms].reshape(-1, ms).mean(axis=1)
    if p.max() < 1e-14:
        raise ValueError(f"Silent take {path}")
    first = int(np.argmax(p > p.max() * 1e-4)) * ms
    return np.pad(x[max(0, first - 10 * ms):], ((max(0, 10 * ms - first), 0), (0, 0)))


def response(sandbox, plugin, trial, seconds, change):
    length = min(seconds, trial.hold or seconds)
    note = dict(key=trial.key, velocity=trial.velocity, start_s=0, length_s=length)
    args = dict(plugin=str(plugin.resolve()), sample_rate=RATE, signals=["notes"], notes=[note],
                seconds=seconds, save=True, patch=dict(params={**trial.params, **change}))
    if trial.group.endswith("-expressive") and "pressure" not in change:
        from measure import swell
        args["automation"] = swell(length)
    result = sandbox.exec(dict(command="dsp.test", args=args))
    failures = [s for s in result.get("problems", []) if not s.startswith("still sounding")]
    if failures:
        raise ValueError(f"{trial.group} {trial.key}: {failures}")
    return read(result["signals"][0]["path"], seconds)


def db(power):
    return 10 * math.log10(max(1e-14, power))


def profile(x):
    """Measure the contact, body and decay at the same times on both takes."""
    level = np.mean(x * x)
    power = np.mean(x ** 2, axis=1)
    ms = RATE // 1000
    contour = power[:len(power) // (5 * ms) * (5 * ms)].reshape(-1, 5 * ms).mean(axis=1)
    # Fixed short frames give the attack the same weight per unit time
    # as the middle. A single long Hann window can hide it completely.
    size = min(2048, len(x))
    blocks = np.lib.stride_tricks.sliding_window_view(x, size, axis=0)[::size // 4]
    spectrum = abs(np.fft.rfft(blocks * np.hanning(size))) ** 2
    hz = np.fft.rfftfreq(size, 1 / RATE)
    weights = spectrum.sum(axis=(0, 1))
    centre = np.sum(hz * weights) / max(1e-15, weights.sum())
    a = round(.09 * RATE)
    return dict(crest_db=db(np.max(x * x) / level),
                rise_ms=5 * int(np.argmax(contour > contour.max() * .36)),
                attack_db=db(np.mean(power[:a]) / level),
                tail_db=db(np.mean(power[-len(power) // 4:]) / level),
                centre_hz=centre,
                treble_db=db(weights[hz > 4200].sum() / max(1e-15, weights.sum())),
                side_db=db(np.mean((x[:, 0] - x[:, 1]) ** 2) * .25 / level))


def match(a, b):
    """Apply one common headroom limit after matching the two channel powers."""
    a, b = (x / np.sqrt(np.mean(x * x)) for x in (a, b))
    scale = min(.10, .9 / max(np.max(abs(a)), np.max(abs(b))))
    fade = min(RATE // 16, len(a) // 4)
    window = .5 + .5 * np.cos(np.linspace(0, np.pi, fade))
    for x in (a, b):
        x[-fade:] *= window[:, None]
    return a * scale, b * scale


def choose(cases, count, seed):
    # A loud dynamic may have ten takes while a soft one has only one.
    # Sample distinct key/velocity cells before selecting a performance.
    cells = defaultdict(list)
    for t in cases:
        cells[t.key, t.velocity].append(t)
    keys = sorted(cells)
    if count > 0 and len(keys) > count:
        keys = [keys[int((i + .5) * len(keys) / count)] for i in range(count)]
    rng = random.Random(seed)
    for key in keys:
        yield rng.choice(cells[key])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path, help="folder of source banks")
    parser.add_argument("instrument", choices=FAMILIES)
    parser.add_argument("--group", action="append", help="playing condition or glob, repeatable")
    parser.add_argument("--key", type=int, action="append", help="only this MIDI key number")
    parser.add_argument("--list", action="store_true", help="list the available groups and key ranges")
    parser.add_argument("--count", type=int, default=4, help="cells per group, zero for all")
    parser.add_argument("--seconds", type=float, default=1.75)
    parser.add_argument("--seed", type=int, default=57, help="choose among alternate takes")
    parser.add_argument("--blind", type=int, help="shuffle A/B order with this seed")
    parser.add_argument("--build", type=Path, default=Path("build/dev"))
    parser.add_argument("--sandbox", type=Path, help="path of the sandbox executable")
    parser.add_argument("--params", default="{}", help="JSON parameter overrides for the model")
    parser.add_argument("--out", type=Path, help="new folder for local listening WAVs and answer key")
    args = parser.parse_args()
    if args.count < 0 or not .25 <= args.seconds <= 8:
        parser.error("choose a non-negative count and 0.25 to 8 seconds")
    groups = defaultdict(list)
    for t in trials(args.root, args.instrument):
        if args.key and t.key not in args.key:
            continue
        if not args.group or any(fnmatchcase(t.group, p) for p in args.group):
            groups[t.group].append(t)
    if not groups:
        parser.error("no recordings for this choice")
    if args.list:
        for label, items in sorted(groups.items()):
            keys = {t.key for t in items}
            print(f"{label:23} {min(keys):3}-{max(keys):3}  {len(items):4} takes")
        return
    if not args.out:
        parser.error("choose a new directory with --out")
    change = json.loads(args.params)
    if not isinstance(change, dict):
        parser.error("--params takes a JSON object")
    plugin = args.build / "plugins/clap" / (args.instrument.capitalize() + ".clap")
    exe = args.sandbox
    if not plugin.exists() or not exe or not exe.is_file():
        parser.error("build the plug-in and pass the executable with --sandbox")
    sys.path.insert(0, str(PLUGINS / "stock/response"))
    from harness import Sandbox

    args.out.mkdir(parents=True, exist_ok=False)
    order = random.Random(args.blind)
    with tempfile.TemporaryDirectory(dir=args.out.resolve()) as work, \
            (args.out / "answers.csv").open("w", newline="", encoding="utf-8") as stream:
        sandbox = Sandbox(exe.resolve(), work)
        writer = None
        for name, cases in sorted(groups.items()):
            for index, trial in enumerate(choose(cases, args.count, args.seed), 1):
                a = read(trial.file, args.seconds, trial.offset, trial.tune)
                b = response(sandbox, plugin, trial, args.seconds, change)
                length = min(len(a), len(b), round(args.seconds * RATE))
                a, b = a[:length], b[:length]
                first = args.blind is None or order.getrandbits(1)
                file = f"{name}-{index:03}.wav"
                row = dict(pair=file, recording="A" if first else "B", key=trial.key,
                           velocity=round(trial.velocity, 4), seconds=round(length / RATE, 4),
                           source=trial.file.relative_to(args.root),
                           model=json.dumps({**trial.params, **change}, sort_keys=True))
                for who, x in (("recording", a), ("model", b)):
                    for metric, value in profile(x).items():
                        row[f"{who}_{metric}"] = round(value, 3)
                if writer is None:
                    writer = csv.DictWriter(stream, fieldnames=list(row))
                    writer.writeheader()
                writer.writerow(row)
                a, b = match(a, b)
                pause = np.zeros((round(RATE * .3), 2))
                clips = (a, pause, b) if first else (b, pause, a)
                sf.write(args.out / file, np.concatenate(clips), RATE, subtype="PCM_24")
            print(name, flush=True)


if __name__ == "__main__":
    main()
