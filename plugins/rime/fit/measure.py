# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Find audible modes, decay and stereo phase in a local VSCO CE 1.1.0 bank.

A note here is one gesture on the original surface. The four bow strokes
and four rubs occupy separate keys in the bank. Each group of mallet blows
uses one tool setting throughout the velocity range.
"""

import argparse
from dataclasses import dataclass
from pathlib import Path

import numpy as np
import soundfile as sf
from scipy import signal


@dataclass(frozen=True)
class Take:
    group: str
    path: Path
    velocity: float
    params: dict
    hold: float
    start: float
    stop: float
    window: float = .26


def takes(library):
    folder = library / "Percussion"

    # point, span, pressure, speed, motion, grain, colour, flex, stroke, catch, lift
    bows = [
        (42, 65, 40, 51, 57, 77, 66, 78, 2154, 2.4, 5.82),
        (14, 51, 52, 48, 47, 88, 44, 32, 820, 22, 1.26),
        (76.7, 86, 55, 64, 81, 100, 67, 25, 2252, 1.5, 5.8),
        (53, 78, 59, 63, 37, 100, 96, 21, 1403, 16, 4.61),
    ]
    rubs = [
        (28, 58, 72, 41, 75, 93, 60, 42, 1280, 8, 1.52),
        (87, 45, 55, 65, 37, 53, 75, 23, 1893, 13, 1.93),
        (35, 52, 64, 62, 67, 94, 84, 19, 2070, 5.8, 6.52),
        (39, 32, 50, 76, 43, 75, 65, 61, 273, 6.3, 4.75),
    ]
    for gesture, rows, surface, tool, file, decay in (
        ("bow", bows, "cymbal", "bow", "susCymb1-bow-{}.wav",
         [(6.6, 14), (1.21, 2.5, .17), (6.4, 10.4), (4.63, 7.2)]),
        ("rub", rubs, "skin", "rubber", "bassdrum_rub{}_v1.wav",
         [(1.66, 3.5), (2.22, 5.8), (7.42, 9.4), (4.82, 6.6)]),
    ):
        for i, (point, span, load, speed, motion, grain, colour, flex, stroke, catch, hold) in enumerate(rows):
            patch = dict(surface=surface, tool=tool, pitch="natural", point=point, ribbon=span,
                         pressure=load, speed=speed, motion=motion, grain=grain, colour=colour,
                         flex=flex, stroke=stroke, damping=catch)
            yield Take(f"{gesture}-{i+1}", folder / file.format(i+1), .91, patch, hold, *decay[i])

    def patch(surface, tool, point, pressure, grain, colour, flex, ring, damping, **other):
        return dict(surface=surface, tool=tool, pitch="natural", point=point, pressure=pressure,
                    grain=grain, colour=colour, flex=flex, ring=ring, damping=damping, **other)

    # The four adjacent regions on key 46 end at velocities 33, 64, 97 and 127.
    gong = patch("gong", "mallet", 25, 99, 54, 96, 33, 104, 1.7)
    for layer, velocity, after in (("p", .231, .41), ("mf", .471, .63),
                                   ("f", .707, .71), ("fff", .949, .81)):
        yield Take("gong", folder / f"gongHit_{layer}.wav", velocity, gong, .71, after, 10.4)

    bell = patch("cymbal", "mallet", 14, 84, 39, 87, 27, 113, 4.3)
    for layer, velocity in (("pp", .29), ("mf", .66), ("fff", .97)):
        yield Take("bell", folder / f"susCymb1-hit-bell_{layer}.wav", velocity,
                   bell, .52, .14, 3.74, .203)

    scrape = patch("gong", "scraper", 34, 93, 56, 100, 52, 116, 1.9,
                   ribbon=70, speed=6, motion=72, stroke=465)
    for layer, velocity in (("pp", .346), ("mf", .874)):
        yield Take("scrape-gong", folder / f"gongscrape_{layer}.wav", velocity,
                   scrape, .53, .56, 4.31)

    cymbal = patch("cymbal", "scraper", 38, 75, 81, 98, 34, 119, 2.2,
                   ribbon=43, speed=45, motion=52, stroke=409)
    steel = patch("ring", "mallet", 35, 75, 85, 44, 33, 104, 8)
    for i in (1, 2):
        yield Take("scrape-cymbal", folder / f"susCymb1-scrape{i}_v1.wav", .91,
                   cymbal, .47, .46, 3.8)
        yield Take("ring", folder / f"vibraring_v1_rr{i}.wav", .91, steel, .54, .12, 1.61, .183)


def examine(take, count):
    """Turn of a decaying mode between overlapping microphone observations."""
    x, rate = sf.read(take.path, always_2d=True)
    if x.shape[1] != 2 or not np.all(np.isfinite(x)):
        raise ValueError(f"Expected two finite microphone channels in {take.path}")
    x = signal.sosfilt(signal.butter(2, 22, fs=rate, btype="highpass", output="sos"), x, axis=0)
    n = round(take.window * rate)
    hop = round(.028 * rate)
    starts = np.arange(round(take.start * rate), min(len(x), round(take.stop * rate)) - n, hop)
    if len(starts) < 5:
        raise ValueError(f"Incomplete decay in {take.path}")
    win = np.hanning(n)
    size = max(n, 65536)
    spectrum = np.fft.rfft(x[starts[0]:starts[0]+n] * win[:, None], n=size, axis=0)
    power = (abs(spectrum)**2).sum(axis=1)
    if power.max() <= 1e-15:
        raise ValueError(f"Silent window in {take.path}")
    peaks = signal.find_peaks(power, distance=max(1, 8 * size / rate))[0]
    bins = peaks[np.argsort(-power[peaks])[:count]]
    frequency = bins * rate / size

    # Project both channels onto the same local sinusoid. A sum of
    # microphone energies keeps opposite polarities from erasing a mode.
    times = np.arange(n) / rate
    probe = np.exp((-2j * np.pi) * frequency[:, None] * times) * win
    frames = np.lib.stride_tricks.sliding_window_view(x, n, axis=0)[starts]
    tracks = (frames.reshape(-1, n) @ probe.T).reshape(len(starts), 2, -1)
    energy = (abs(tracks)**2).sum(axis=1)
    level = 10 * np.log10(np.maximum(energy / power.max(), 1e-15))
    turn = np.sum(tracks[1:] * tracks[:-1].conj(), axis=1)
    offset = np.angle(turn * np.exp((-2j * np.pi * hop / rate) * frequency))
    pitch = frequency + offset * (rate / (2 * np.pi * hop))
    for i, db in enumerate(level.T):
        keep = (db > -48) & (db > db[0] - 25)
        both = keep[1:] & keep[:-1]
        if both.sum() < 4:
            continue
        hz = pitch[both, i]
        time = starts[keep] / rate
        slope, intercept = np.polyfit(time, db[keep], 1)
        residual = np.std(db[keep] - intercept - time * slope)
        l, r = tracks[keep, :, i].T
        mid = l + r
        side = l - r
        # Least squares complex pickup gain relative to the centre mic.
        ratio = np.vdot(mid, side) / max(np.vdot(mid, mid).real, 1e-20)
        stable = slope < -.5 and np.std(hz) < 1.9 and residual < 3
        decay = f"{-60/slope:.2f}" if stable else "-"
        yield np.median(hz), db[0], decay, np.std(hz), residual, ratio


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("library", type=Path)
    parser.add_argument("--group", action="append")
    parser.add_argument("--modes", type=int, default=12)
    args = parser.parse_args()
    if not 1 <= args.modes <= 96:
        parser.error("choose 1 to 96 modes")
    selected = [t for t in takes(args.library) if not args.group or t.group in args.group]
    if not selected:
        parser.error("no matching gesture")
    print("take,frequency_hz,level_db,t60_s,pitch_sd_hz,residual_db,side_real,side_imag")
    for take in selected:
        for hz, db, decay, spread, error, stereo in examine(take, args.modes):
            print(f"{take.path.stem},{hz:.3f},{db:.2f},{decay},{spread:.3f},{error:.2f},"
                  f"{stereo.real:.3f},{stereo.imag:.3f}")


if __name__ == "__main__":
    main()
