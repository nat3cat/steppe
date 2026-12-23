# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Recover broad body modes from every bowed sustain, with one scale per take."""

import argparse
from pathlib import Path

import numpy as np
from scipy.optimize import least_squares

from measure import SOURCES, db, features, library


# Radiation corner, treble roll-off, soft bow knee and starting points for
# cavity, corpus, plate and bridge modes. The fit can move each by a fraction
# of an octave. Dips have the same form with the pole and zero interchanged.
SEEDS = {
    "solo": (315, 6300, 2300, [(270, 7), (385, 5), (540, 7), (610, 9), (880, 6), (1350, 6),
                                (2270, 6), (2800, 1.4), (4400, 3)]),
    "violin": (315, 4200, 2400, [(285, 7), (365, 7), (465, 5), (575, 6), (635, 6), (945, 4),
                                  (1300, 4), (2240, 4), (3020, 2)]),
    "viola": (240, 3550, 1800, [(248, 7), (340, 6), (420, 6), (535, 5), (592, 6), (771, 6),
                                 (958, 4), (1800, 2.4), (2540, 2)]),
    "cello": (103, 2900, 1200, [(101, 7), (131, 7), (166, 6), (198, 5), (325, 5), (530, 5),
                                 (707, 5), (1250, 3), (2200, 2)]),
    "bass": (70, 1580, 1800, [(73, 6), (84, 6), (111, 5), (193, 5), (290, 5), (421, 5),
                                (730, 3), (1114, 4), (1550, 2)]),
}


def recover(part, takes, validate):
    hp, lp, knee, seeds = SEEDS[part]
    centers, q = np.array(seeds).T
    data = []
    count = 0
    for (name, style, strong, key), path in takes:
        if name != part or style != "arco":
            continue
        stats, harmonics = features(path, style, key)
        f0 = 440 * 2 ** ((key - 69) / 12)
        for n, power in enumerate(harmonics):
            f = n * f0
            if 0 < f < 8500 and db(power) > stats["dB"] - 48:
                # Remove ideal Helmholtz force, whose nth partial scales as 1/n.
                data.append((count, f, db(power * n**2) - stats["dB"], strong, n, key))
        count += 1
    row, hz, level, strong, order, keys = np.array(data).T
    row = row.astype(int)
    weight = 1 / np.sqrt(1 + order / 5)
    totals = np.bincount(row, weights=weight**2)

    def estimate(args):
        radiation, top, soft = args[:3]
        losses = db(1 + (radiation / hz)**8)
        losses += db(1 + (hz / top)**4)
        losses += db(1 + (hz / np.where(strong, 12000, soft))**2)
        peaks = args[3:3+len(q)]
        center = centers * np.exp2(args[3+len(q):])
        r = hz[:, None] / center
        off = ((r - 1 / r) * q)**2
        a = 10**(peaks / 20)
        modes = db((off + a) / (off + 1 / a)).sum(axis=1)
        diff = modes - losses - level
        bias = np.bincount(row, weights=weight**2 * diff) / totals
        return diff - bias[row]

    def cost(x, train):
        penalty = np.r_[x[3:3+len(q)] * .47, x[3+len(q):] * 45,
                        6 * np.log2(x[:3] / [hp, lp, knee])]
        return np.r_[(weight * estimate(x))[train], penalty]

    low = np.r_[hp * .73, lp * .6, knee * .4, -12 * np.ones(len(q)), -.125 * np.ones(len(q))]
    high = np.r_[hp * 1.42, lp * 1.8, knee * 4, 14 * np.ones(len(q)), .125 * np.ones(len(q))]
    start = np.r_[hp, lp, knee, np.zeros(len(q) * 2)]

    def solve(train):
        return least_squares(cost, start, bounds=(low, high), args=(train,),
                             loss="soft_l1", f_scale=3, x_scale="jac")

    fit = solve(np.ones(len(row), dtype=bool))
    if validate:
        # Keep all dynamics and alternates of a pitch together. Gain is
        # removed per take, so it cannot transfer between train and test.
        held_out = np.zeros(len(row))
        _, rank = np.unique(keys, return_inverse=True)
        for fold in range(4):
            test = rank % 4 == fold
            held_out[test] = estimate(solve(~test).x)[test]
        print(f"{part}   median |error| on held-out pitches {np.median(abs(held_out)):.1f} dB")
    hp, lp, knee = fit.x[:3]
    modes = zip(centers * np.exp2(fit.x[3+len(q):]), q, fit.x[3:3+len(q)])
    print(f"{part}   HP {hp:.0f} Hz   LP {lp:.0f} Hz   soft {knee:.0f} Hz   "
          f"median |error| {np.median(abs(estimate(fit.x))):.1f} dB")
    for freq, quality, gain in modes:
        print(f"  {freq:5.0f} Hz   Q {quality:.1f}   {gain:+5.1f} dB")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("library", type=Path)
    parser.add_argument("--validate", action="store_true", help="refit with one in four pitches withheld")
    args = parser.parse_args()
    recordings = list(library(args.library))
    for instrument in SOURCES:
        recover(instrument, recordings, args.validate)
