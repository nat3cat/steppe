# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Compare Canopy with the same keys and phrases from the local microphone takes."""

import argparse
import json
import os
import subprocess
import tempfile
from collections import defaultdict
from pathlib import Path

import numpy as np
import soundfile as sf
from scipy.signal import resample_poly, welch

from measure import DYNAMIC, SOURCES, STROKES, db, features, library, motion


RATE = 44100


class Render:
    def __init__(self, sandbox, plugin, scratch):
        self.exe = sandbox.resolve()
        self.plugin = str(plugin.resolve())
        self.work = scratch / "work"
        home = str(scratch / "home")
        self.env = dict(os.environ, HOME=home, USERPROFILE=home, APPDATA=home, LOCALAPPDATA=home,
                        XDG_DATA_HOME=home, XDG_CONFIG_HOME=home, XDG_CACHE_HOME=home)
        for variable in ("CLAP_PATH", "VST3_PATH"):
            self.env.pop(variable, None)

    def __call__(self, notes, params, seconds):
        events = [{"key": key, "velocity": velocity, "start_s": start, "length_s": duration}
                  for key, velocity, start, duration in notes]
        args = dict(plugin=self.plugin, patch={"params": params}, notes=events, signals=["notes"],
                    sample_rate=RATE, seconds=seconds, save=True)
        request = json.dumps({"command": "dsp.test", "args": args})
        job = subprocess.run([str(self.exe), "exec", request, "--workdir", str(self.work)],
                             env=self.env, capture_output=True, text=True, encoding="utf-8")
        if job.returncode:
            raise RuntimeError(job.stderr + job.stdout)
        result = json.loads(job.stdout)
        if result.get("problems"):
            raise RuntimeError((params, events, result["problems"]))
        return result["signals"][0]["path"]


def settings(part, style):
    return {"instrument": "violin" if part == "solo" else part,
            "players": "solo" if part in ("solo", "bass") else "section",
            "stroke": style}


def compare(entries, render, parts, styles, held, registers):
    # Give a pitch with two round robins the same weight as a pitch with one.
    data = defaultdict(list)
    for ident, path in entries:
        if ident[0] in parts and ident[1] in styles:
            data[ident].append(path)
    rows = defaultdict(list)
    bottom = {"solo": 55, "violin": 55, "viola": 48, "cello": 36, "bass": 28}
    for (part, style, layer, key), paths in data.items():
        duration = 6 if held else 2
        file = render([(key, DYNAMIC[layer], 0, duration)], settings(part, style), duration + .65)
        if held:
            reference = [motion(p, key) for p in paths]
            model = motion(file, key)
        else:
            reference = [features(p, style, key)[0] for p in paths]
            model = features(file, style, key)[0]
        octave = (key - bottom[part]) // 12 if registers else 0
        rows[style, part, layer, octave].append(
            {k: (np.median([ref[k] for ref in reference]), v) for k, v in model.items()})
    for style in STROKES:
        if style not in styles:
            continue
        columns = ["dB", "t3", "cent", "high", "fund", "resid", "side"]
        if held:
            columns = ["catch", "draw", "swell", "level", "color", "treble", "wand", "vib", "vshare"]
        elif style in ("arco", "tremolo"):
            columns += ["wand", "flutter", "vib" if style == "arco" else "bow"]
        else:
            columns += ["t20", "tail"]
        print(f"{style:9} {'n':>6}", "".join(f"{c:>14}" for c in columns))
        for part in parts:
            for layer in range(2):
                for octave in range(4 if registers else 1):
                    takes = rows.get((style, part, layer, octave))
                    if not takes:
                        continue
                    zone = f"+{12 * octave:02}" if registers else "   "
                    print(f"{part:6} {'pf'[layer]} {zone} {len(takes):3}", end="")
                    for column in columns:
                        mic, model = np.median([t[column] for t in takes], axis=0)
                        print(f"{mic:7.1f}/{model:6.1f}", end="")
                    print()


def phrases():
    """Name, articulation, settings and (part, key, velocity, start, duration)."""
    solo = [(60, .37, 0, 1.14), (64, .76, 1.04, .64), (67, .79, 1.59, .55), (69, .88, 2.07, 1.27),
            (72, .9, 3.25, .67), (76, .8, 3.84, 1.23), (72, .68, 5.17, .53), (69, .74, 5.62, .81),
            (67, .41, 6.36, 1.74)]
    yield "cantabile", "arco", {**settings("solo", "arco"), "legato": True}, [
        ("solo", *note) for note in solo]
    alto = [(55, .4, 0, 1.13), (59, .68, 1.05, .49), (62, .77, 1.49, .54), (65, .86, 1.96, 1.28),
            (62, .8, 3.15, .51), (59, .73, 3.61, .54), (55, .5, 4.11, 1.04), (52, .72, 5.05, .76),
            (50, .65, 5.73, .36), (48, .4, 6.03, 1.91)]
    yield "alto", "arco", {**settings("viola", "arco"), "legato": True}, [
        ("viola", *note) for note in alto]
    bass = [(31, .88, 0, 1.16), (34, .74, 1.31, .46), (36, .66, 1.96, .51), (38, .8, 2.62, 1.81),
            (40, .42, 4.58, .47), (38, .77, 5.24, .56), (36, .71, 5.89, .49), (31, .85, 6.54, 1.62)]
    yield "ground", "arco", settings("bass", "arco"), [("bass", *note) for note in bass]
    harmony = [(36, 43, 59, 76), (31, 47, 62, 79), (38, 50, 62, 66), (40, 47, 55, 76)]
    ensemble = []
    for beat, chord in enumerate(harmony):
        for part, key in zip(("bass", "cello", "viola", "violin"), chord):
            velocity = (.4, .75, .87, .4)[beat]
            ensemble.append((part, key, velocity, 1.87 * beat, 1.78))
    yield "quartet", "arco", {}, ensemble
    yield "longbow", "arco", settings("solo", "arco"), [("solo", 67, .87, 0, 8.25)]
    for style in ("pizzicato", "spiccato", "tremolo"):
        notes = []
        if style == "tremolo":
            notes = [("violin", key, .82, 1.56 * i, 1.45) for i, key in enumerate((69, 72, 76, 69))]
        else:
            for i, k in enumerate((43, 50, 53, 50, 47, 50, 47, 43, 43, 50, 53, 57, 60, 57, 53, 50)):
                notes.append(("cello", k, (.84, .4, .7, .4)[i % 4], .31 * i, .25))
        yield style, style, settings(notes[0][0], style), notes


def phrase_stats(x):
    # Equal time for the first and last beats as well as the middle.
    f, power = welch(x, RATE, nperseg=4096, detrend=False, axis=0)
    p = power.mean(axis=1)
    peak = db(np.max(x ** 2))
    rms = db(np.mean(x ** 2))
    mid, side = x.mean(axis=1), (x[:, 0] - x[:, 1]) * .5
    width = db(np.mean(side ** 2) / np.mean(mid ** 2))
    return (f"crest {peak-rms:4.1f} dB   centre {np.dot(f, p)/p.sum():5.0f} Hz   "
            f"over 3 kHz {db(p[f > 3000].sum()/p.sum()):5.1f} dB   side {width:5.1f} dB")


def listen(entries, render, directory):
    regions = defaultdict(list)
    for ident, path in entries:
        regions[ident].append(path)
    for name, style, patch, score in phrases():
        seconds = max(start + length for _, _, _, start, length in score) + 1.56
        plugin = render([(k, v, t, d) for _, k, v, t, d in score], patch, seconds)
        live, rate = sf.read(plugin, always_2d=True)
        live = live[:round(seconds * rate)]
        mic = np.zeros_like(live)
        # Match the recordings' different microphone levels once per part.
        # Keep the recorded attacks, dynamics and pitch of individual takes.
        lines = defaultdict(lambda: np.zeros_like(live))
        alternate = defaultdict(int)
        for part, key, velocity, start, length in score:
            ident = part, style, int(velocity >= 0.5), key
            pool = regions[ident]
            if not pool:
                raise ValueError((part, style, velocity, key))
            x, sr = sf.read(pool[alternate[ident] % len(pool)], always_2d=True)
            alternate[ident] += 1
            if sr != rate:
                x = resample_poly(x, rate, sr, axis=0)
            j = round(start * rate)
            x = x[:len(mic) - j]
            if style != "spiccato":
                times = np.maximum(np.arange(len(x)) / rate - length, 0)
                x *= np.exp(-times[:, None] * 12.0)
            lines[part][j:j + len(x)] += x
        for line in lines.values():
            mic += line / np.std(line)
        for title, sound in (("reference", mic), ("canopy", live)):
            print(f"{name:12} {title:9}  {phrase_stats(sound)}")
            sound *= min(0.13 / np.std(sound), 0.96 / np.max(abs(sound)))
            sf.write(directory / f"{name}-{title}.wav", sound, rate, subtype="PCM_24")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("library", type=Path)
    parser.add_argument("--sandbox", required=True, type=Path)
    parser.add_argument("--plugin", required=True, type=Path)
    parser.add_argument("--parts", nargs="+", choices=SOURCES, default=list(SOURCES))
    parser.add_argument("--styles", nargs="+", choices=STROKES, default=STROKES)
    parser.add_argument("--registers", action="store_true", help="split each layer by octave")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--held", action="store_true", help="measure motion through long arco notes")
    mode.add_argument("--listen", type=Path, help="write the matched phrases to this directory instead")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as scratch:
        play = Render(args.sandbox, args.plugin, Path(scratch))
        takes = list(library(args.library))
        if args.listen:
            args.listen.mkdir(exist_ok=True, parents=True)
            listen(takes, play, args.listen)
        else:
            compare(takes, play, args.parts, ["arco"] if args.held else args.styles,
                    args.held, args.registers)
