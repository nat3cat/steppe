# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Fit the steady brass model or compare a built Aurora to a local VSCO 2 CE."""

import argparse
import json
import os
import re
import subprocess
import tempfile
from collections import defaultdict
from contextlib import nullcontext
from dataclasses import dataclass
from pathlib import Path

import numpy as np
import soundfile as sf
from scipy.fft import irfft, next_fast_len, rfft
from scipy.ndimage import gaussian_filter1d
from scipy.optimize import least_squares
from scipy.signal import butter, sosfiltfilt

FOLDERS = {"Trumpet": "trumpet", "F Horn": "horn", "Tenor Trombone": "trombone", "Tuba": "tuba"}
TYPES = {"sus": "open", "stac": "short", "harmonM-sus": "wah", "straightM-sus": "straight",
         "mute": "stopped", "susvib": "vibrato", "vib": "vibrato"}
STUDY = {"Sustain": "open", "Short": "short", "Vibrato": "vibrato", "Buzz": "buzz", "Fall": "fall"}
MODES = np.arange(1, 57)
SPLIT = {"trumpet": 68, "horn": 53, "trombone": 49, "tuba": 43}
ENTRANCE_MS = (30, 80, 160)


@dataclass(frozen=True, order=True)
class Note:
    instrument: str
    playing: str
    key: int
    layer: int


def sources(root, instrument, study=False):
    takes = defaultdict(list)
    folders = {"OldTrombone": "trombone"} if study else FOLDERS
    for folder, name in folders.items():
        if instrument and name != instrument:
            continue
        for path in sorted((root / "Brass" / folder).glob("*/*.wav")):
            playing = (STUDY if study else TYPES).get(path.parent.name)
            match = re.search(r"_([A-G]#?)(\d)(?:_v(\d+))?_", path.name)
            if not playing or not match:
                continue
            pc, octave, layer = match.groups()
            # VSCO's C3 is pitch_keycenter=60 in its mappings.
            key = 12 * (int(octave) + 2) + "C C# D D# E F F# G G# A A# B".split().index(pc)
            takes[Note(name, playing, key, int(layer or 1))].append(path)
    if not takes:
        raise SystemExit("No VSCO brass recordings found. Pass the folder containing Brass.")
    return takes


def db(x):
    return 20 * np.log10(np.maximum(x, 1e-10))


def centres(freq, magnitude):
    power = magnitude ** 2
    return (freq * power).sum(axis=-1) / power.sum(axis=-1), (
        (freq * magnitude).sum(axis=-1) / magnitude.sum(axis=-1))


def spectrum(x, rate, nominal):
    # Combine microphone powers, never voltages. Otherwise an off-axis pair
    # can turn the most audible partial into an apparent zero.
    n = next_fast_len(4 * len(x))
    window = np.hanning(len(x))
    spec = rfft(x * window[:, None], n, axis=0)
    power = np.mean(np.abs(spec) ** 2, axis=1)
    h = MODES[MODES * nominal < min(12000.0, 0.42 * rate)]
    width = max(2, int(0.32 * nominal * n / rate))
    hz = nominal
    for _ in range(2):
        base = np.rint(h * hz * n / rate).astype(int)
        bins = base[:, None] + np.arange(-width, width + 1)
        best = base + np.argmax(power[bins], axis=1) - width
        a, b, c = np.log(power[[best - 1, best, best + 1]] + 1e-30)
        dx = np.clip(0.5 * (a - c) / (a + c - 2 * b - 1e-12), -0.5, 0.5)
        amp = np.exp(0.5 * (b - 0.25 * (a - c) * dx))
        hz = np.clip(np.average((best + dx) * rate / n / h, weights=amp ** 2 * h),
                     0.94 * nominal, 1.06 * nominal)
    freq = hz * h
    centre, bright = centres(freq, amp)
    # Count only bins between resolved partials, outside the main lobes.
    f = np.arange(len(power)) * rate / n
    far = np.abs((f + 0.5 * hz) % hz - 0.5 * hz) > max(2.25 * rate / len(x), 0.21 * hz)
    floor = db(np.sqrt(power[far & (f < 1800)].sum() / power.sum()))
    normal = amp / np.linalg.norm(amp)
    return (1200 * np.log2(hz / nominal), centre, bright, floor), np.pad(
        db(normal), (0, len(MODES) - len(h)), constant_values=-120)


def periodicity(x, rate, nominal, lowest):
    # A short fall moves too quickly for a stationary harmonic fit.
    # Correct the autocorrelation for the falling overlap of the window.
    w = np.hanning(len(x))
    n = next_fast_len(2 * len(w))
    power = (np.abs(rfft(x * w[:, None], n, axis=0)) ** 2).sum(axis=1)
    low, high = round(rate / (1.1 * nominal)), round(rate / (lowest * nominal))
    weight = irfft(np.abs(rfft(w, n)) ** 2, n)[:high + 2]
    corr = irfft(power, n)[:high + 2] / weight
    corr /= corr[0]
    lag = low + np.argmax(corr[low:high + 1])
    a, b, c = corr[lag - 1:lag + 2]
    delta = np.clip(0.5 * (a - c) / (a + c - 2 * b - 1e-12), -0.5, 0.5)
    return 12 * np.log2(rate / ((lag + delta) * nominal)), b


def power_centre(x, rate):
    # Include the sidebands of a growl as well as the pitched sound.
    power = (np.abs(rfft(x * np.hanning(len(x))[:, None], axis=0)) ** 2).sum(axis=1)
    return np.average(np.arange(len(power)) * rate / len(x), weights=power)


def gesture(x, rate, f0, playing):
    # Several takes have strong rumble near 28 Hz, below the slide's range.
    x = sosfiltfilt(butter(4, 59, fs=rate, btype="highpass", output="sos"), x, axis=0)
    hop = round(rate / 1000)
    energy = (x[:len(x) // hop * hop] ** 2).reshape(-1, hop, x.shape[1]).mean(axis=(1, 2))
    roll = playing == "buzz"
    amp = np.sqrt(gaussian_filter1d(energy, 2.5 if roll else 4))
    if amp.max() <= 1e-8:
        raise ValueError(f"Silent {playing} at {f0:.1f} Hz")
    amp /= amp.max()
    active = np.flatnonzero(amp > (0.13 if roll else 0.1))
    start, end = active[0], active[-1]
    if roll:
        # Remove the breath envelope before looking for a tongue rate.
        i, j = start + 190, min(end - 90, start + 1370)
        pulse = amp[i:j] / gaussian_filter1d(amp[i:j], 33) - 1
        n = round(8 * rate / hop)
        strength = np.abs(rfft(np.hanning(len(pulse)) * pulse, n))
        speed = 14 + np.argmax(strength[14 * 8:50 * 8]) / 8
        _, repeat = periodicity(x[i * hop:j * hop], rate, f0, 0.92)
        return np.array([speed, np.std(pulse), repeat, power_centre(x[i * hop:j * hop], rate)])
    radius = round(0.5 * rate * min(0.067, max(0.026, 5 / f0)))
    peak = np.argmax(gaussian_filter1d(amp, 16)) * hop
    tone = x[max(0, peak - round(rate * 0.04)):peak + round(rate * 0.05)]
    result = [(end - start) * 1000 * hop / rate, power_centre(tone, rate)]
    for loss in (6, 12, 18):
        centre = np.flatnonzero(amp >= 10 ** (-loss / 20))[-1] * hop
        shift, _ = periodicity(x[centre - radius:centre + radius], rate, f0, 0.72)
        result.append(shift)
    return np.array(result)


def measure(path, note, entrances=False):
    with sf.SoundFile(path) as source:
        rate = source.samplerate
        x = source.read(2 * rate, always_2d=True)
    f0 = 440 * 2 ** ((note.key - 69) / 12)
    if note.playing in ("buzz", "fall"):
        return gesture(x, rate, f0, note.playing)
    short = note.playing == "short"
    hop = round(rate / 1000)
    energy = (x[:len(x) // hop * hop] ** 2).reshape(-1, hop, x.shape[1]).mean(axis=(1, 2))
    envelope = np.sqrt(gaussian_filter1d(energy, max(3, 460 / f0)))
    level = envelope.max() if short else np.median(envelope[320:1550])
    if level <= 1e-8:
        raise ValueError(f"Silent note at {path}")
    onset = np.argmax(envelope >= 0.1 * level)
    attack = (np.argmax(envelope >= 0.9 * level) - onset) * hop / rate
    duration = np.count_nonzero(envelope >= 0.1 * level) * hop / rate
    width = min(0.14, max(0.05, 7 / f0)) if short else min(0.21, max(0.085, 12 / f0))
    times = [np.argmax(envelope) * hop / rate] if short else np.arange(0.30, 1.56, 0.075)
    frames = [spectrum(x[max(0, round((t - width / 2) * rate)):round((t + width / 2) * rate)],
                       rate, f0) for t in times]
    measures, modes = zip(*frames)
    detune, centre, bright, residual = np.median(measures, axis=0)
    movement = np.std(np.asarray(measures)[:, 0])
    correlation = np.corrcoef(x.T)[0, 1] if x.shape[1] == 2 else 1.0
    profile = []
    if entrances and note.playing == "open":
        # Align the gesture to audible wind, so trimming at the head of a
        # take cannot move the apparent lip catch earlier or later.
        radius = round(0.5 * rate * min(0.094, max(0.019, 4 / f0)))
        for ms in ENTRANCE_MS:
            i = onset + round(0.001 * ms * rate / hop)
            window = x[max(0, i * hop - radius):i * hop + radius]
            values, _ = spectrum(window, rate, f0)
            profile.extend((values[0], db(envelope[i] / level)))
    return np.r_[centre, bright, attack * 1000, detune, movement, residual,
                 db(level), correlation, duration * 1000, np.median(modes, axis=0), profile]


def velocity(note, top):
    if note.playing == "fall":
        return 0.88
    if note.playing == "buzz":
        return 0.66 if note.layer == 1 else 0.92
    if note.playing == "vibrato":
        return 0.52 if note.layer == 1 else 0.78
    if top == 1:
        return 0.72
    if note.playing == "short" and top == 4:
        return [0.23, 0.54, 0.8, 1.0][note.layer - 1]
    return 0.25 + 0.65 * (note.layer - 1) / (top - 1)


def settings(note, alternate_trombone):
    params = {"instrument": note.instrument}
    length = 1.85
    if alternate_trombone:
        params["tenor"] = "bandstand"
    if alternate_trombone and note.playing in ("open", "vibrato", "short"):
        # These takes have a brighter bell and closer microphones.
        params.update(buzz=69, opening=59, touch=74, breath=62, motion=22,
                      vibrato=1.2, tongue=54, air=26, hall=16)
    if note.playing == "short":
        params["articulation"] = "staccato"
    elif note.playing == "fall":
        length = 0.235
        params.update(articulation="fall", release=176, hall=12, buzz=88)
    elif note.playing == "buzz":
        params.update(buzz=83, flutter=96, hall=18, breath=58, air=37, tongue=61)
    elif note.playing == "vibrato":
        params.update(articulation="lyrical", vibrato=9)
    elif note.playing != "open":
        params["mute"] = note.playing
    return params, length


def play(note, strength, args, work, env):
    params, length = settings(note, args.alternate_trombone)
    request = {"plugin": str(args.plugin.resolve()), "patch": {"params": params},
               "signals": ["notes"], "sample_rate": 48000, "seconds": 2, "save": True,
               "notes": [{"key": note.key, "velocity": strength, "start_s": 0, "length_s": length}]}
    command = json.dumps({"command": "dsp.test", "args": request})
    run = subprocess.run([str(args.sandbox.resolve()), "exec", command, "--workdir", work],
                         check=True, env=env, text=True, encoding="utf-8", stdout=subprocess.PIPE)
    result = json.loads(run.stdout)
    if result.get("problems"):
        raise RuntimeError(f"{note} {result['problems']}")
    return measure(result["signals"][0]["path"], note, args.entrances)


def fit_bounds(playing):
    # Keep the two cavity bands apart on muted horns. A soft and a loud
    # note share the frequency and Q of each band.
    if playing == "straight":
        return (
            [490, 820, 1.37, 5.55, 1220, 1220, 3750, 1.4, 0.86, 1990, 3.85, 2.05,
             2.4, 0.5, 7400, 0, -1.68],
            [90, 300, 0, 0, 450, 450, 2100, 0.5, 0.25, 1400, 2, 0.5, 0, 0, 2000, 0, -2],
            [2400, 5000, 8, 11, 1900, 1900, 5600, 7, 4, 2900, 10, 6, 20, 20, 14000, 3, 5])
    if playing == "wah":
        return (
            [980, 4400, 1.45, 5.5, 155, 155, 259, 14.7, 4.6, 2530, 5.8, 3.4, 0.15, 0.15,
             13200, -1.8, -2.1, 1220, 1.1],
            [300, 300, 0, 0, 5, 5, 220, 3, 0.5, 1590, 3, 0.4, 0, 0, 2000, -3, -3, 940, 0],
            [2900, 7000, 10, 18, 410, 410, 400, 30, 6, 3500, 16, 8, 10, 10, 18000, 8, 5, 1450, 4])
    if playing == "stopped":
        return (
            [545, 235, 0, 3.1, 380, 380, 465, 5.8, 2.35, 1480, 1.68, 2.1, 20.7, 0.7, 5000, 0, 0, 789],
            [100, 150, 0, 0, 175, 175, 300, 0.5, 0.55, 1040, 0.5, 0.5, 0, 0, 1000, 0, 0, 620],
            [1400, 2200, 5, 8, 500, 500, 685, 12, 6, 3000, 6, 5, 24, 8, 8000, 3, 3, 1030])
    return (
        [550, 1300, 0.6, 0.35, 220, 520, 440, 1, 1, 1300, 1.25, 2, 4, 1, 2000],
        [60, 150, 0, 0, 10, 10, 80, 0, 0.25, 150, 0, 0.25, 0, 0, 300],
        [3000, 7000, 4, 5, 1800, 2200, 1550, 10, 6, 5000, 30, 8, 30, 20, 16000])


def fit(rows, instrument, playing):
    # Fit one smooth, phase-free load over the entire compass at once. The
    # time-dependent model also has reflections and a separate strong-blow
    # regime. A radiation zero in one room must not become a note's timbre.
    nominal = np.array([440 * 2 ** ((key - 69) / 12) for key, _, _ in rows])[:, None]
    drive = np.array([(v - 0.25) / 0.65 for _, v, _ in rows])[:, None]
    freq = nominal * MODES
    ref = np.array([values for _, _, values in rows])
    amp = ref[:, 9:9 + len(MODES)]
    weight = (0.08 + np.clip((amp + 48) / 36, 0, 1) ** 1.5) * np.clip((amp + 69) / 15, 0, 1)
    weight /= np.linalg.norm(weight, axis=1)[:, None]

    def residual(params):
        w0, w1, s0, s1, b0, b1, f1, g1, q1, f2, g2, q2, c0, c1, loss = params[:15]
        spread = (w0 + nominal * s0) * (1 - drive) + (w1 + nominal * s1) * drive
        front = np.exp(-(freq - nominal) / spread)
        cut = b0 * (1 - drive) + b1 * drive
        gain = front / np.sqrt(1 + (cut / freq) ** (8 if instrument == "horn" else 4))
        gain *= 1 + (c0 * (1 - drive) + c1 * drive) / MODES ** 2
        if playing != "open":
            g1 = g1 + params[15] * drive
            g2 = g2 + params[16] * drive
        if playing in ("wah", "stopped"):
            hole = (1.5 * (freq / params[17] - params[17] / freq)) ** 2
            gain *= (0.035 + hole) / (1 + hole)
        if playing == "wah":
            t = np.clip((nominal - 290) / 210, 0, 1)
            gain *= 1 + params[18] * drive * t ** 2 * (3 - 2 * t) / (1 + (2.65 * f1 / freq) ** 2)
        for centre, height, focus in ((f1, g1, q1), (f2, g2, q2)):
            gain *= 1 + height / (1 + (focus * (freq / centre - centre / freq)) ** 2)
        gain /= 1 + (freq / loss) ** 2
        gain *= freq < 12000
        mu, bright = centres(freq, gain)
        model = db(gain / np.linalg.norm(gain, axis=1)[:, None])
        distance = weight * (np.maximum(model, -52) - np.maximum(amp, -52))
        # For mutes, what fraction escapes below the cavity dominates the
        # impression of colour. Give the power centre a stronger vote.
        emphasis = 11 if playing == "open" else 18
        return np.r_[distance.ravel(), emphasis * np.log(mu / ref[:, 0]), 14 * np.log(bright / ref[:, 1])]

    initial, low, high = fit_bounds(playing)
    result = least_squares(residual, initial, bounds=(low, high), loss="soft_l1", f_scale=2,
                           x_scale="jac", max_nfev=240)
    labels = ("width_p width_f slope_p slope_f bell_p bell_f f1 height1 Q1 f2 height2 Q2 "
              "lip_p lip_f loss change1 change2 rejection shock")
    print(instrument, playing, " ".join(f"{k}={v:.3g}" for k, v in zip(labels.split(), result.x)))


def columns(rows, count=None):
    median = np.median(rows, axis=0)
    return ["/".join(f"{n:.2f}" for n in values) for values in median.T[:count]]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("vsco", type=Path, help="Folder containing Brass and the CC0 licence")
    source = parser.add_mutually_exclusive_group()
    source.add_argument("--instrument", choices=FOLDERS.values())
    source.add_argument("--alternate-trombone", action="store_true",
                        help="Use the second tenor including its growls and falls")
    parser.add_argument("--fit", action="store_true", help="Estimate starting values for open and muted bells")
    parser.add_argument("--by-key", action="store_true", help="Show each MIDI key and layer separately")
    parser.add_argument("--entrances", action="store_true", help="Track pitch and level as the lip settles")
    parser.add_argument("--sandbox", type=Path)
    parser.add_argument("--plugin", type=Path)
    parser.add_argument("--work", type=Path, help="Parent folder for temporary sandbox renders")
    args = parser.parse_args()
    running = [args.sandbox, args.plugin, args.work]
    if any(running) and not all(running):
        parser.error("Comparisons need --sandbox, --plugin and --work together")
    takes = sources(args.vsco, args.instrument, args.alternate_trombone)
    layers = defaultdict(int)
    for note in takes:
        key = (note.instrument, note.playing, note.key)
        layers[key] = max(layers[key], note.layer)
    curves = defaultdict(list)
    groups = defaultdict(list)
    entrances = defaultdict(list)
    gestures = defaultdict(list)
    if args.work:
        args.work.mkdir(exist_ok=True, parents=True)
    # Reading recordings alone needs no temporary directory.
    scratch = tempfile.TemporaryDirectory(dir=args.work.resolve()) if args.work else nullcontext()
    with scratch as work:
        env = os.environ.copy()
        if work:
            for name in ("HOME", "USERPROFILE", "LOCALAPPDATA", "APPDATA", "XDG_CONFIG_HOME",
                         "XDG_CACHE_HOME", "XDG_DATA_HOME"):
                env[name] = work
            env.pop("CLAP_PATH", None)
            env.pop("VST3_PATH", None)
        for note, files in sorted(takes.items()):
            # Repetitions are players' variants of one dynamic. They have a
            # single vote in the loss, regardless of how many were supplied.
            reference = np.median([measure(path, note, args.entrances) for path in files], axis=0)
            top = layers[note.instrument, note.playing, note.key]
            strength = velocity(note, top)
            if note.playing in ("open", "straight", "wah", "stopped"):
                curves[note.instrument, note.playing].append((note.key, strength, reference))
            pair = [reference]
            if work:
                pair.append(play(note, strength, args, work, env))
            band = "p" if strength < 0.4 else "mf" if strength < 0.8 else "f"
            group = (note.instrument, note.playing, band)
            if args.by_key:
                group += (note.key, note.layer)
            if note.playing in ("buzz", "fall"):
                gestures[group].append(pair)
            else:
                groups[group].append(pair)
            if args.entrances and note.playing == "open":
                region = "low" if note.key < SPLIT[note.instrument] else "high"
                key = (note.instrument, region, *group[2:])
                entrances[key].append([values[9 + len(MODES):] for values in pair])

    print(sum(map(len, takes.values())), "recordings,", len(takes), "key/layer combinations")
    print("Median values. Each pair gives recording / Aurora." if args.plugin else "Median values.")
    detail = "Key Layer " if args.by_key else ""
    print(f"Instrument Playing Dynamic {detail}Count Power-Hz Magnitude-Hz Rise-ms Tuning-ct Drift-ct "
          "Residual-dB Level-dBFS Correlation Short-ms")
    for group, rows in sorted(groups.items()):
        print(*group, len(rows), *columns(rows, 9 if group[1] == "short" else 8))
    if entrances:
        names = " ".join(f"{ms}ms-ct {ms}ms-dB" for ms in ENTRANCE_MS)
        print(f"Instrument Register Dynamic {detail}Count {names}")
        for group, rows in sorted(entrances.items()):
            print(*group, len(rows), *columns(rows))
    for playing, names in (("buzz", "Roll-Hz Roll-rms Periodicity Power-Hz"),
                           ("fall", "Duration-ms Power-Hz Shift-6dB-st Shift-12dB-st Shift-18dB-st")):
        selected = [(k, v) for k, v in sorted(gestures.items()) if k[1] == playing]
        if selected:
            print(f"Instrument Playing Dynamic {detail}Count {names}")
            for group, rows in selected:
                print(*group, len(rows), *columns(rows))
    if args.fit:
        for (instrument, playing), rows in curves.items():
            fit(rows, instrument, playing)


if __name__ == "__main__":
    main()
