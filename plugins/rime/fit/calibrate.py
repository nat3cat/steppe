# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Compare a gesture across takes, using the built instrument and its public controls."""

import argparse
from collections import defaultdict
from fnmatch import fnmatchcase
import json
from pathlib import Path
import random
import sys
import tempfile

import numpy as np

PLUGINS = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(PLUGINS / "common/fit"), str(PLUGINS / "stock/response")]
from banks import trials
from harness import Sandbox
from pairs import RATE, read, response


def db(power):
    return 10 * np.log10(np.maximum(1.e-15, power))


def frames(x, seconds):
    """Resolve beats in the bass while still following changes within a stroke."""
    n = round(.192 * RATE)
    stop = min(len(x), round(seconds * RATE))
    if stop < n:
        raise ValueError("Take shorter than one analysis window")
    window = np.lib.stride_tricks.sliding_window_view(x[:stop], n, axis=0)[::n // 2]
    y = np.fft.rfft(window * np.hanning(n))
    # Adding powers instead of downmixing keeps an out-of-phase mode audible.
    power = np.sum(abs(y) ** 2, axis=1)
    energy = np.maximum(1.e-15, power.sum(axis=1))
    level = db(energy / energy.max())
    side = db(.5 * np.sum(abs(y[:, 0] - y[:, 1]) ** 2, axis=1) / energy)
    p = power / energy[:, None]
    hz = np.fft.rfftfreq(n, 1 / RATE)
    centre = np.log2(1 + p @ hz)
    treble = db(p[:, (hz >= 2100) & (hz <= 8000)].sum(axis=1))

    # A mode can move across a band boundary as the surface bends. Spread
    # its power to both neighbours before taking the Hellinger distance.
    band = np.floor(14 * np.log2(1 + hz / 85)).astype(int)
    b = np.array([np.bincount(band, row) for row in p])
    b = np.pad(b, ((0, 0), (1, 1)))
    smooth = .25 * b[:, :-2] + .5 * b[:, 1:-1] + .25 * b[:, 2:]
    smooth[:, 0] += .25 * b[:, 1]
    smooth[:, -1] += .25 * b[:, -2]
    return level, centre, treble, side, np.sqrt(smooth)


def distance(reference, generated):
    """Smaller is closer. Keep quiet tails from dominating a short gesture."""
    n = min(len(reference[0]), len(generated[0]))
    level, centre, treble, side, bands = (a[:n] for a in reference)
    l, c, t, s, b = (a[:n] for a in generated)
    shape = .5 * np.sum((bands - b) ** 2, axis=1)
    envelope = abs(np.maximum(level, -32) - np.maximum(l, -32))
    weight = np.clip(1 + level / 45, .16, 1.)
    error = (shape + .018 * envelope + .15 * np.minimum(3, abs(centre - c))
             + .012 * np.minimum(16, abs(treble - t)) + .008 * np.minimum(16, abs(side - s)))
    return float(np.average(error, weights=weight))


def propose(rng, base, scale):
    values = base.copy()
    for name, spread in (("point", 6), ("pressure", 10), ("speed", 14), ("ribbon", 13),
                         ("motion", 15), ("grain", 16), ("colour", 10), ("flex", 12),
                         ("ring", 12), ("stroke", .25 * base.get("stroke", 0))):
        if name not in base:
            continue
        low, high = {"ring": (10, 225), "stroke": (40, 6000)}.get(name, (1, 100))
        value = rng.gauss(base[name], spread * scale)
        values[name] = round(min(high, max(low, value)), 0 if name == "stroke" else 1)
    return values


def calibrate(sandbox, plugin, cases, seconds, count):
    # Alternate hits can share a key and velocity. Keep all the recordings,
    # but render the identical first strike of a fresh instance just once.
    refs = [frames(read(c.file, seconds), seconds) for c in cases]

    def cost(params):
        rendered = {}
        scores = []
        for take, ref in zip(cases, refs):
            key = take.key, take.velocity, take.hold
            if key not in rendered:
                y = response(sandbox, plugin, take, seconds, params)
                rendered[key] = frames(y, seconds)
            scores.append(distance(ref, rendered[key]))
        return sum(scores) / len(scores)

    base = cases[0].params
    if any(c.params != base for c in cases):
        raise ValueError("A velocity layer must not have its own gesture")
    rng = random.Random(cases[0].group)
    best = initial = cost(base)
    winner = base
    for i in range(count):
        scale = .12 + .88 * (1 - i / count) ** 2
        candidate = propose(rng, base if i % 4 == 0 else winner, scale)
        value = cost(candidate)
        if value < best:
            best, winner = value, candidate
    return dict(group=cases[0].group, takes=len(cases), initial=round(initial, 6),
                best=round(best, 6), params=winner)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path, help="folder of source banks")
    parser.add_argument("--sandbox", type=Path, required=True)
    parser.add_argument("--build", type=Path, default=Path("build/dev"))
    parser.add_argument("--group", action="append", help="gesture name or glob, repeatable")
    parser.add_argument("--seconds", type=float, default=5.9)
    parser.add_argument("--search", type=int, default=0, help="candidate settings per gesture")
    args = parser.parse_args()
    plugin = args.build / "plugins/clap/Rime.clap"
    if not args.sandbox.is_file() or not plugin.exists():
        parser.error("build Rime and pass the executable with --sandbox")
    if not .25 <= args.seconds <= 8 or args.search < 0:
        parser.error("choose 0.25 to 8 seconds and a non-negative search count")
    groups = defaultdict(list)
    for trial in trials(args.root, "rime"):
        if not args.group or any(fnmatchcase(trial.group, pat) for pat in args.group):
            groups[trial.group].append(trial)
    if not groups:
        parser.error("no matching gestures")
    with tempfile.TemporaryDirectory(dir=args.build.resolve()) as work:
        sandbox = Sandbox(args.sandbox.resolve(), work)
        for cases in groups.values():
            row = calibrate(sandbox, plugin, cases, args.seconds, args.search)
            print(json.dumps(row, sort_keys=True), flush=True)


if __name__ == "__main__":
    main()
