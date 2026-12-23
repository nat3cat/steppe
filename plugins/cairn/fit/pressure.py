# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Fit the motion of the heads and hats and the first bend under a ride stroke."""

import argparse
from pathlib import Path

import numpy as np
from scipy.optimize import least_squares
from scipy.signal import butter, sosfiltfilt

from measure import RATE, TRACKS, collection, db, energy, layers, read, takes

# Layer names label techniques or a range of forces. An isolated cut has
# already been normalised, so its peak cannot tell us the player's force.
FORCE = {"Ghost": .23, "PP": .19, "P": .24, "MP": .45, "F": .72, "FF": .95}
RIDES = {"ride1", "ride2", "ride1Bell", "ride2Bell"}
HATS = {"hihatClosed", "hihatOpen", *(f"hihatSemiOpen{i}" for i in range(1, 8))}


def topology(piece, v):
    """Return low-pass edge, interval, two relaxations and trial poles.

    Each pole is a resting frequency in Hz, decay in ms, fraction of
    the common pitch excursion, and transfer time in ms. Include a second
    arrival at the same frequency if both heads carry the fundamental.
    """
    if piece in ("kick", "kick2"):
        round_beater = piece == "kick2"
        bend = (1.13 + .64 * round_beater, 7.73, .124 + .192 * v, 86)
        return 470, 142, bend, [
            (40.6, 125 - 41 * v + 4 * round_beater, 1, 4.5), (40.6, 23, 1, 3.6),
            (121.8, 55, .91, 2.3), (84.3, 21, .21, .74), (206, 31, .15, .74),
            (113, 15, .063, .74), (332, 19, .07, .74), (387, 31, .025, .74),
            (182, 31, .036, 2.7), (228, 43, .038, 3.2), (95, 38, .48, .74),
        ]
    if piece == "loTom":
        return 720, 109, (.24 * v, 54, .052 + .12 * v, 271), [
            (60.3, 403, 1, 3.45), (60.3, 61, 1, 2.8), (97.7, 30, .65, .74),
            (133.4, 42, .64, .74), (164, 32, .41, .94), (188, 30, .36, .91),
            (228, 28, .041, .74), (363, 19, .32, 1.2), (522, 41, .13, .9),
            (543, 11, .21, .91), (632, 28, .27, .74), (297, 41, .12, 1.25),
            (422, 68, .22, 2.14), (604, 36, .14, 2.08), (561, 92, .082, 3.52),
        ]
    if piece == "hiTom":
        return 780, 125, (.15 * v, 35, .011 + .045 * v, 189), [
            (134, 273, 1, 3.45), (134, 61, 1, 2.8), (217, 30, .65, .74),
            (284, 25, .54, .74), (393, 27, .37, .74), (421, 145, .37, .74),
            (346, 28, .041, .74), (450, 25, .32, .74), (581, 41, .13, .74),
            (648, 9, .21, .74), (233, 51, .35, 1.43), (438, 41, .12, 1.25),
        ]
    # With the strainer lifted the lower skin remains audible for much
    # longer. Include its second pressure lobe and the higher hoop modes.
    if piece == "snareOFF":
        return 1100, 119, (.465 + .51 * v, 2.16, .0038, 37), [
            (205.4, 56 - 8 * v, 1, 3.61 - .88 * v), (313.7, 47, .34, .74),
            (511.5, 14, .33, 1.4), (480, 145, .028, .74), (376, 27, .3, .74),
            (610, 66, .17, .74), (797, 29, .12, .74), (773, 55, .08, .74),
            (962, 28, .21, .74), (1083, 27, .14, .74), (296, 30, .28, 2.1),
            (573, 32, .19, 2.4), (637, 39, .16, 1.8), (212, 370, .02, 4.1),
        ]
    if piece == "snare2OFF":
        return 1100, 127, (.113 * v, 7.25, .003, 25), [
            (150.5, 74 - 22 * v, 1, 3.53 - 1.43 * v), (233, 161, .32, .74),
            (310, 26, .38, 1.2), (377, 31, .2, 1.44), (465, 181, .11, .74),
            (504, 171, .26, .74), (597, 61, .32, .74), (834, 61, .23, .74),
            (423, 315, .032, .74), (351, 9, .36, 1.13), (198, 12, .71, 1.3),
            (134, 328, .08, 4.2), (611, 49, .16, 1.8),
        ]
    if piece in ("snare", "snare2"):
        free = .14
        deep = piece.startswith("snare2")
        bend = ((.72 if deep else .67) * v**2 * (1 - .26 * free), 2.81, .015 + .045 * v**2, 25)
        if deep:
            return 680, 71, bend, [
                (150.5, 22 - 6.1 * v + 35 * free, 1, 4.13 - 2.07 * v),
                (233, 109 + 28 * free, .32, .74), (302, 28, .38, 1.2),
                (418, 29, .2, 1.44), (465, 143, .11, .74), (504, 148, .26, .74),
                (599, 55, .32, .74), (351, 9, .36, 1.13), (198, 12, .71, 1.3),
            ]
        return 680, 71, bend, [
            (205.4, 20.1 - 5.41 * v + 29 * free, 1, 5.14 - 2.85 * v**2),
            (313.7, 38, .34, .74), (511.5, 15, .33, 1.4), (480, 168, .028, .74),
            (376, 31, .3, .74), (610, 39 + 26 * free, .17, .74),
            (296, 31, .28, 2.1), (573, 34, .19, 2.4), (637, 39, .16, 1.8),
        ]
    if piece == "cowbell":
        return 1300, 133, (.011 * v, 9, -.004, 49), [
            (512, 61, 1, 2.2), (447, 25, .53, 2.3), (1029, 201, .026, 2.5),
            (160, 45, .2, .75), (534, 58, .32, .74), (451, 87, .1, .74),
        ]
    raise ValueError(f"No head or bell model for {piece}")


def projection(t, bend, modes, pressure):
    """Solve for both quadratures together, so phase wrap needs no search."""
    fast, first, slow, second = bend
    # Integral of the pitch excursion, in ms. The phase is cumulative.
    travel = fast * first * (1 - np.exp(-t / first)) + slow * second * (1 - np.exp(-t / second))
    hz, life, stretch, rise = np.asarray(modes).T
    phase = np.pi * .002 * hz * (t[:, None] + stretch * travel[:, None])
    strength = np.exp(-t[:, None] / life) * (1 - np.exp(-t[:, None] / rise))
    wave = np.column_stack([strength * np.sin(phase), strength * np.cos(phase)])
    # Short pressure lobes are easy to miss in a long decay. A ridge penalty
    # keeps two close frequencies from producing large opposing estimates.
    weight = np.exp(-t / t[-1]) * (.76 + .24 * np.minimum(1, t / 3)) * (1 + 1.1 * np.exp(-t / 12))
    basis = wave * weight[:, None]
    n = len(hz)
    matrix = np.vstack([basis, np.sqrt(.32) * np.eye(2 * n)])
    target = np.r_[pressure * weight, np.zeros(2 * n)]
    fit = np.linalg.lstsq(matrix, target, rcond=None)[0]
    return fit[:n] + 1j * fit[n:], wave @ fit


def hat(piece, layer):
    """Try a family of slow waves on the stand and the two rims.

    The whole aperture changes how far the rim can travel. The stick
    excites different modes over that range, especially around 626 Hz.
    """
    if piece == "hihatOpen":
        gap = 1.
    elif piece == "hihatClosed":
        gap = 0.
    else:
        gap = int(piece[-1]) / 8
    v = .27 if layer == "P" else (.59 if gap == 1 and layer == "F" else .93)
    bend = (.68 * v * (.012 + .056 * gap), 68, 0, 1)
    modes = [
        (184, 100, .20, 2), (218, 66, .33, 2.3), (267, 70, .14, 8),
        (288, 80, .11, 8.2), (365, 84, .31, 2.3), (386, 80, .31, 2.1),
        (444, 269, .71, 2.5), (460, 218, .64, 2.8), (477, 221, .63, 3.4),
        (498, 254, .52, 6), (520, 141, .45, 3.1), (546, 93, .41, 3.1),
        (574, 88, .23, 2.1), (626, 281, .21, 2.3), (859, 127, .25, 1.8),
    ]
    if gap == 0:
        modes = [(hz, 1 / (1 / life + .013), tilt, rise) for hz, life, tilt, rise in modes]
    return 875, 106 if gap == 1 else 82, bend, modes


def dome(t, launch):
    """Acceleration of an expanding bend with a finite initial speed of rotation."""
    amplitude, tone, bend, life, stiffness = launch
    phase = 2 * np.pi * t * (tone + bend / (t + stiffness))
    speed = 2 * np.pi * (tone + bend * stiffness / (t + stiffness)**2)
    # The surface velocity is proportional to exp(-t / life) * (cos(phase) - 1).
    # It starts and ends at zero. Its derivative has zero net area.
    acceleration = -np.sin(phase) * speed - (np.cos(phase) - 1) / life
    return amplitude * np.exp(-t / life) * acceleration / 6


def fit_dome(name, files):
    # The right overhead gets the direct pulse. Averaging the microphones
    # here would also fit the delayed arrival at the other side of the kit.
    direct = np.median([read(path)[:250, 1] for path in files], axis=0)
    cut = butter(3, 2230, fs=RATE, output="sos")
    pressure = sosfiltfilt(cut, direct)[31:195]
    t = np.arange(len(pressure)) * 1000 / RATE
    weights = np.exp(-t / 3)
    result = least_squares(lambda p: (dome(t, p) - pressure) * weights,
                           [.22, .64, .31, 1.63, .44],
                           bounds=([.018, .24, .04, .42, .079], [1.9, 1.21, .74, 4.54, 2.11]))
    match = np.corrcoef(dome(t, result.x), pressure)[0, 1]
    print(f"{name} ({len(files)} takes, first {t[-1]:.2f} ms, right below 2230 Hz)")
    print(f"  correlation {match:.3f}")
    print("     gain     kHz   cycles  life ms  spread ms")
    print(" ", " ".join(f"{value:7.3f}" for value in result.x))


def fit(folder, name):
    piece, layer = name.rsplit("_", 1)
    files = takes(folder, name)
    if piece in RIDES:
        fit_dome(name, files)
        return
    if piece in HATS:
        frequency, span, bend, modes = hat(piece, layer)
    else:
        frequency, span, bend, modes = topology(piece, FORCE[layer])
    length = round(RATE * span / 1000)
    # The two rims beat quickly. Align the hat phase to the tip reaching
    # the metal and keep enough signal on both sides of the filter.
    start = 32 if piece in HATS else 0
    stop = length + (RATE // 100 if piece in HATS else 0)
    # Median over complete strokes retains the pressure sign while rejecting
    # the uncorrelated part of the stick and wires. Downsample after filtering.
    mono = [read(path)[:stop].mean(axis=1) for path in files]
    common = np.median(mono, axis=0)
    cut = butter(5, frequency, fs=RATE, output="sos")
    pressure = sosfiltfilt(cut, common)[start:start + length:6]
    t = (1 + np.arange(len(pressure)) * 6) * 1000 / RATE
    launch, estimated = projection(t, bend, modes, pressure)
    error = db(energy(pressure - estimated) / energy(pressure))
    match = np.corrcoef(pressure, estimated)[0, 1]
    print(f"{name} ({len(files)} takes, {span} ms, below {frequency} Hz)")
    print(f"  correlation {match:.3f}, relative residual {error:.1f} dB")
    print("      Hz      gain    radians")
    for pole, impulse in zip(modes, launch):
        print(f"  {pole[0]:6.1f}    {abs(impulse):6.3f}    {np.angle(impulse):7.3f}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("kit", type=Path, help="folder with REAMDE and OH")
    parser.add_argument("layers", nargs="*", help="e.g. kick_FF snare2_MP loTom_PP, default all fitted pieces")
    args = parser.parse_args()
    recordings = collection(args.kit)
    fitted = set(TRACKS) | RIDES | HATS | {"cowbell"}
    for source in args.layers or [s for s in layers(recordings) if s.rsplit("_", 1)[0] in fitted]:
        fit(recordings, source)
