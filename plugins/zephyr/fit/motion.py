# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Measure the pitch, level and colour changes within the wind player's breath."""

import numpy as np
import soundfile as sf
from scipy.signal import windows

from measure import arguments, cli, comparisons, db, envelope


def pulse(x, interval):
    """Strongest sinusoidal modulation in the musical vibrato band, peak depth."""
    n = 8192
    window = windows.hann(len(x))
    amplitude = np.abs(np.fft.rfft((x - np.mean(x)) * window, n)) * 2 / window.sum()
    hz = np.fft.rfftfreq(n, interval)
    amplitude[(hz < 3) | (hz > 9)] = 0
    i = np.argmax(amplitude)
    return hz[i], amplitude[i]


def register_mix(x, rate, hz, onset):
    """Look for an overblown pipe's lower modes before and after it settles."""
    width = round(rate * max(.08, 15 / hz))
    window = windows.blackmanharris(width)
    bins = 4 * width
    order = np.fft.rfftfreq(bins, 1 / rate) / hz
    use = (order > .20) & (order < 6.9)
    gap = np.abs(order[use] - np.round(order[use]))
    masks = [gap < .14, gap > .445, np.abs(gap - 1 / 3) < .055]
    values = []
    for offset in (.025, .40):
        start = round((onset + offset) * rate)
        spec = np.fft.rfft(x[start:start + width].T * window, bins)
        power = (np.abs(spec[:, use]) ** 2).sum(axis=0)
        main, half, third = [max(1e-30, np.max(power[m])) for m in masks]
        values.extend((10 * np.log10(half / main), 10 * np.log10(third / main)))
    return values


def analyze(take, path):
    with sf.SoundFile(path) as wav:
        rate = wav.samplerate
        x = wav.read(round(4 * rate), always_2d=True)
    onset = envelope(np.sqrt(np.mean(x * x, axis=1)), rate, False)[0]
    # Resolve the low bassoon partials while still following a rapid flutter.
    width = 2 * round(max(.027, 3.75 / take.hz) * rate / 2)
    stride = round(rate * .004)
    window = windows.hann(width, sym=False)
    order = np.arange(1, 17)
    order = order[take.hz * order < 0.44 * rate]
    omega = 2 * np.pi * take.hz / rate
    kernel = window[:, None] * np.exp(-1j * omega * np.arange(width)[:, None] * order)
    frames = np.lib.stride_tricks.sliding_window_view(x, width, axis=0)[::stride]
    bands = (frames @ kernel) / window.sum()
    times = (np.arange(len(bands) - 1) * stride + width / 2) / rate
    power = np.abs(bands[:-1]) ** 2
    total = np.maximum(1e-20, power.sum(axis=(1, 2)))

    # Strip out the carrier. Individual harmonics advance at multiples of
    # the fundamental, even when a low reed barely radiates the first one.
    advance = np.angle(bands[1:] * bands[:-1].conj() * np.exp(-1j * omega * stride * order))
    detune = np.sum(advance * power / order, axis=(1, 2)) / (total * omega * stride)
    cents = 1200 * np.log2(1 + np.clip(detune, -.5, .5))
    level = db(np.sqrt(total))
    colour = np.sum(power * order, axis=(1, 2)) / total
    early = (times >= onset + .010) & (times < onset + .065)
    held = (times >= .72) & (times < 3.5)
    speed, pitch = pulse(cents[held], stride / rate)
    am_rate, swell = pulse(level[held], stride / rate)
    trend = (np.median(level[(times > 3.15) & (times < 3.65)]) -
             np.median(level[(times > .32) & (times < .82)]))
    return [np.median(cents[early]) - np.median(cents[held]),
            np.median(colour[early]) / np.median(colour[held]),
            np.std(cents[held]), speed, pitch, np.std(level[held]), am_rate, swell, trend,
            *register_mix(x, rate, take.hz, onset)]


def display(values):
    return " ".join(f"{v:6.2f}" for v in values)


def main():
    args = arguments(__doc__, ("long", "vibrato", "expressive"))
    print("key vel  from   glide colour   sdCT FM(Hz) FM(ct)   sddB AM(Hz) AM(dB)  trend"
          "   1/2a   1/3a   1/2b   1/3b")
    for rows in comparisons(args, analyze, 4.0):
        for i, label in enumerate(("VSCO", "model"), 1):
            if rows[0][i] is None:
                continue
            if not args.summary:
                for item in rows:
                    print(f"{item[0].key:3d} {item[0].velocity:.2f} {label:5} {display(item[i])}")
            print(f"median   {label:5} {display(np.median([item[i] for item in rows], axis=0))}")


if __name__ == "__main__":
    cli(main)
