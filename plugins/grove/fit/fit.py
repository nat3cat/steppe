# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Estimate pipe families from the four VSCO CE organ registrations.

With NumPy and SciPy installed, pass the folder containing OrganQuiet.sfz
and redirect stdout to ../script/voicing.h. See docs/specs/grove.md.
"""

import argparse
from pathlib import Path
import sys

import numpy as np
from scipy.optimize import least_squares

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "common" / "fit"))
from vsco import db, envelope, notes, peaks, rms, table  # noqa: E402


def observe(key, nominal, x, rate):
    # Keep the microphones separate. The sign of the correlation reverses
    # repeatedly across the compass, particularly in the soft registration.
    hop = round(rate * .010)
    envelope_db = db(envelope(x, hop))
    steady = np.median(envelope_db[200:700])
    start = np.argmax(envelope_db[:100] > steady - 22)
    arrival = np.argmax(envelope_db[:150] >= steady - 3.75)
    rise = np.clip(.01 * (arrival - start), .018, .56)
    hz, gain = peaks(x[rate:7*rate], rate)
    # A 16' rank and an 8' rank both contribute to the written pitch,
    # but only the longer pipes contribute between the harmonics.
    centers = nominal * .5 * np.arange(1, 49)
    widths = np.clip(.018 * centers, .9, .16 * nominal)
    zone = np.abs(hz - centers[:, None]) <= widths[:, None]
    power = zone * gain ** 2
    cents = 1200 * np.log2(np.maximum(hz, 1.) / centers[:, None])
    total = np.sum(power)
    tuning = np.sum(power * np.clip(cents, -12, 12)) / total
    spread = np.sqrt(np.sum(power * np.clip(cents - tuning, -12, 12) ** 2) / total)
    # The loud pedal also carries an interleaved series, 3/4, 5/4,
    # 7/4 ... of the written pitch. The lowest member can be below the
    # range of the microphones. Fit the 32-foot tongue from the rest.
    multiple = 4 * hz / nominal
    n = np.rint(multiple)
    error = 1200 * np.log2(np.maximum(multiple, .01) / np.maximum(n, 1))
    usable = (abs(error) < 28.) & (n >= 1) & (n <= 39)
    tower = usable & (n % 2 == 1)
    weight = gain[tower] ** 2
    share = np.sqrt(weight.sum() / np.sum(gain[usable] ** 2))
    offset = np.sum(error[tower] * weight) / max(1.e-9, weight.sum())
    # Integrate the energy of unresolved groups of pipes. Measuring only
    # the strongest peak loses quiet ranks beating with louder ones.
    n = round(rate * 1.5)
    y = x[n:5*n].reshape(-1, n, 2)
    energy = rms(np.fft.rfft(y * np.hanning(n)[None, :, None], axis=1), (0, 2)) ** 2
    f = np.fft.rfftfreq(n, 1/rate)
    bands = []
    for center, width in zip(centers, np.maximum(3., widths)):
        d = np.abs(f - center)
        within = d <= width
        margin = (d > 1.15 * width) & (d < 1.8 * width)
        if not np.any(margin):
            bands.append(0.)
            continue
        floor = np.median(energy[margin])
        bands.append(max(0., np.sum(energy[within] - floor)))
    return np.r_[key, tuning, spread, 1000 * rise, steady, np.array(bands) / sum(bands), share, offset]


def flute(row, foot):
    # Strength of the octave leak, stopped third and fifth. The energy
    # above them follows an odd/even roll-off. A small floor downweights
    # nulls in the room when neighbouring keys disagree.
    harm = row[5:53][foot-1::foot]
    ratios = 10 * np.log10(np.maximum(harm[1:5], 1.e-6) / harm[0])
    return np.clip(ratios[[0, 1, 3]], [-51., -48., -57.], [-10., 2., -12.])


def reed(f, n, long):
    """Radiation, tongue loading and two broad resonances, per partial."""
    x = f * n
    center = 365. if long else 565.
    high = 1490. if long else 2180.
    throat = 1. / (1. + ((x - center) / (.56 * center)) ** 2)
    bell = 1. / (1. + ((x - high) / (.40 * high)) ** 2)
    opening = x / np.hypot(x, 160. if long else 246.)
    cone = (.39 + 1.45 * throat + .54 * bell) * opening
    return cone / (n ** (.59 if long else .85) * np.sqrt(1 + (x / 4200) ** 4))


def profile(index, f):
    # Grid at multiples of half the nominal pitch. Each column has unit
    # energy, so the fitted coefficient represents one rank's power.
    step = (2, 4, 6, 8, 12, 16, 1, 2, 1)[index]
    n = np.arange(1, 48 // step + 1, dtype=float)
    root = f * .5 * step
    high = n * root
    if index in (6, 7):
        amp = reed(root, n, index == 6)
    elif index == 8:
        amp = np.where(n % 2 == 0, .07, 1.) / n ** 1.32
    else:
        amp = n ** (-1.21 - .16 * min(index, 3)) / np.sqrt(1 + (high / 2650.) ** 4)
    column = np.zeros(48)
    column[step-1::step] = (amp / np.linalg.norm(amp)) ** 2
    return column


def ranks(row, pedal):
    f = 440. * 2 ** ((row[0] - 69) / 12)
    bank = np.stack([profile(i, f) for i in range(9)]).T
    if pedal:
        bank = bank[:, [8, 0, 1, 6, 7]]
        prior = [.26, .48, .33, .64, .35]
    else:
        bank[:, 4] = .57 * bank[:, 4] + .43 * bank[:, 5]
        bank = bank[:, [0, 1, 2, 3, 4, 6, 7]]
        prior = [.44, .40, .20, .30, .18, .47, .44]
    prior = np.array(prior)
    target = row[5:53]

    def cost(gain):
        fit = bank @ (gain * gain)
        # Compare both distributed energy and the audible top of the
        # mixture. A nearby coincident partial gives little evidence for
        # choosing between the candidate ranks, so constrain level spread.
        band = np.log(.003 + fit) - np.log(.003 + target)
        return np.r_[band, 3.4 * (np.sqrt(fit) - np.sqrt(target)),
                     1.6 * (gain - prior), 9. * (np.sum(fit)-1.)]

    level = least_squares(cost, prior, bounds=(.03, 1.)).x
    return level / np.linalg.norm(level)


def fit(root, pedal):
    suffix = "Pedal" if pedal else ""
    soft, full = [np.array([observe(*sample) for sample in notes(root, "Organ" + bank + suffix)])
                  for bank in ("Quiet", "Loud")]
    expected = np.arange(36, 67 if pedal else 97, 3)
    if not all(np.array_equal(rows[:, 0], expected) for rows in (soft, full)):
        raise ValueError("Expected both complete registrations at three-semitone spacing")
    rows = []
    for q, loud in zip(soft, full):
        # The pedal flute at 4' contributes to 2f. On the lower 8'
        # pipes prefer the second harmonic of the quiet manual as a prior.
        shape = flute(q, 2)
        if pedal:
            shape[0] = -31.
            companion = flute(q, 4)
            ratio = np.sqrt((q[6] + q[10]) / (q[8] + q[16]))
        else:
            companion = shape.copy()
            ratio = 1.
        speech = np.array([q[3], loud[3]])
        rows.append(np.r_[q[0], q[1], loud[1], loud[2], speech, shape, companion, ratio,
                          ranks(loud, pedal), loud[-2:]])
    rows = np.array(rows)
    # Pool nearby pipes into six-semitone anchors. At the bottom the
    # longest pedal takes markedly longer than its immediate neighbours.
    radius = np.clip(2.6 + (expected - 36) * .034, 2.6, 4.2)
    radius[0] = 1.45 if pedal else 2.0
    neighbors = np.exp(-.5 * ((expected - expected[:, None])/radius[:, None]) ** 2)
    neighbors /= neighbors.sum(axis=1, keepdims=True)
    rows[:, 1:] = neighbors @ rows[:, 1:]
    rows[:, 4:6] = np.clip(rows[:, 4:6], 27., 380.)
    rows[:, 13:-2] /= np.linalg.norm(rows[:, 13:-2], axis=1)[:, None]
    if pedal:
        # Odd multiples account for about half the radiated power.
        rows[:, -2] *= np.sqrt(2)
    else:
        rows = rows[:, :-2]
    return rows[::2]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("bank", type=Path)
    root = parser.parse_args().bank
    print("// SPDX-License-Identifier: MIT\n// Copyright (c) 2026 Supple Audio")
    print("// From fit/fit.py. Pitch offsets and spread in cents, rise times in ms,")
    print("// flute shape in dB, paired flute ratio, then the level of each rank.")
    print("// clang-format off")
    print(table("manual", fit(root, False), "Manual, MIDI 36 to 96 by six."))
    print(table("pedal", fit(root, True), "Pedal, MIDI 36 to 66 by six. Last pair is 32-foot level and offset."), end="")
    print("// clang-format on")


if __name__ == "__main__":
    main()
