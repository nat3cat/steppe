# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Measure differences between partials on the same bass string."""

import argparse
from pathlib import Path
from tempfile import TemporaryDirectory

import numpy as np
from scipy.signal import find_peaks

from compare import identities
from measure import comb, db, frequencies, read, render, spectrum, takes


def spread(rows):
    """How much more quickly do some prominent partials fade than others?"""
    result = {}
    keys = rows["key"]
    modes, level = rows["modes"], rows["env"]
    for j, name in enumerate(identities(rows)):
        if keys[j] >= 43:
            continue
        hot = modes[j, 1] > level[j, 1] - 36
        drop = modes[j, 1, hot] - modes[j, 3, hot]
        if len(drop) >= 3 and np.all(np.isfinite(drop)):
            result[name] = np.ptp(np.percentile(drop, [10, 90]))
    return result


def peak_pair(path, key, partial):
    """Look for 2f of a bending mode at f, away from any bending mode."""
    x, rate = read(path)
    cents, b = comb(x, rate, key)
    f = 440 * 2 ** ((key - 69 + cents / 100) / 12)
    expected = frequencies(f, b, np.arange(1, 2 * partial + 2))
    window = x[round(.055 * rate):round(.94 * rate)]
    hz, power = spectrum(window, rate, 1 << (len(window) * 3 - 1).bit_length())
    peaks = find_peaks(power)[0]

    def near(centre, radius):
        mask = peaks[abs(hz[peaks] - centre) < radius]
        if mask.size:
            return mask[power[mask].argmax()]
        return None

    parent = near(expected[partial - 1], min(.18 * f, 1.6 + .0048 * expected[partial - 1]))
    if parent is None:
        return "missing bending peak"
    target = 2 * hz[parent]
    if np.min(abs(expected - target)) < max(8., .009 * target):
        return "overlapping bending peaks"
    child = near(target, 1.5)
    if child is None:
        return "no distinct double"
    level = db(power[child] / power[parent])
    return f"{hz[parent]:7.2f} Hz   {hz[child]:7.2f} Hz   {level:+6.1f} dB"


def main(args):
    with np.load(args.source) as original, np.load(args.model) as model:
        a, b = spread(original), spread(model)
    if not b or not b.keys() <= a.keys():
        raise SystemExit("Supply the full recording cache and the corresponding model cache.")
    print("Spread in loss from 24–170 ms to 660–1020 ms")
    print("frame      strikes    source     model")
    for piano in ("grand", "old", "studio"):
        keys = [k for k in b if k[0] == piano]
        if keys:
            left, right = (np.median([d[k] for k in keys]) for d in (a, b))
            print(f"{piano:8}   {len(keys):6}  {left:6.2f} dB {right:6.2f} dB")

    chosen = next((t for t in takes(args.root)
                   if (t.piano, t.key, t.velocity) == ("grand", 36, 116 / 127)), None)
    if chosen is None:
        raise SystemExit("Missing layer 15 of C2 in the grand piano recordings.")
    print("Grand C2, layer 15, partial 13 and its double")
    print("source   ", peak_pair(chosen.file, 36, 13))
    with TemporaryDirectory(dir=args.model.parent) as work:
        print("model    ", peak_pair(render(chosen, args, work), 36, 13))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path, help="parent of the extracted libraries")
    parser.add_argument("source", type=Path, help="measurement cache of the recordings")
    parser.add_argument("model", type=Path, help="measurement cache of the plug-in")
    parser.add_argument("--sandbox", type=Path, required=True)
    parser.add_argument("--plugin", type=Path, required=True)
    main(parser.parse_args())
