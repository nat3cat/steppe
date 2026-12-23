# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Estimate the motion of the heads and the distribution of plate and wire energy."""

import argparse
from pathlib import Path

import numpy as np
from scipy.optimize import least_squares
from scipy.signal import butter, find_peaks, sosfilt, sosfiltfilt
from scipy.stats import theilslopes
import soundfile as sf

RATE = 48000
EDGES = (0, 90, 180, 355, 710, 1420, 2840, 5680, 11360, 18800)
TIMES = (0, 3, 7, 15, 25, 40, 65, 100, 150, 220, 320, 500, 750, 1100, 1700, 2500)
# Search intervals for the strongest *low* membrane mode. A short time
# aperture is enough for the smaller heads, but biases bass estimates high.
TRACKS = {
    "kick": (33, 95, 26, 330, 40.6),
    "kick2": (33, 95, 26, 330, 40.6),
    "loTom": (53, 111, 30, 950, 60.3),
    "hiTom": (118, 190, 16, 950, 134.),
    "snare": (169, 286, 9, 95, 205.4),
    "snareOFF": (169, 286, 9, 150, 205.4),
    "snare2": (122, 219, 13, 67, 150.5),
    "snare2OFF": (122, 219, 13, 135, 150.5),
}


def collection(root):
    """Require the identified distribution. Read its licence before using these tools."""
    licence = (root / "REAMDE").read_text(encoding="utf-8")
    if "creativecommons.org/licenses/by-sa/3.0/" not in licence or "Alexander Holm" not in licence:
        raise ValueError("Check the kit and the terms in REAMDE")
    return root / "OH"


def layers(folder):
    """Find the take families regardless of the starting take number."""
    names = set()
    for path in folder.glob("*.wav"):
        name, _, index = path.stem.rpartition("_")
        if index.isdigit():
            names.add(name.replace("_OH_", "_"))
    return sorted(names)


def takes(folder, name):
    piece, layer = name.rsplit("_", 1)
    matches = []
    for stem in (f"{piece}_OH_{layer}", name):
        for path in folder.glob(f"{stem}_*.wav"):
            index = path.stem.rsplit("_", 1)[1]
            # Non-numeric fragments and a long, uncut sequence among the
            # soft kicks are not single strikes.
            if index.isdigit() and sf.info(path).duration < 16:
                matches.append((int(index), path))
    if not matches:
        raise ValueError(f"No isolated takes for {name} under {folder}")
    return [p for _, p in sorted(matches)]


def read(path):
    x, sr = sf.read(path, always_2d=True)
    if sr != RATE or x.shape[1] != 2:
        raise ValueError(f"Expected 48 kHz stereo at {path}")
    peak = np.max(abs(x), axis=1)
    if not len(peak) or not np.isfinite(peak.max()) or peak.max() <= 0:
        raise ValueError(f"Expected an audible take at {path}")
    first = int(np.argmax(peak >= .055 * peak.max()))
    return x[max(0, first - 32):]


def db(x):
    return 20 * np.log10(np.maximum(x, 1e-7))


def energy(x):
    return np.sqrt(np.mean(x * x))


def numbers(x):
    return " ".join(f"{n:5.1f}" if np.isfinite(n) else "    -" for n in x)


def analyse(x, start, end, size=0):
    """One-sided power per bin, summed after squaring each microphone."""
    a = x[round(start * RATE / 1000):round(end * RATE / 1000)]
    if len(a) < 24:
        return None, None
    n = max(size, len(a))
    w = np.hanning(len(a))
    spec = np.fft.rfft(a * w[:, None], n, axis=0)
    power = 2 * np.mean(abs(spec) ** 2, axis=1) / (n * np.dot(w, w))
    return np.fft.rfftfreq(n, 1 / RATE), power


def bands(x, start, end):
    f, power = analyse(x, start, end, 4096)
    if f is None:
        return np.full(len(EDGES) - 1, np.nan)
    return db(np.sqrt(np.histogram(f, EDGES, weights=power)[0]))


def balance(x):
    a = x[:RATE // 4]
    return db(energy(a[:, 1]) / energy(a[:, 0])), np.corrcoef(a.T)[0, 1]


def envelope(x):
    result = []
    for a, b in zip(TIMES, TIMES[1:]):
        section = x[a * 48:b * 48]
        result.append(db(energy(section)) if len(section) else np.nan)
    return np.asarray(result)


def median(x):
    """Ignore the late windows missing from short cuts."""
    masked = np.ma.masked_invalid(np.asarray(x))
    return np.ma.median(masked, axis=0).filled(np.nan)


def ring_times(strikes, splash):
    """Amplitude e-folds of neighbouring rim and bow modes, in milliseconds."""
    windows = [(150, 360), (370, 610), (670, 890), (895, 1240),
               (1250, 1630), (1820, 2350), (2430, 2910)]
    modes = [(385, 410), (510, 539)] if splash else [(437, 467), (618, 643)]
    modes += [(1320, 1393), (2499, 2535), (3800, 3940), (4780, 4890)]
    levels = []
    for start, end in windows:
        readings = []
        for x in strikes:
            if len(x) >= end * 48:
                f, p = analyse(x, start, end)
                readings.append([db(np.sqrt(p[(f >= lo) & (f < hi)].sum())) for lo, hi in modes])
        if readings:
            levels.append([(start + end) / 2, *median(readings)])
    if len(levels) < 4:
        return np.full(len(modes), np.nan)
    time, *signals = np.asarray(levels).T
    slopes = [theilslopes(y, time).slope for y in signals]
    return np.asarray([-db(np.e) / s if s < 0 else np.nan for s in slopes])


def show_rings(label, strikes, splash):
    frequencies = "398 520" if splash else "450 626"
    print(f"  {label} ring ms near {frequencies} 1360 2519 3910 4837 Hz",
          numbers(ring_times(strikes, splash)))


def profile(x):
    x = x / abs(x).max()
    return np.r_[balance(x), envelope(x), bands(x, 0, 100)]


def compare(paths, model):
    delta = profile(model) - median([profile(read(path)) for path in paths])
    print(f"   peak-normalised difference, R/L {delta[0]:+.1f} dB, correlation {delta[1]:+.2f}")
    print("   envelope dB  ", numbers(delta[2:len(TIMES) + 1]))
    print("   band dB      ", numbers(delta[len(TIMES) + 1:]))


def centre(x, lo, hi, when, width):
    length = min(1.8 * when, width * 2, 1.4 * width + .15 * when)
    f, p = analyse(x, when - length / 2, when + length / 2, 32768)
    if f is None:
        return np.nan
    j, limit = np.searchsorted(f, (lo, hi))
    k = j + np.argmax(p[j:limit])
    a, b, c = np.sqrt(p[k - 1:k + 2])
    offset = .5 * (a - c) / (a + c - 2 * b + 1e-24)
    return f[k] + np.clip(offset, -.5, .5) * f[1]


def motion(layer, strikes):
    lo, hi, width, end, base = TRACKS[layer]
    times = np.geomspace(.5 * width, end, 18)
    tracks = np.array([[centre(x, lo, hi, t, width) for t in times] for x in strikes])
    actual = median(tracks)
    # Fix the asymptote from the long windows. A free asymptote in a
    # short snare decay is indistinguishable from the slow relaxation.
    scale = np.maximum(.9, median(abs(tracks - actual)))
    durations = (6, 69) if layer.startswith(("kick", "snare")) else (38, 215)

    def residual(params):
        fast, short, slow, long = params
        predicted = base * (1 + fast * np.exp(-times / short) + slow * np.exp(-times / long))
        return ((actual - predicted) / scale)[np.isfinite(actual)]

    solve = least_squares(residual, (.28, durations[0], .1, durations[1]), loss="soft_l1",
                          bounds=([0, durations[0] * .36, 0, durations[1] * .3],
                                  [2.3, durations[0] * 2.3, .52, durations[1] * 1.8]))
    print("  centres ms    ", numbers(times))
    print("  median Hz     ", numbers(actual))
    print("  base %.1f Hz, fast %.3f in %.2f ms, slow %.3f in %.2f ms" % (base, *solve.x))


def resonances(x, start, end):
    """Prominent modes and effective occupied fraction in each broad band."""
    f, power = analyse(x, start, end)
    if f is None:
        return
    spacing = 8 if start >= 1100 else 15
    peaks = find_peaks(power, distance=max(1, round(spacing / f[1])))[0]
    strongest = peaks[np.argsort(-power[peaks])][:8]
    occupied = []
    for lo, hi in zip(EDGES[3:], EDGES[4:]):
        part = power[(f >= lo) & (f < hi)]
        if len(part) == 0:
            occupied.append(np.nan)
            continue
        p = part / (part.sum() + 1e-30)
        occupied.append(100 * np.exp(-np.sum(p * np.log(p * len(p) + 1e-30))))
    print("  peaks Hz      ", numbers(f[strongest]))
    print("  occupation %  ", numbers(occupied))


def movement(x, start=63, end=1070, hop=8):
    """Depth and dominant rate of fluctuations after removing the decay."""
    span = x[:end * 48]
    delta = hop * 48
    result = []
    for low, high in ((350, 720), (720, 2100), (2100, 5000), (5000, 10000), (10000, 18000)):
        region = butter(4, (low, high), btype="bandpass", fs=RATE, output="sos")
        y = sosfilt(region, span, axis=0)[start * 48:]
        count = len(y) // delta
        if count < 16:
            result.append((np.nan, np.nan))
            continue
        trace = db(np.sqrt((y[:count * delta]**2).reshape(count, -1).mean(axis=1)))
        t = np.arange(count) * hop / 1000
        deviation = trace - np.polyval(np.polyfit(t, trace, 2), t)
        depth = np.percentile(deviation, 90) - np.percentile(deviation, 10)
        spectrum = np.fft.rfft(deviation * np.hanning(count), 2048)
        freq = np.fft.rfftfreq(2048, hop / 1000)
        result.append((depth, freq[np.argmax(abs(spectrum))]))
    return np.array(result)


def arrivals(x):
    """Timing of the two direct stick pulses and the first low edge motion."""
    tip = x[:240]
    lag = np.argmax(np.correlate(*tip.T, mode="full")) - len(tip) + 1
    start = x[:1488]
    crest = db(abs(start).max() / energy(start))
    low = butter(4, 790, fs=RATE, output="sos")
    flex = sosfiltfilt(low, x[:2400], axis=0)[:960]
    peaks = np.max(abs(flex), axis=0) / np.max(abs(x))
    times = np.argmax(abs(flex), axis=0) / 48
    return np.r_[lag / 48, crest, times, peaks]


def show_arrivals(label, values):
    lag, crest, left, right, a, b = values
    print(f"  {label} L-R {lag:+.2f} ms, crest {crest:.1f} dB,"
          f" low peak L/R {a:.2f}/{b:.2f} at {left:.1f}/{right:.1f} ms")


def wires(x, layer):
    """Separate the spread of the shell from modulation of the strainer."""
    pitch = TRACKS[layer][-1]
    first = x[:48 * 240]
    shell = butter(4, (250, 600), btype="bandpass", fs=RATE, output="sos")
    body = sosfilt(shell, first, axis=0)
    spread = []
    for a, b in ((0, 8), (8, 37), (37, 96), (96, 222)):
        l, r = body[48 * a:48 * b].T
        spread.append(db(energy(l - r) / energy(l + r)))

    # Look for a whole bed of wires moving in unison with the head.
    # A noise envelope with the correct decay can still sound pitched.
    detail = butter(3, (2900, 15000), btype="bandpass", fs=RATE, output="sos")
    wire = sosfilt(detail, first, axis=0)
    power = (wire ** 2).mean(axis=1)
    slow = sosfiltfilt(butter(3, 53, fs=RATE, output="sos"), power)
    follow = sosfiltfilt(butter(3, 1103, fs=RATE, output="sos"), power)
    modulation = []
    for a, b in ((6, 65), (60, 210)):
        section = slice(48 * a, 48 * b)
        baseline = np.maximum(.17 * np.mean(power[:48 * b]), slow[section])
        trace = follow[section] / baseline
        t = np.arange(len(trace)) / RATE
        window = np.hanning(len(trace))
        component = np.dot(window * (trace - np.mean(trace)), np.exp(-2j * np.pi * pitch * t))
        modulation.append(db(2 * abs(component) / window.sum()))
    return np.r_[spread, modulation]


def show_wires(label, values):
    print(f"  {label} shell S/M dB {numbers(values[:4])}, wire modulation dB {numbers(values[4:])}")


def measure(folder, name):
    paths = takes(folder, name)
    strikes = [read(path) for path in paths]
    layer = name.rsplit("_", 1)[0]
    print(f"{name} ({len(paths)} takes)")
    if layer in TRACKS:
        motion(layer, strikes)
    pan, corr = median([balance(x) for x in strikes])
    print(f"  R/L {pan:+.1f} dB, correlation {corr:.2f}")
    print("  envelope dB   ", numbers(median([envelope(x) for x in strikes])))
    if layer.startswith(("hihatOpen", "crash", "ride", "china")) and "Choke" not in layer:
        depth, speed = median([movement(x) for x in strikes]).T
        print("  motion dB     ", numbers(depth))
        print("  motion Hz     ", numbers(speed))
    if layer.startswith(("ride", "crash", "china", "bellchime", "splash")) and "Choke" not in layer:
        show_arrivals("strike", median([arrivals(x) for x in strikes]))
    if layer in ("snare", "snare2"):
        show_wires("bed", median([wires(x, layer) for x in strikes]))
    if layer in ("hihatOpen", "hihatFootStomp"):
        show_rings("rim", strikes, layer == "hihatFootStomp")
    windows = [(0, 8), (8, 26), (26, 61), (61, 130), (130, 310), (310, 610), (610, 1100)]
    if layer in ("bellchime", "china1", "china2", "splash1", "hihatOpen", "hihatFootStomp"):
        # Low modes in the rolled lips and the bell survive the hiss
        # by several seconds. A single early decay fit misses them.
        windows += [(1100, 1700), (1700, 2300), (2300, 3000), (3340, 4040), (6100, 6800)]
    for start, end in windows:
        if max(map(len, strikes)) <= 48 * start:
            break
        print(f"  {start:4d}-{end:4d} ms  ", numbers(median([bands(x, start, end) for x in strikes])))
        if start >= 8:
            # Never average narrow peaks between takes. A representative
            # strike exposes the isolated rings that an octave total misses.
            resonances(strikes[min(2, len(strikes) - 1)], start, end)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("kit", type=Path, help="Salamander Drumkit v1, the folder with REAMDE and OH")
    parser.add_argument("layers", nargs="*", help="e.g. kick_FF snare_Ghost ride2_MP, default all")
    args = parser.parse_args()
    recordings = collection(args.kit)
    print("Envelope starts in ms", TIMES[:-1])
    print("Band edges in Hz", EDGES, "Occupation starts at 355 Hz.")
    print("Motion bands in Hz", (350, 720, 2100, 5000, 10000, 18000))
    for source in args.layers or layers(recordings):
        measure(recordings, source)
