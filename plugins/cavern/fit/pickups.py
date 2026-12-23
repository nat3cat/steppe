# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Place the 24 pickups by solving the still chamber for a centred source.

This offline study needs NumPy. Run it to measure the positions in the script.
With --search it also prints four candidates. It never changes the script.
"""

import argparse
from pathlib import Path
import re

import numpy as np


FIELD = (Path(__file__).resolve().parents[1] / "script" / "field.h").read_text(encoding="utf-8")


def table(name):
    values = re.search(rf"\b{name}\s*=\s*\{{([^}}]+)\}}", FIELD).group(1)
    return np.fromstring(values.strip().rstrip(","), sep=",")


# Starting distances along the flights, leaving a gap at each end.
START = np.array([
    .827, .572, .194, .483, .941, .313, .505, .168,
    .238, .526, .714, .819, .621, .123, .897, .281,
    .387, .745, .215, .895, .192, .477, .654, .554,
])
LEFT = np.array([1, 0, 0, -1, 0, 1, 1, 0]) / 2
RIGHT = np.array([0, 1, 1, 0, 1, 0, 0, -1]) / 2
EARS = np.array([np.r_[LEFT, -RIGHT, RIGHT], np.r_[RIGHT, LEFT, -LEFT]]).T / np.sqrt(3)


def scatter(s):
    c = np.sqrt(.25 - s * s)
    rows = np.eye(8)
    a, b, d, e = rows[:4] + rows[4:]
    f, h, j, k = rows[:4] - rows[4:]
    p, q, r, t = a + d, b + e, a - d, b - e
    u, w, x, y = f + j, h + k, f - j, h - k
    return np.stack([c*u - s*w, -s*p - c*q, s*x + c*y, c*r - s*t,
                     s*r + c*t, -c*x + s*y, c*p - s*q, -s*u - c*w])


# At rest every junction rotates 60 degrees around (1, 1, 1).
ROTATION = np.array([[2, -1, 2], [2, 2, -1], [-1, 2, 2]]) / 3
JUNCTIONS = np.kron(ROTATION, scatter(1 / np.sqrt(8)))


def solve(hz, size=14, decay=2250, diffusion=.77, late=.72, rise=8,
          bass=1.03, air=.52, rate=48000, wrap_bass=True):
    """Complex pressures before the common send filters. One row per frequency."""
    phase = 2j * np.pi * hz[:, None] / rate
    spm = rate / 1000

    def travel(samples):
        return np.exp(-phase * np.round(samples))

    distance, pan = table("distance"), table("lateral")
    t = .43 + (.077 + distance) * size / .343
    near = travel(t * spm)
    far = travel((t + .58 * abs(pan)) * spm)
    direct = .55 / (1 + 2 * distance)
    side = abs(pan)
    treble = 1 - .62 * side
    bright, shadow = direct, direct * treble
    if wrap_bass:
        bass_ratio = 1 - .12 * side
        low_level = np.sqrt((1 + treble**2) / (1 + bass_ratio**2))
        corner = 980 + 650 * (1 - side)
        low = 1 / (1 + 1j * np.tan(np.pi * hz[:, None] / rate) / np.tan(np.pi * corner / rate))
        bright = direct * (1 + (low_level - 1) * low)
        shadow = direct * (treble + (low_level * bass_ratio - treble) * low)
    early = np.stack([np.where(pan * ear > 0, near * bright, far * shadow).sum(axis=1)
                      for ear in (-1, 1)], axis=1)
    delays = .31 + table("spacing") * (6.5 + size / .343)
    delays[16:] += table("depth") * rise
    mix = scatter(.09 + (1 / np.sqrt(8) - .09) * diffusion)
    a, b = .78 - .69 * diffusion, .59 - .28 * diffusion
    early *= a
    wave = near
    for layer, weight in zip(delays.reshape(4, 8), (b, np.sqrt(1 - a*a - b*b), 0, 0)):
        wave = (wave @ mix.T) * travel(layer * spm)
        if weight:
            early += weight * wave @ np.stack((LEFT, RIGHT), axis=1)

    i = np.arange(8)
    source = np.hstack([wave, wave[:, (i + 3) % 8] * np.where(i % 2 == 0, 1, -1),
                        wave[:, (5 * i + 1) % 8] * np.where((i & 2) == 0, -1, 1)])
    lengths = (9.1 + 5.35 * np.sqrt(size)) * table("factor") * spm
    exponent = -np.log(1000) * np.round(lengths) / (decay * spm)
    source *= np.sqrt(1 - np.mean(np.exp(2 * exponent)))

    def pole(corner):
        return 1 / (1 + 1j * np.tan(np.pi * hz[:, None] / rate) / np.tan(np.pi * corner / rate))

    mid = np.exp(exponent)
    top = np.exp(exponent * (1 / air - 1))
    gain = (mid + (np.exp(exponent / bass) - mid) * pole(215)) * (top + (1 - top) * pole(4200))
    # Solve p = source + S D p. Moving a pickup changes only the phase at
    # the ear, so all trials for this room share one solve per frequency.
    paths = travel(lengths) * gain
    system = np.eye(24) - JUNCTIONS * paths[:, None, :]
    pressure = np.linalg.solve(system, source[:, :, None])[:, :, 0]
    norm = np.hypot(1 - late, late)
    return early * ((1 - late) / norm), pressure * (late / norm), phase, lengths


def rooms(seed, count):
    rng = np.random.default_rng(seed)
    for _ in range(count):
        span = 2.5 * 21**rng.random()
        rate = rng.choice([44100, 48000, 48000, 96000])
        yield dict(size=span, rate=rate, decay=(280 + 125 * span) * np.exp(rng.uniform(-.4, .4)),
                   rise=.2 + min(125, rng.exponential(span * .8)), diffusion=rng.uniform(.58, 1),
                   late=rng.uniform(.54, 1), bass=rng.uniform(.71, 1.25), air=rng.uniform(.39, .84))


def rms(x):
    return np.sqrt(np.mean(np.square(x)))


class Study:
    def __init__(self, settings, points, rng, wrap_bass=True):
        self.count = len(settings)
        self.points = points
        pressures = []
        # A perfectly tuned note and neighbours on either side. Narrow
        # modes between piano keys matter just as much to a singer.
        keys = np.arange(40, 88)[:, None]
        for room in settings:
            offset = np.linspace(-.49, .49, points, endpoint=False)
            offset = offset + rng.random((48, points)) * .95 / points
            offset[:, 0] = 0
            hz = 440 * 2**((keys + offset - 69) / 12)
            pressures.append(solve(hz.ravel(), wrap_bass=wrap_bass, **room))
        early, wave, phase, lengths = zip(*pressures)
        self.early, self.wave, self.phase = map(np.vstack, (early, wave, phase))
        self.lengths = np.repeat(np.stack(lengths), 48 * points, axis=0)

    def hear(self, positions):
        delay = np.exp(-self.phase * np.round(positions * self.lengths))
        return self.early + (self.wave * delay) @ EARS

    def score(self, y, report=False):
        left, right = y.T
        a, b = abs(left)**2, abs(right)**2
        power = np.array([.5 * (a + b), .5 * (a - b), (left * right.conj()).real])
        keys = power.reshape(3, self.count, 4, 12, self.points).mean(axis=-1)
        reference = keys[0].mean(axis=(1, 2))
        octaves = keys.mean(axis=3) / reference[None, :, None]
        thirds = keys.reshape(3, self.count, 16, 3).mean(axis=3) / reference[None, :, None]
        total = octaves.mean(axis=2)
        peaks = power[0].reshape(self.count, -1) / reference[:, None]
        tuned = peaks[:, ::self.points]
        # Penalize channel bias, correlation, broad colour and individual
        # whistles. A low average error can still hide a single loud note.
        score = (1.4 * rms(total[1]) + .95 * rms(total[2]) + .85 * rms(octaves[0] - 1)
                 + rms(octaves[1]) + .8 * rms(octaves[2]) + .85 * rms(thirds[0] - 1)
                 + .5 * rms(thirds[1:]) + .32 * rms(keys[0] / reference[:, None, None] - 1)
                 + .46 * rms(np.maximum(0, peaks - 3.6)) + .48 * rms(np.maximum(0, tuned - 2.5))
                 + .26 * rms(np.maximum(0, .18 - tuned)) + .43 * rms(reference / reference.mean() - 1))
        if report:
            balance = 10 * np.log10((1 + total[1]) / (1 - total[1]))
            print(f"score {score:.4f}   L/R rms {rms(balance):.2f} dB   "
                  f"highest tuned note {10 * np.log10(tuned.max()):.2f} dB above mean")
        return score

    def search(self, rng):
        positions = START.copy()
        y = self.hear(positions)
        best = self.score(y)
        for _ in range(4):
            for i in rng.permutation(24):
                ear = np.argmax(abs(EARS[i]))
                wave = self.wave[:, i] * EARS[i, ear]
                angle = -self.phase[:, 0]
                length = self.lengths[:, i]
                rest = y[:, ear] - wave * np.exp(angle * np.round(positions[i] * length))
                options = START[i] + rng.uniform(-.14, .14, 17)
                for pos in np.round(np.clip(options, .066, .966), 4):
                    y[:, ear] = rest + wave * np.exp(angle * np.round(pos * length))
                    cost = self.score(y)
                    if cost < best:
                        best, positions[i] = cost, pos
                y[:, ear] = rest + wave * np.exp(angle * np.round(positions[i] * length))
        return positions


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--search", action="store_true", help="run the seeded coordinate searches")
    args = parser.parse_args()
    rng = np.random.default_rng(160091)
    settings = [dict(size=3.7, decay=545, rise=1, diffusion=.6, late=.55),
                dict(size=6.7, decay=1100, rise=6, diffusion=.85, late=.81),
                dict(size=10.5, decay=1520, rise=11, diffusion=.82), {}, dict(rate=44100),
                dict(late=1, rise=0, decay=2900), dict(size=17.5, decay=2500, diffusion=.76),
                dict(size=22, decay=3200, late=.88, rise=17, diffusion=.92),
                dict(size=32, decay=4200, late=.84, rise=45, diffusion=.85),
                dict(size=44, decay=7200, late=.91, rise=73, diffusion=.96), *rooms(580, 29)]
    # Place the pickups without matching a particular head's diffraction
    # curve. Check the full response, including that curve, on other rooms.
    fit = Study(settings, 8, rng, wrap_bass=False)
    check = Study(list(rooms(591, 56)), 12, np.random.default_rng(82))
    candidates = {"junctions": np.ones(24), "initial": START, "script": table("position")}
    if args.search:
        for i in range(4):
            positions = fit.search(rng)
            print(f"Candidate {i + 1}", positions.round(4), flush=True)
            candidates[f"candidate {i + 1}"] = positions
    for name, study in (("Fit", fit), ("Held out", check)):
        print(f"{name} ({study.count} rooms)")
        for label, positions in candidates.items():
            print(f"{label:12}", end="")
            study.score(study.hear(positions), report=True)


if __name__ == "__main__":
    main()
