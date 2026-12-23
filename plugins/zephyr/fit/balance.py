# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Fit smooth curves to harmonic losses in the VSCO 2 CE woodwinds."""

import argparse
from pathlib import Path

import numpy as np
from scipy.optimize import least_squares

from measure import PROGRAMS, cli, read, takes

ORDERS = np.arange(1, 41)


def crossing(x, a, b):
    t = np.clip((x - a) / (b - a), 0., 1.)
    return t * t * (3 - 2 * t)


def resonance(hz, center, q):
    return 1 / (1 + (q * (hz / center - center / hz)) ** 2)


def roll(x):
    return np.log2(1 + x ** 4)


def terms(wind, key, velocity, hz):
    """Proposed mechanisms, with a starting loss and freedom to change it.

    Fit register changes on broad overlapping regions. A term may vary by
    sounding frequency, mode number, fingering or the strength of the player.
    A change of pressure has to explain *all* the measured layers together.
    """
    d = (velocity - .625) / .55
    first = ORDERS == 1
    odd = ORDERS % 2 == 1
    octave = np.log2(ORDERS)
    rows = []

    def add(name, shape, initial, scale):
        rows.append((name, shape, initial, scale))

    if wind == "flute":
        upper = crossing(key, 68, 83)
        head = resonance(hz, 1590, 1.1) * (1 - upper)
        add("jet slope", octave, -8, 3)
        add("jet pressure", octave * d, 4, 3)
        add("jet width", ORDERS - 1, -1.1, .5)
        add("edge", first, 0, 5)
        add("edge pressure", first * d, -10, 4)
        add("upper edge", first * upper, 8, 4)
        add("upper pressure", first * upper * d, 8, 4)
        add("top register", first * crossing(key, 79, 94), 4, 4)
        add("low octave", resonance(hz, 690, 1.9) * (1 - upper), 9, 4)
        add("head joint", head, 3, 4)
        add("head pressure", head * d, 4, 3)
        add("radiation", roll(hz / 2300), -2, 1)
        add("occlusion", roll(hz / 4600) * upper, 1, 2)
        add("lower odds", odd * (1 - upper), 0, 3)
        add("upper odds", odd * upper, 0, 3)
    elif wind == "piccolo":
        # A single strength here. It cannot identify a pressure term.
        upper = crossing(key, 81, 93)
        add("jet slope", octave, -9, 2)
        add("jet width", ORDERS - 1, -2, 1)
        add("edge", first, 1, 4)
        add("upper edge", first * upper, 9, 4)
        add("jet core", resonance(hz, 2700, 2.1) * (1 - upper), 10, 6)
        add("radiation", roll(hz / 3700), -2, 1)
        add("lower odds", odd * (1 - upper), 5, 3)
        add("upper odds", odd * upper, 4, 3)
    elif wind == "clarinet":
        bell = 1 - crossing(key, 52, 62)
        vent = crossing(key, 70, 76)
        alt = crossing(key, 80, 88)
        throat = (1 - bell) * (1 - vent)
        add("reed slope", octave, -5, 3)
        add("reed pressure", d * octave, 4, 1.7)
        add("cavity", np.log2(1 + (hz / 3150) ** 2), -6, 2)
        add("tone holes", roll(hz / 1430) * (1 - vent), -1.4, .9)
        add("even loss", (~odd) * (1 - vent) / (1 + (hz / 1060) ** 4), -28, 4)
        add("first mode", first, 2, 4)
        add("first pressure", first * d, -6, 4)
        add("bell I", resonance(hz, 530, 2.6) * bell, 7, 4)
        add("bell II", resonance(hz, 740, 3.2) * bell, 7, 4)
        add("bell cutoff", roll(365 / hz) * bell, -3, 1)
        add("bell radiation", resonance(hz, 1250, 2.4) * bell, 4, 4)
        add("throat", first * throat, 7, 4)
        add("throat peak", resonance(hz, 1390, 4) * throat, 3, 4)
        add("throat dip", resonance(hz, 860, 2.8) * throat, -5, 4)
        add("throat cutoff", octave * throat, -1, 2)
        add("clarion", resonance(hz, 1520, 2.8) * vent, 6, 5)
        add("altissimo", resonance(hz, 2640, 3.7) * alt, 4, 4)
        add("vent, second", (ORDERS == 2) * vent, 3, 4)
        add("vent, first", first * vent, 0, 4)
        add("vent slope", roll(hz / 5000) * vent, -1, 1.5)
    elif wind == "oboe":
        bell = 1 - crossing(key, 57, 63)
        upper = crossing(key, 66, 78)
        alt = crossing(key, 79, 88)
        add("cane slope", octave, -4, 2)
        add("bite", d * octave, 2, 2)
        add("bell", first * bell, -17, 3)
        add("reed", resonance(hz, 1270, 2.5), 16, 4)
        add("pressure", d * resonance(hz, 1300, 2.7), 6, 3)
        add("lower cavity", resonance(hz, 610, 1.8), 3, 2)
        add("first register", first, 3, 4)
        add("drive", first * d, -4, 2)
        add("bell bleed", roll(hz / 1480), -2.8, 1.5)
        add("notch", resonance(hz, 2050, 3), -5, 4)
        add("reed stiffness", resonance(hz, 3570, 1.8), 4, 3)
        add("radiation", roll(hz / 4000), -3, 1)
        add("octave vent", first * upper, 3, 3)
        add("alt aperture", resonance(hz, 3950, 2.5) * alt, 9, 5)
    else:
        bell = 1 - crossing(key, 36, 43)
        tenor = crossing(key, 48, 62)
        upper = crossing(key, 59, 73)
        add("cane slope", octave, -2, 2)
        add("speed", d * octave, 2, 2)
        add("bell at foot", first * bell, -27, 5)
        add("side holes", np.log2(1 + (230 / hz) ** 2), -4, 1.5)
        add("formant", resonance(hz, 500, 1.6), 13, 5)
        add("pressure", d * resonance(hz, 650, 1.3), 5, 3)
        add("wing", resonance(hz, 650, 2.3), 5, 3)
        add("crook", resonance(hz, 900, 2.5), 5, 3)
        add("loss", roll(hz / 850), -5, 1.5)
        add("pressure loss", roll(hz / 1500) * d, 1, 1)
        add("high air", roll(hz / 2100), 2, 1.5)
        add("vent", first * tenor, 1, 4)
        add("vent loss", roll(hz / 1250) * upper, 1.3, 1)
        add("second", resonance(hz, 975, 3) * upper, 6, 4)
        add("high crook", resonance(hz, 3000, 2) * upper, 5, 3)
        add("alt register", first * upper, 7, 3)
    return rows


def normalize(decibels):
    return decibels - 10 * np.log10(np.sum(10 ** (decibels / 10), axis=1, keepdims=True))


def centroid(levels, hz):
    return np.sum(10 ** (levels / 10) * hz, axis=1)


def solve(design, target, hz, initial, scale):
    center = centroid(target, hz)

    def residual(coefficients):
        prediction = normalize(design @ coefficients)
        delta = np.maximum(-53, prediction) - np.maximum(-53, target)
        # Give strong modes a say even if only one side has them. Treat
        # deep nulls in the spectrum and the noise floor as poor evidence.
        weight = np.clip((np.maximum(prediction, target) + 58) / 45, 0, 1)
        weight *= np.clip((np.minimum(prediction, target) + 80) / 45, .45, 1)
        weight[hz > 9900] = 0
        colour = np.log(centroid(prediction, hz) / center) * 20
        penalty = (coefficients - initial) * 7 / scale
        return np.concatenate(((delta * weight).ravel(), colour, penalty))

    return least_squares(residual, initial, loss="soft_l1", f_scale=6).x


def fit(library, wind, hold_out):
    samples = takes(library, wind, "long")
    targets = np.stack([read(t, t.path)["partials"][:len(ORDERS)] for t in samples])
    key = np.array([t.key for t in samples])[:, None]
    velocity = np.array([t.velocity for t in samples])[:, None]
    hz = ORDERS * (440 * 2 ** ((key - 69) / 12))
    basis = terms(wind, key, velocity, hz)
    names, shapes, start, widths = zip(*basis)
    matrix = np.stack([np.broadcast_to(s, targets.shape) for s in shapes], -1)
    initial = np.asarray(start)
    freedom = np.asarray(widths)
    coefficients = solve(matrix, targets, hz, initial, freedom)
    print(wind, "loss in dB")
    for name, value in zip(names, coefficients):
        print(f"  {name:17s} {value:6.2f}")

    def error(values):
        ratio = centroid(normalize(values), hz) / centroid(targets, hz)
        return 100 * np.median(np.abs(ratio - 1))

    print(f"  Median absolute centroid error, all keys {error(matrix @ coefficients):.2f}%")
    if hold_out:
        unseen = np.empty_like(targets)
        for pitch in np.unique(key):
            train = key[:, 0] != pitch
            fit = solve(matrix[train], targets[train], hz[train], initial, freedom)
            unseen[~train] = matrix[~train] @ fit
        print(f"  Median absolute centroid error, withheld keys {error(unseen):.2f}%")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("library", type=Path, help="unpacked VSCO 2 CE 1.1.0 directory")
    parser.add_argument("--wind", choices=PROGRAMS)
    parser.add_argument("--hold-out", action="store_true",
                        help="also withhold each key in turn, across all its layers")
    args = parser.parse_args()
    for wind in [args.wind] if args.wind else PROGRAMS:
        fit(args.library, wind, args.hold_out)


if __name__ == "__main__":
    cli(main)
