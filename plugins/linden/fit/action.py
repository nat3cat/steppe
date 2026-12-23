# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Measure timing and low resonances in the separate key and pedal recordings."""

import argparse
from pathlib import Path

import numpy as np
from scipy.signal import find_peaks
import soundfile as sf

from measure import db, spectrum


def events(path):
    x, rate = sf.read(path, always_2d=True)
    block = round(.001 * rate)
    n = len(x) // block
    energy = db(np.mean(x[:n * block].reshape(n, -1) ** 2, axis=1))
    smooth = np.convolve(energy, np.ones(5) / 5, "valid")
    peaks = find_peaks(smooth, distance=16, prominence=3)[0]
    # Keep two distinct knocks. An incidental scrape late in a file can
    # outlast either, so a duration alone says little about the mechanism.
    times = np.sort(peaks[np.argsort(-smooth[peaks])[:2]])
    gap = np.diff(times)[0] * block * 1000 / rate if len(times) == 2 else np.nan
    hz, power = spectrum(x[:rate], rate, 65536)
    main = hz[np.argmax(power)]
    duration = np.sum(energy > energy.max() - 24) * block * 1000 / rate
    return gap, duration, main, np.average(hz, weights=power)


def summary(root):
    groups = (("key return", "rel[0-9]*"), ("pedal down", "pedalD*"), ("pedal up", "pedalU*"))
    print("source         n  gap (ms)  active (ms)  peak (Hz)  centroid (Hz)")
    for name, pattern in groups:
        rows = [events(x) for x in sorted(root.glob(f"Salamander*/Samples/{pattern}.flac"))]
        if not rows:
            raise SystemExit(f"Missing {name} recordings under {root}")
        gap, active, peak, centre = np.nanmedian(rows, axis=0)
        print(f"{name:13} {len(rows):2} {gap:9.1f} {active:12.1f} {peak:10.1f} {centre:14.1f}")


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("root", type=Path, help="parent of the extracted grand piano library")
    summary(cli.parse_args().root)
