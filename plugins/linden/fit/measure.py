# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Measure a local set of piano recordings or repeat exactly the same probes on Linden.

The files on disk are the inputs. Only aggregate statistics go to standard output.
Pass a path to --cache to keep private intermediate measurements for repeated runs.
"""

import argparse
from contextlib import nullcontext
from dataclasses import dataclass
import json
import os
from pathlib import Path
import re
import subprocess
import tempfile

import numpy as np
from scipy import signal
import soundfile as sf


WINDOWS = ((0, .027), (.024, .17), (.22, .46), (.66, 1.02),
           (1.5, 2.1), (3., 4.2), (5., 7.))


@dataclass(frozen=True)
class Take:
    piano: str
    key: int
    velocity: float
    file: Path


def takes(root):
    """Physical keys only. Neither retuning nor the sampler's gain law applies."""
    notes = "C C# D D# E F F# G G# A A# B".split()

    def midi(name):
        return 12 * (1 + int(name[-1])) + notes.index(name[:-1])

    levels = (16, 30, 35, 40, 45, 49, 54, 60, 68, 76, 84, 92, 100, 108, 116, 124)
    for path in sorted(root.glob("Salamander*/Samples/*.flac")):
        m = re.fullmatch(r"([ACDF]#?\d)v(\d+)", path.stem)
        if m:
            yield Take("grand", midi(m[1]), levels[int(m[2]) - 1] / 127, path)
    for path in sorted(root.glob("old-piano*/samples/*.flac")):
        if re.fullmatch(r"[A-G]#?\d", path.stem) and 21 <= midi(path.stem) <= 108:
            yield Take("old", midi(path.stem), .83, path)
    for path in sorted(root.glob("VSCO*/Keys/Upright Piano/Player_dyn*_rr1_*.wav")):
        _, layer, _, number = path.stem.split("_")
        key = min(108, 21 + 2 * int(number))
        yield Take("studio", key, (.23, .58, .94)[int(layer[-1]) - 1], path)


def read(path):
    with sf.SoundFile(path) as f:
        sr = f.samplerate
        x = f.read(8 * sr, always_2d=True)
    if x.shape[1] != 2 or len(x) < sr // 2:
        raise ValueError(f"{path} must contain at least half a second of stereo audio")
    peak = np.max(abs(x[:sr]))
    if not np.isfinite(peak) or peak <= 0:
        raise ValueError(f"No measurable attack in {path}")
    # Find the strike itself rather than the start of the file or the largest beat.
    block = sr // 1000
    rms = np.sqrt(np.mean(x[:block * 500].reshape(500, -1) ** 2, axis=1))
    onset = int(np.argmax(rms > peak * .02))
    return x[max(0, onset - 1) * block:], sr


def db(x):
    return 10 * np.log10(np.maximum(1e-20, x))


def spectrum(x, rate, size):
    """Stereo *power*. Summing the mics first can lose the fundamental."""
    window = np.hanning(len(x))
    power = np.sum(abs(np.fft.rfft(x * window[:, None], n=size, axis=0)) ** 2, axis=1)
    power *= 2 / (size * x.shape[1] * np.sum(window ** 2))
    return np.arange(len(power)) * (rate / size), power


def frequencies(root, stiffness, n):
    return root * n * np.sqrt((1 + stiffness * n ** 2) / (1 + stiffness))


def comb(x, rate, key):
    """Find pitch and stiffness jointly, including the bass with an inaudible root."""
    freq = 440 * 2 ** ((key - 69) / 12)
    window = min(1.24, .12 + 300 / freq)
    hz, power = spectrum(x[:round(rate * window)], rate, 131072)
    b0 = np.interp(key, [21, 45, 57, 69, 81, 93, 108], [380, 148, 215, 540, 1800, 5600, 33000])
    n = np.arange(1, min(26, int(10500 / freq)) + 1)
    c = 0.
    log_b = np.log2(b0 * 1e-6)
    # Compress peak height so that several weak modes can beat one strong one.
    # Widen the comb on the first pass to catch very stiff wound strings.
    score = (power / power.max()) ** .165
    for radius, octaves, blur in ((108, 3.5, 2.5), (11, .36, .7), (2, .07, .1)):
        cents = c + np.linspace(-radius, radius, 41)
        b = log_b + np.linspace(-octaves, octaves, 55)
        expected = frequencies(freq * 2 ** (cents[:, None, None] / 1200), 2 ** b[:, None], n)
        spread = np.maximum.reduce([np.interp(expected * ratio, hz, score) for ratio in
                                    (1 - blur / 1500, 1., 1 + blur / 1500)])
        # A prior matters at the top, where only one or two partials sound.
        weight = .015 + .05 * (key > 84) + .16 * (key > 96)
        fit = spread.sum(axis=-1) - weight * (b - np.log2(b0 * 1e-6)) ** 2
        i, j = np.unravel_index(fit.argmax(), fit.shape)
        c, log_b = cents[i], b[j]
    return c, 2 ** log_b


def measure(x, rate, key):
    cents, b = comb(x, rate, key)
    root = 440 * 2 ** ((key - 69 + cents / 100) / 12)
    n = np.arange(1, 57)
    predicted = frequencies(root, b, n)
    half = .4 * np.diff(frequencies(root, b, np.arange(1, len(n) + 2)))
    # At high pitch keep a tight band around each partial. Do not count the
    # hammer and mechanical sounds as the energy of the only harmonic nearby.
    half = np.minimum(half, 18 + .017 * predicted)
    result = dict(cents=cents, b=b)
    span = x[:round(.32 * rate)]
    result["correlation"] = np.corrcoef(span.T)[0, 1]
    result["pan"] = np.diff(db(np.mean(span ** 2, axis=0)))[0]
    result["crest"] = db(np.max(span ** 2) / np.mean(span ** 2))
    peak_ms = 1000 * np.argmax(np.max(abs(span), axis=1)) / rate
    result["peak_ms"] = peak_ms
    env, harmonics = [], []
    for start, end in WINDOWS:
        a = x[round(start * rate):round(end * rate)]
        if len(a) < .86 * rate * (end - start):
            env.append(np.nan)
            harmonics.append(np.full(len(n), np.nan))
            continue
        env.append(db(np.mean(a ** 2)))
        hz, power = spectrum(a, rate, max(16384, 1 << (len(a) - 1).bit_length()))
        cumulative = np.cumsum(power)
        amp = np.diff(np.interp([predicted - half, predicted + half], hz, cumulative), axis=0)[0]
        harmonics.append(db(amp))
        if start in (0, .024, .22):
            suffix = "hit" if not start else "tone" if start == .024 else "ring"
            result["centroid_" + suffix] = np.average(hz, weights=power)
            result["treble_" + suffix] = db(power[hz > max(3000, 1.45 * root)].sum() / power.sum())
            result["air_" + suffix] = db(power[hz > 6000].sum() / power.sum())
    result["env"] = np.array(env)
    result["modes"] = np.array(harmonics)
    # Average audible splitting of the principal resonances, in cents.
    hz, power = spectrum(x[:min(len(x), round(rate * 5.5))], rate, 524288)
    peaks = signal.find_peaks(power, height=power.max() * .001, distance=4)[0]
    gaps = []
    for f in predicted[:8]:
        band = peaks[abs(hz[peaks] - f) < min(.13 * root, .014 * f)]
        if len(band) < 2:
            continue
        a, b = band[np.argsort(-power[band])[:2]]
        if power[b] > .07 * power[a] and abs(hz[a] - hz[b]) > .48:
            gaps.append(1200 * abs(np.log2(hz[a] / hz[b])))
    result["split"] = np.median(gaps) if gaps else np.nan
    return result


def render(take, args, work):
    """One fresh instance per probe, so the undamped treble cannot spill over."""
    note = {"key": take.key, "velocity": take.velocity, "start_s": 0., "length_s": 7.3}
    command = {"command": "dsp.test", "args": {
        "plugin": str(args.plugin.resolve()), "save": True,
        "patch": {"params": {"piano": take.piano}},
        "sample_rate": 48000, "seconds": 7.3, "signals": ["notes"], "notes": [note]}}
    env = os.environ.copy()
    for key in ("HOME", "USERPROFILE", "APPDATA", "LOCALAPPDATA", "XDG_CONFIG_HOME",
                "XDG_DATA_HOME", "XDG_CACHE_HOME"):
        env[key] = str(Path(work).resolve() / "home")
    env.pop("CLAP_PATH", None)
    env.pop("VST3_PATH", None)
    answer = subprocess.run([str(args.sandbox.resolve()), "exec", json.dumps(command), "--workdir", work],
                            env=env, capture_output=True, text=True, encoding="utf-8")
    if answer.returncode:
        raise SystemExit(f"Cannot render {take.file.name}. {answer.stderr or answer.stdout}")
    return Path(json.loads(answer.stdout)["signals"][0]["path"])


def quick(take):
    if take.piano == "old":
        return take.key % 3 == 0
    if take.piano == "grand":
        return take.velocity in (30 / 127, 68 / 127, 124 / 127)
    return True


def collect(args):
    chosen = [t for t in takes(args.root)
              if (not args.piano or args.piano == t.piano)
              and (not args.quick or quick(t))]
    if not chosen:
        raise SystemExit("No recordings found. Check the path and folder names.")
    rows = []
    scratch = args.cache.parent if args.cache else Path.cwd()
    with (tempfile.TemporaryDirectory(dir=scratch) if args.plugin else nullcontext()) as work:
        for t in chosen:
            probe = render(t, args, work) if args.plugin else t.file
            m = measure(*read(probe), t.key)
            rows.append(dict(piano=t.piano, key=t.key, velocity=t.velocity, **m))
    return {k: np.stack([row[k] for row in rows]) for k in rows[0]}


def summary(data):
    for piano in ("grand", "old", "studio"):
        keys = data["key"]
        select = data["piano"] == piano
        if not select.any():
            continue
        print(piano)
        print("low  hand    n  cents  B ppm  crest   pan  corr   hit   tone   air  drop .34s   .84s   1.8s")
        for low in range(21, 106, 12):
            for v0, v1, hand in ((0, .35, "pp"), (.35, .74, "mf"), (.74, 1, "ff")):
                chosen = (select & (keys >= low) & (keys < low + 12) &
                          (data["velocity"] >= v0) & (data["velocity"] < v1))
                if not chosen.any():
                    continue
                def med(x):
                    a = np.asarray(x)[chosen]
                    return np.nanmedian(a) if np.any(np.isfinite(a)) else float("nan")

                cents, b, crest, pan, corr, hit, tone, air = [med(data[q]) for q in
                    ("cents", "b", "crest", "pan", "correlation", "centroid_hit",
                     "centroid_tone", "air_hit")]
                drop = [med(data["env"][:, i] - data["env"][:, 1]) for i in (2, 3, 4)]
                print(f"{low:3}  {hand:>4} {chosen.sum():4} {cents:6.1f} {b*1e6:6.0f} "
                      f"{crest:6.1f} {pan:5.1f} {corr:5.2f} {hit:5.0f} {tone:6.0f} {air:5.1f}    "
                      + " ".join(f"{d:6.1f}" for d in drop))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path, help="parent of the three extracted libraries")
    parser.add_argument("--cache", type=Path, help="private .npz file to write")
    parser.add_argument("--quick", action="store_true", help="three layers per piano at most")
    parser.add_argument("--piano", choices=("grand", "old", "studio"))
    parser.add_argument("--plugin", type=Path, help="measure the CLAP instead of the recordings")
    parser.add_argument("--sandbox", type=Path, help="sandbox executable, required with --plugin")
    options = parser.parse_args()
    if options.plugin and not options.sandbox:
        parser.error("supply --sandbox with --plugin")
    readings = collect(options)
    if options.cache:
        np.savez(options.cache, **readings)
    summary(readings)
