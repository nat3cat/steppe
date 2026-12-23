# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Estimate felt time, string mobility and radiation parameters across the keyboard."""

import argparse
from pathlib import Path

import numpy as np
from scipy.optimize import least_squares

from measure import db, frequencies


def impact(hz, tau, mobility, point):
    """Midpoint solution for a quadratic felt against the two string impedances.

    Comparing at a fixed fraction of contact time avoids a rate-dependent fit.
    The returning wave reflects from the short end beside the tuning pins.
    """
    step = .125
    pulse = np.zeros((256, len(hz)))
    delay = point / (hz * tau * step)
    samples = np.maximum(1, delay.astype(int))
    mix = np.maximum(0, delay - samples)
    index = np.arange(len(hz))
    depth, speed = 0., 1.
    bend = .5 * step * (mobility + .5 * step)
    for i in range(len(pulse)):
        # The most distant bass reflections arrive after the end of the
        # integration. Their delay lines start empty, even at fractional delays.
        lag = i - samples
        now = np.where(lag >= 0, pulse[np.maximum(0, lag), index], 0.)
        past = np.where(lag > 0, pulse[np.maximum(0, lag - 1), index], 0.)
        echo = .84 * (now + mix * (past - now))
        free = depth + .5 * step * (speed + mobility * echo)
        mid = 2 * free / (1 + np.sqrt(1 + 4 * bend * np.maximum(0, free)))
        pulse[i] = np.maximum(0, mid) ** 2
        depth = 2 * mid - depth
        speed -= step * pulse[i]
    return step * pulse, step * tau


def fit(data, piano):
    rows = (data["piano"] == piano) & (data["key"] < 100)
    if piano == "grand":
        rows &= np.isin(np.rint(127 * data["velocity"]), [16, 30, 54, 68, 76, 100, 124])
    if not rows.any():
        return
    key, v, b = (data[label][rows] for label in ("key", "velocity", "b"))
    n = np.arange(1, 49)
    hz = 440 * 2 ** ((key - 69 + data["cents"][rows] / 100) / 12)
    partial = frequencies(hz[:, None], b[:, None], n)
    point = np.interp(key, [21, 54, 66, 93], [.125, .125, .113, .104])
    if piano == "studio":
        point[:] = .111
    elif piano == "old":
        point = np.interp(key, [21, 57, 84], [.123, .12, .11])
    # Fit ratios rather than the gain chosen for each file. Old Piano FB
    # has one dynamic and every file peaks at full scale.
    measured = data["modes"][rows, 1, :len(n)]
    measured -= np.max(measured, axis=1)[:, None]
    weights = (partial < 9500) * np.clip((measured + 68) / 48, 0, 1)
    weights /= np.sum(weights, axis=1)[:, None]
    weights = np.sqrt(weights * 15)
    active = weights > 0
    coupling = np.sin(np.pi * point[:, None] * n)
    projection = db(coupling ** 2 + .005)
    # Broad low, middle and high radiation bands shared by every key.
    bands = np.stack([np.exp(-.5 * (np.log2(partial / q) / w) ** 2)
                      for q, w in [(145, .45), (285, .45), (540, .45),
                                   (1200, .60), (2400, .5), (4600, .6)]])
    seed = np.array([340, 240, 190, 138, 95, 58,       # microseconds at full force
                     1., 1.35, 1.6, 1.8,              # m/(2 Z tau)
                     .42, 100, 3., 1.20, 1.2, 1.25,
                     0., 0., 0., 0., 0., 0.])
    prior = np.array([84, 62, 52, 37, 29, 14,
                      .55, .6, .65, .8,
                      .13 if piano != "old" else .01, 34, 1., .32, .32, .32,
                      5., 5., 5., 5., 5., 5.])

    def residual(params):
        soft = v ** params[10]
        tau = np.interp(key, [21, 45, 60, 72, 90, 105], params[:6]) / (soft * 1e6)
        impedance = np.interp(key, [24, 45, 66, 90], params[6:10]) * soft
        force, interval = impact(hz, tau, impedance, point)
        mag = abs(np.fft.rfft(force, n=512, axis=0))
        pos = np.minimum(255.9, interval[:, None] * partial * 512)
        j = pos.astype(int)
        index = np.arange(len(key))[:, None]
        a = mag[j, index]
        level = db((a + (pos - j) * (mag[j + 1, index] - a)) ** 2)
        pressure = sum(p * band for p, band in zip(params[16:], bands))
        pressure -= db(1 + (params[11] / partial) ** (2 * params[12]))
        slope = np.interp(key, [30, 54, 78], params[13:16])
        prediction = level + projection + pressure - 20 * slope[:, None] * np.log10(n)
        diff = prediction - measured
        centred = diff - np.average(diff, axis=1, weights=weights ** 2)[:, None]
        penalty = 14 * (params - seed) / prior
        return np.r_[(weights * centred)[active], penalty]

    bound = np.array([200, 140, 104, 74, 51, 28,
                      .82, 1.1, 1.25, 1.6, .33, 65, 2.3, .87, .85, .92,
                      18., 18., 18., 18., 18., 18.])
    result = least_squares(residual, seed, bounds=(seed - bound, seed + bound),
                           loss="soft_l1", f_scale=5., max_nfev=55, ftol=.00005)
    print(piano, len(v), "strikes")
    print("Felt time in us, mobility, velocity exponent, radiation knee and order, slopes, bands in dB")
    print(np.array2string(result.x, precision=3))
    print("Median weighted residual", round(np.median(abs(result.fun[:-len(seed)])), 2))


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("cache", type=Path, help="recording measurements from measure.py --cache")
    cli.add_argument("--piano", choices=("grand", "old", "studio"))
    args = cli.parse_args()
    with np.load(args.cache) as table:
        for name in ("grand", "old", "studio"):
            if not args.piano or args.piano == name:
                fit(table, name)
