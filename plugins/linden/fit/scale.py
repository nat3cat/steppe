# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Estimate stretch, bending stiffness, prompt loss and aftersound by register."""

import argparse
from pathlib import Path

import numpy as np
from scipy.optimize import least_squares

from measure import db, WINDOWS


KNOTS = np.arange(21, 110, 11)


def scale(keys, readings, scale_error, smooth):
    """Each physical key has one vote, however many strengths were recorded."""
    x = np.unique(keys)
    y = np.array([np.median(readings[keys == key]) for key in x])

    def residual(values):
        error = (np.interp(x, KNOTS, values) - y) / scale_error
        return np.r_[error, np.diff(values, n=2) / smooth]

    result = least_squares(residual, np.interp(KNOTS, x, y), loss="soft_l1")
    return result.x


def losses(keys, modes, centre):
    """Fit two decaying energies to the principal partials of nearby notes.

    A room and a key knock can both outlast the string. Integrate around
    the measured modes to give them less influence on the late slope.
    """
    window = np.asarray(WINDOWS[1:])
    start, width = window[:, 0], np.diff(window, axis=1).ravel()
    close = abs(keys - centre) < 11
    if not np.any(close):
        return [np.nan] * 3
    # Do the logarithm after summing the power of the first eight partials.
    level = db(np.sum(10 ** (.1 * modes[close, 1:, :8]), axis=2))
    drop = level - level[:, :1]
    observed = np.isfinite(drop) & (drop > -62) & (level > -86)
    observed[:, 0] = False
    weight = np.sqrt(1 - abs(keys[close] - centre) / 11)[:, None]
    if observed.sum() < 3:
        return [np.nan] * 3

    def energy(slope):
        rate = np.log(10) * slope / 10
        return np.exp(-rate * start) * -np.expm1(-rate * width) / (rate * width)

    def residual(params):
        extra, late, share = params
        pred = db(energy(late + extra) + 10 ** (.1 * share) * energy(late))
        error = weight * (pred - pred[0] - drop)
        return np.r_[error[observed], (share + 15) / 5]

    result = least_squares(residual, [23, 3, -15], bounds=([.5, .3, -44], [260, 80, -1]),
                           loss="soft_l1", f_scale=2)
    extra, late, share = result.x
    return [extra + late, late, share]


def fit(table, name):
    use = table["piano"] == name
    if not use.any():
        return
    keys = table["key"][use]
    tuning = scale(keys, table["cents"][use], 3., 7.)
    bending = np.exp2(scale(keys, np.log2(table["b"][use] * 1e6), .21, .69))
    modes = table["modes"][use]
    slopes = np.array([losses(keys, modes, key) for key in KNOTS])
    print(name, "  key  stretch (ct)   B (ppm)   prompt (dB/s)  late (dB/s)  share (dB)")
    for key, pitch, b, (prompt, late, share) in zip(KNOTS, tuning, bending, slopes):
        print(f"{key:11} {pitch:12.2f} {b:9.0f} {prompt:15.2f} {late:12.2f} {share:11.2f}")


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("cache", type=Path, help="measurements from measure.py --cache")
    args = cli.parse_args()
    with np.load(args.cache) as data:
        for piano in ("grand", "old", "studio"):
            fit(data, piano)
