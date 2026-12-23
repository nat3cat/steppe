# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Measure the VSCO 2 CE woodwinds and, optionally, a built Zephyr in the same way."""

import argparse
import json
import math
import os
import re
import subprocess
import tempfile
from dataclasses import dataclass
from pathlib import Path

import numpy as np
import soundfile as sf
from scipy.ndimage import uniform_filter1d
from scipy.signal import windows

PROGRAMS = {
    "flute": ("FluteSusNV", "FluteStac", "FluteSusVib", "FluteExpVib"),
    "piccolo": ("PiccoloSus", "PiccoloStac"),
    "clarinet": ("ClarinetSus", "ClarinetStac"),
    "oboe": ("OboeSusNV", "OboeStac", "OboeSusVib"),
    "bassoon": ("BassoonSus", "BassoonStac", "BassoonVib"),
}
STROKES = ("long", "short", "vibrato", "expressive")


@dataclass(frozen=True)
class Take:
    wind: str
    stroke: str
    key: int
    velocity: float
    path: Path

    @property
    def hz(self):
        return 440 * 2 ** ((self.key - 69) / 12)


def takes(library, wind, stroke):
    """Read the sounding key and layer from each of these particular SFZ maps."""
    programs = PROGRAMS[wind]
    i = STROKES.index(stroke)
    if i >= len(programs):
        return []
    text = (library / (programs[i] + ".sfz")).read_text(encoding="utf-8-sig")
    folder = re.search(r"default_path=(.*)", text)[1].strip().replace("\\", "/")
    found = []
    for region in text.split("<region>")[1:]:
        fields = dict(re.findall(r"(\w+)=(\S+)", region.split("<")[0]))
        path = library / folder / fields["sample"]
        # The piccolo map is written an octave below the recording.
        key = int(fields["pitch_keycenter"]) + (12 if wind == "piccolo" else 0)
        lo, hi = int(fields["lovel"]), int(fields["hivel"])
        # The maps span the entire MIDI velocity range even for a single
        # mezzo forte take. Compare the soft and loud layers inside the ends.
        velocity = 0.35 if lo == 0 and hi < 127 else 0.90 if lo > 0 and hi == 127 else 0.65
        found.append(Take(wind, stroke, key, velocity, path))
    # The D5 oboe staccato map assigns one take twice.
    return sorted(set(found), key=lambda t: (t.key, t.velocity, t.path))


def db(x):
    return 20 * np.log10(np.maximum(1e-10, x))


def rms(x):
    return np.sqrt(np.mean(x * x, axis=0))


def envelope(x, rate, short):
    """Time from -20 to -1 dB and back around a robust playing level."""
    width = round(0.010 * rate)
    e = np.sqrt(np.maximum(0, uniform_filter1d(x * x, width, mode="constant")))
    peak = e.max() if short else np.median(e[round(rate * .32):round(rate * .88)])
    onset, end = np.flatnonzero(e >= 0.1 * peak)[[0, -1]]
    up, down = np.flatnonzero(e >= 0.89 * peak)[[0, -1]]
    return onset / rate, (up - onset) / rate, (end - down) / rate, (end - onset) / rate


def frame(x, rate, hz):
    """Resolved harmonics and power away from the harmonic series.

    Fit the pitch to the local maximum near the loudest harmonic. The
    fundamental can be 40 dB down on a low bassoon. Re-estimate each frame
    so a wandering pitch doesn't register as turbulent air.
    """
    n = len(x)
    w = windows.blackmanharris(n)
    bins = 2 ** math.ceil(math.log2(n * 4))
    spectra = np.abs(np.fft.rfft(x.T * w, bins)) * 2 / w.sum()
    spec = rms(spectra)
    step = rate / bins
    f = np.arange(len(spec)) * step
    mask = (f > 0.8 * hz) & (f < 11000)
    strongest = np.argmax(spec * mask)
    order = max(1, round(f[strongest] / hz))
    a, b, c = db(spec[strongest - 1:strongest + 2])
    pitch = step * (strongest + 0.5 * (a - c) / min(-1e-10, a - 2 * b + c)) / order
    harmonics = np.arange(1, 97)
    centers = np.round(harmonics * pitch / step).astype(int)
    off = min(0.28 * pitch, 2 * rate / n)
    neighborhood = np.arange(-round(off / step), round(off / step) + 1)
    tones = spec[np.clip(centers[:, None] + neighborhood, 0, len(spec) - 1)].max(axis=1)
    tones[harmonics * pitch > 11000] = 0
    residual = mask & (np.abs(f / pitch - np.round(f / pitch)) > .27)
    energy = spec ** 2 * (w.sum() ** 2 / (2 * bins * np.sum(w * w)))
    # Below ten periods the window itself spreads appreciable energy
    # into the gaps. A short low note has no reliable air estimate.
    air = math.nan
    if pitch * n / rate >= 10:
        air = math.sqrt(energy[residual].sum() / 0.46) / max(1e-12, rms(x.ravel()))
    return pitch, tones, air


def read(take, path):
    with sf.SoundFile(path) as wav:
        rate = wav.samplerate
        audio = wav.read(always_2d=True)
    x = np.sqrt(np.mean(audio ** 2, axis=1))
    short = take.stroke == "short"
    onset, attack, fall, length = envelope(x, rate, short)
    if short:
        center = np.argmax(uniform_filter1d(x * x, round(rate * .040)))
        size = min(round(.08 * rate), 2 * center, 2 * (len(x) - center))
        starts = [center - size // 2]
    else:
        size = round(rate * max(.096, 12 / take.hz))
        starts = np.linspace(.28 * rate, 1.14 * rate - size, 9).astype(int)
    pitches, harmonic, noises = zip(*(frame(audio[a:a + size], rate, take.hz) for a in starts))
    part = np.median(harmonic, axis=0)
    power = part ** 2 / max(1e-20, np.sum(part ** 2))
    pitch = np.median(pitches)
    extract = audio[starts[0]:starts[-1] + size]
    mid = extract.mean(axis=1)
    side = extract[:, 0] - mid
    return dict(rms=db(rms(extract.ravel())), cents=1200 * np.log2(pitch / take.hz),
                wander=np.std(1200 * np.log2(np.array(pitches) / pitch)),
                delay=onset * 1000, rise=attack * 1000, fall=fall * 1000,
                length=length * 1000, side=db(rms(side) / rms(mid)),
                centroid=pitch * np.dot(np.arange(1, len(power) + 1), power),
                high=db(np.sqrt(power[np.arange(1, len(power) + 1) * pitch > 3000].sum())),
                air=db(np.median(noises)), partials=db(np.sqrt(power)))


def invoke(sandbox, work, invocation):
    env = dict(os.environ, HOME=str(work), USERPROFILE=str(work), APPDATA=str(work),
               LOCALAPPDATA=str(work), XDG_CONFIG_HOME=str(work), XDG_DATA_HOME=str(work),
               XDG_CACHE_HOME=str(work), CLAP_PATH="", VST3_PATH="")
    done = subprocess.run([str(sandbox), "exec", json.dumps(invocation), "--workdir", str(work)],
                          text=True, encoding="utf-8", env=env, capture_output=True)
    if done.returncode:
        raise RuntimeError(done.stdout + done.stderr)
    return json.loads(done.stdout)


def factory(args, work):
    steps = [{"command": "plugin.load", "args": {"plugin": str(args.plugin.resolve())}, "as": "p"},
             {"command": "preset.load", "args": {"instance": "${p.instance}",
                                                 "source": "factory", "name": args.preset}},
             {"command": "patch.get", "args": {"instance": "${p.instance}"}}]
    result = invoke(args.sandbox, work, {"batch": {"steps": steps}})
    patch = result["results"][-1]["patch"]
    params = patch.get("params", {})
    if params.get("instrument", "flute") != args.wind:
        raise ValueError("the selected wind and factory preset must agree")
    if (params.get("playing") == "short") != (args.stroke == "short"):
        raise ValueError("use Short presets with --stroke short and sustained presets for holds")
    return patch


def settings(take):
    params = {"instrument": take.wind, "vibrato": 0}
    if take.stroke == "short":
        params["playing"] = "short"
    if take.stroke == "vibrato":
        params["vibrato"] = 58
    elif take.stroke == "expressive":
        params.update(vibrato=35, rate=4.8, delay=340, pressure=46)
    elif take.wind == "piccolo" and take.stroke == "long":
        # There is no non-vibrato piccolo program.
        params.update(vibrato=46, rate=5.5)
    return params


def swell(held):
    # One crescendo for the entire program. A 46 to 81 percent rise
    # gives about four dB between the two measured windows.
    return [dict(param="pressure", at_s=i / 25, value=46 + 35 * i / 100)
            for i in range(1, min(100, round(25 * held)))]


def render(take, sandbox, plugin, work, held=1.4, patch=None):
    """Use the native build. Reuse a private work folder and read each result immediately."""
    params = settings(take)
    args = dict(plugin=str(plugin.resolve()), seconds=held + .6, sample_rate=44100, signals=["notes"],
                notes=[dict(key=take.key, velocity=take.velocity, start_s=0, length_s=held)],
                save=True, patch=patch if patch is not None else dict(params=params))
    if patch is None and take.stroke == "expressive":
        args["automation"] = swell(held)
    result = invoke(sandbox, work, dict(command="dsp.test", args=args))
    if result["signals"][0]["peak_dbfs"] < -120:
        raise ValueError("the patch is silent at this key and strength")
    return Path(result["signals"][0]["path"])


def row(take, label, stats):
    fields = ("cents", "wander", "rms", "delay", "rise", "fall", "length",
              "side", "centroid", "high", "air")
    return (f"{take.key:3d} {take.velocity:.2f} {label:5} " +
            " ".join(f"{stats[k]:5.0f}" for k in fields) + "   " +
            " ".join(f"{x:3.0f}" for x in stats["partials"][:12]))


def arguments(description, strokes=STROKES):
    parser = argparse.ArgumentParser(description=description)
    parser.add_argument("library", type=Path, help="unpacked VSCO 2 CE 1.1.0 directory")
    parser.add_argument("--wind", choices=PROGRAMS)
    parser.add_argument("--stroke", choices=strokes, default="long")
    parser.add_argument("--sandbox", type=Path, help="sandbox executable for comparison")
    parser.add_argument("--plugin", type=Path, help="native Zephyr.clap for comparison")
    parser.add_argument("--preset", help="compare a named factory preset instead of the reference settings")
    parser.add_argument("--work", type=Path, help="parent folder for private temporary renders")
    parser.add_argument("--summary", action="store_true", help="omit the per-take readings")
    args = parser.parse_args()
    if bool(args.sandbox) != bool(args.plugin):
        parser.error("comparison needs both --plugin and --sandbox")
    if args.preset and not (args.wind and args.plugin):
        parser.error("--preset needs --wind, --plugin and --sandbox")
    if args.wind and STROKES.index(args.stroke) >= len(PROGRAMS[args.wind]):
        parser.error(f"no {args.stroke} program for {args.wind} in this library")
    return args


def comparisons(args, analyze, held):
    """Measure the same key and strength before overwriting the render."""
    for wind in [args.wind] if args.wind else PROGRAMS:
        sounds = takes(args.library, wind, args.stroke)
        if not sounds:
            continue
        print(wind, args.stroke, len(sounds))
        rows = []
        with tempfile.TemporaryDirectory(dir=args.work) as work:
            patch = factory(args, work) if args.preset else None
            for take in sounds:
                reference = analyze(take, take.path)
                model = None
                if args.plugin:
                    path = render(take, args.sandbox, args.plugin, Path(work), held, patch)
                    model = analyze(take, path)
                rows.append((take, reference, model))
        yield rows


def cli(command):
    """Keep missing paths and sandbox errors readable in a terminal."""
    try:
        command()
    except (OSError, RuntimeError, ValueError) as error:
        raise SystemExit(str(error)) from None


def median(values):
    good = [v for v in values if np.isfinite(v)]
    return np.median(good) if good else math.nan


def main():
    args = arguments(__doc__)
    for rows in comparisons(args, read, 1.4):
        if not args.summary:
            print("key vel  from     ct  sdCT   rms start  rise  fall   dur  side    Hz   >3k   air   partial dB")
            for take, original, model in rows:
                print(row(take, "VSCO", original))
                if model is not None:
                    print(row(take, "model", model))
        fields = ["rise", "length" if args.stroke == "short" else "wander",
                  "centroid", "air", "side"]
        for i, label in enumerate(("VSCO", "model"), 1):
            if rows[0][i] is None:
                continue
            stats = [f"{k} {median([item[i][k] for item in rows]):.2f}" for k in fields]
            print("Medians", label, " ".join(stats))
        if args.plugin:
            pct = median([100 * abs(b["centroid"] / a["centroid"] - 1) for _, a, b in rows])
            print(f"Median absolute centroid error {pct:.2f}%")


if __name__ == "__main__":
    cli(main)
