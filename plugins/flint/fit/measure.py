# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Measure VS Chamber Orchestra: Community Edition 1.1.0 and optionally Flint.

The supplied recordings by Sam Gossner and Simon Dalzell are CC0 1.0.
This offline tool prints fit measurements. Nothing it emits is a plug-in asset.
"""

import argparse
import io
import math
import os
import re
import sys
import tempfile
from dataclasses import dataclass
from pathlib import Path

import numpy as np
import soundfile as sf
from scipy import optimize, signal

if __name__ == "__main__":
    sys.dont_write_bytecode = True

from phrases import PARTS, SECONDS, SIXTEENTH


@dataclass(frozen=True)
class Stroke:
    family: str
    key: int
    velocity: float
    files: tuple
    roll: bool = False

    @property
    def label(self):
        return f"{self.group} {self.key:2} {self.velocity:.2f}"

    @property
    def swell(self):
        return self.family == "section" and self.key == 48

    @property
    def group(self):
        if self.swell:
            return self.family + "-swell"
        return self.family + ("-roll" if self.roll else "")

    @property
    def pitch(self):
        shift = {"xylophone": 12, "glockenspiel": 24}.get(self.family, 0)
        return 440 * 2 ** ((self.key + shift - 69) / 12)


def takes(root):
    """Each item is a playing condition. Repeated takes share a condition."""
    perc = root / "Percussion"

    def files(glob):
        matches = tuple(sorted(perc.glob(glob + ".wav")))
        if not matches:
            raise FileNotFoundError(perc / glob)
        return matches

    # Filenames do not share an octave numbering convention. Match the
    # recorded pitch to the keyboard with the normal orchestral transpositions.
    for family, glob, offset, velocity in [
        ("marimba", "Marimba/*", 12, 0.90),
        ("xylophone", "Xylo/*", 0, 0.96),
        ("glockenspiel", "Glock/*", -12, 0.78),
        ("tubular_bells", "TB_*", 0, 0.87),
    ]:
        def key(path):
            pitch, octave = re.search(r"_([A-G])(\d)", path.name).groups()
            return 12 * (int(octave) + 1) + {"C": 0, "F": 5, "G": 7, "B": 11}[pitch] + offset

        for path in sorted(files(glob), key=key):
            yield Stroke(family, key(path), velocity, (path,))

    for drum, key in enumerate([42, 46, 49, 52, 54], 1):
        for layer, velocity in [(1, 0.29), (3, 0.71), (4, 0.98)]:
            if layer == 4 and drum == 1:
                continue
            yield Stroke("timpani", key, velocity, files(f"Timpani/Timpani{drum}_Hit_v{layer}_*"))
        for layer, velocity in [(3, 0.54), (4 if drum == 5 else 5, 0.92)]:
            recordings = files(f"Timpani/Rolls/Timpani{drum}_Roll_v{layer}_*")
            yield Stroke("timpani", key, velocity, recordings, True)

    for key, stem, layers, velocities in [
        (35, "BDrumNewhit_v", "137", (0.21, 0.52, 0.96)),
        (36, "../VSCO 1 Percussion/drums/bass/bdrum_", ["p", "ff"], (0.29, 0.93)),
        (37, "Snare2-taps_v", "34", (0.67, 0.96)),
        (38, "Snare2-HitSN_v", "359", (0.34, 0.60, 0.97)),
        (39, "Snare2-rollSN_v", "35", (0.55, 0.92)),
        (40, "Snare2-HitNS_v", "36", (0.49, 0.96)),
        (41, "Snare2-rollNS_v", "135", (0.25, 0.55, 0.92)),
        (46, "gongHit_", ["p", "f", "fff"], (0.31, 0.76, 1.0)),
        (48, "susCymb1-cresc-Short_v", "1", (0.99,)),
        (49, "cymbal-crash1_", ["mp", "ff"], (0.44, 0.94)),
        (50, "cymbal-crashshort_v", "1", (0.87,)),
        (51, "susCymb1-hit_", ["mp", "f", "fff"], (0.44, 0.78, 1.0)),
        (53, "Tamb1-Shake_v", "1", (0.77,)),
        (54, "Tamb1-Hit_v", "12", (0.44, 0.90)),
        (55, "Tamb1-Roll_v", "123", (0.35, 0.71, 0.93)),
        (56, "Cowbell1_Hit_v", "24", (0.48, 0.98)),
        (59, "susCymb1-hitstick_", ["mp", "f"], (0.45, 0.83)),
        (60, "Quinto-Tap1_v", "1", (0.63,)),
        (61, "Quinto-HitN_v", "13", (0.32, 0.91)),
        (62, "Conga-Tap1_v", "1", (0.63,)),
        (63, "Conga-HitN_v", "13", (0.32, 0.91)),
        (64, "Tumba-Tap1_v", "1", (0.63,)),
        (65, "Tumba-HitN_v", "13", (0.32, 0.91)),
        (67, "Anvil_Hit1_v", "23", (0.65, 0.92)),
        (68, "BrakeDrum1_Hammer_v", "13", (0.33, 0.90)),
        (69, "Ratchet1-Crank_v", "1", (0.74,)),
        (72, "Guiro-Hit_v", "1", (0.74,)),
        (75, "Claves1_Hit_v", "13", (0.33, 0.88)),
        (76, "LogDrumHi_MedM_v", "13", (0.33, 0.88)),
        (77, "LogDrumLo_MedM_v", "13", (0.33, 0.88)),
        (78, "Triangle3-HitFM_v", "2", (0.84,)),
        (79, "Triangle3-Hit_v", "2", (0.84,)),
        (80, "Triangle6-HitFM_v", "2", (0.84,)),
        (81, "Triangle6-Hit_v", "2", (0.84,)),
        (82, "Sleighbells_Hit_v", "1", (0.76,)),
        (83, "BellTree_Stroke1_v", "1", (0.78,)),
    ]:
        for layer, velocity in zip(layers, velocities):
            suffix = "" if key in (46, 48, 50) else "_*"
            roll = key in (39, 41, 48, 55)
            yield Stroke("section", key, velocity, files(f"{stem}{layer}{suffix}"), roll)
    for key, size in [(79, 3), (81, 6)]:
        yield Stroke("section", key, 0.81, files(f"Triangle{size}-Roll_v2_*"), True)


def db(x):
    return 20 * np.log10(np.maximum(np.abs(x), 1e-9))


def read(path, seconds):
    with sf.SoundFile(path) as f:
        sr = f.samplerate
        x = f.read(int((seconds + 0.5) * sr), always_2d=True)
    # Suppress the low rumble in the quiet takes. Measure both microphones
    # separately in power, since widely spaced microphones can cancel a bar.
    x = signal.sosfilt(signal.butter(2, 24, fs=sr, btype="highpass", output="sos"), x, axis=0)
    envelope = np.max(np.abs(x), axis=1)
    if not np.all(np.isfinite(envelope)) or np.max(envelope[:sr]) <= 0:
        raise ValueError(f"expected a finite strike at the start of {path}")
    start = np.argmax(envelope > 0.045 * np.max(envelope[:sr]))
    start = max(0, start - round(0.001 * sr))
    frame = x[start:start + round(sr * seconds)]
    missing = round(sr * seconds) - len(frame)
    if missing:
        frame = np.pad(frame, ((0, missing), (0, 0)))
    return frame, sr


def spectrum(x, sr, begin, end):
    frame = x[round(sr * begin):round(sr * end)]
    n = 1 << math.ceil(math.log2(max(64, len(frame) * 4)))
    w = np.hanning(len(frame))[:, None]
    energy = np.mean(abs(np.fft.rfft(w * frame, n, axis=0)) ** 2, axis=1)
    return np.fft.rfftfreq(n, 1 / sr), energy / max(1e-9, np.sum(w * w) * n / 2)


def peak_hz(k, hz, magnitudes):
    # Sub-bin frequency of a peak from the vertex of its log magnitude.
    m = magnitudes
    curvature = np.minimum(-1e-12, m[k - 1] + m[k + 1] - 2 * m[k])
    delta = np.clip(0.5 * (m[k - 1] - m[k + 1]) / curvature, -0.5, 0.5)
    return (k + delta) * hz[1]


def modes(x, sr, begin, end):
    hz, energy = spectrum(x, sr, begin, end)
    m = db(np.sqrt(energy))
    peaks, _ = signal.find_peaks(m, distance=max(1, 1.7 / ((end - begin) * hz[1])))
    peaks = peaks[hz[peaks] >= 26]
    k = peaks[np.argsort(-energy[peaks])[:32]]
    if not len(k):
        return hz[k], m[k]
    return peak_hz(k, hz, m), m[k] - m[k[0]]


def centre(x, sr, start, end):
    freq, power = spectrum(x, sr, start, end)
    return np.average(freq, weights=power) if power.sum() else 0.0


def decay(x, sr):
    # Crossings on the integrated energy curve survive beating and early
    # reflections. Use the same observation time for takes and renders.
    power = (x * x).mean(axis=1)
    energy = np.cumsum(power[::-1])[::-1]
    loss = db(np.sqrt(energy / energy[0]))
    return np.searchsorted(-loss, [10, 20, 40]) / sr


def dominant(x, sr, f0):
    freq, power = spectrum(x, sr, 0.018, 0.28)
    sel = (freq > f0 * 0.92) & (freq < f0 * 1.08)
    k = np.flatnonzero(sel)[np.argmax(power[sel])]
    return peak_hz(k, freq, db(np.sqrt(power)))


def measure(x, sr, stroke):
    peak = np.max(np.abs(x))
    t10, t20, t40 = decay(x, sr)
    pitch = 0.0
    if stroke.family != "section":
        nominal = stroke.pitch * (2 if stroke.family == "tubular_bells" else 1)
        pitch = 1200 * np.log2(dominant(x, sr, nominal) / nominal)
    return np.array([
        db(peak), db(np.sqrt(np.mean(x * x))) - db(peak), pitch,
        centre(x, sr, 0, 0.048), centre(x, sr, 0.10, 0.28),
        t10, t20, t40, np.corrcoef(x.T)[0, 1] if x.shape[1] > 1 else 1.0,
    ])


def roll_rate(x, sr):
    # Each stroke renews the top of the sound first. The pulse in that
    # envelope is clearer than counting individual onsets in a running roll.
    band = signal.sosfilt(signal.butter(3, 700, fs=sr, btype="highpass", output="sos"), x, axis=0)
    hop = round(0.003 * sr)
    blocks = band[:len(band) // hop * hop].reshape(-1, hop * x.shape[1])
    envelope = db(np.sqrt(np.mean(blocks * blocks, axis=1)))
    # Suppress the slow drift of a crescendo before looking for hand speed.
    trend = signal.sosfiltfilt(signal.butter(3, 6, fs=sr / hop, output="sos"), envelope)
    f, power = signal.welch(envelope - trend, sr / hop, nperseg=min(len(envelope), 768), nfft=2048)
    keep = (f > 7.5) & (f < 24)
    return f[keep][np.argmax(power[keep])]


def fit_loss(points, power):
    # One loss law per material. The quiet tails of the highest notes
    # often run into the noise floor, so give outliers less influence.
    f, slope = np.array(points).T
    result = optimize.least_squares(
        lambda ab: np.log((ab[0] + ab[1] * (f / 1000) ** power) / slope),
        [8.0, 40.0], bounds=(0, np.inf), loss="soft_l1", f_scale=0.12)
    a, b = result.x
    return f"{a:.2f} + {b:.2f} * (Hz / 1000)^{power} dB/s"


def fit_tube(x, sr, f0):
    # Free-free beams have roots close to pi*(n+1/2). The fourth mode
    # sounds an octave above the note. Fit shear/rotary inertia as a
    # single dimensionless correction to the squared root.
    f, _ = modes(x, sr, 0.012, 0.129)
    f4 = f[np.argmin(abs(f - 2 * f0))]
    indices = np.arange(3, 10)
    roots = (indices + 0.5) ** 2

    def model(d):
        return f4 * roots / 4.5**2 * np.sqrt((1 + d * 4.5**2) / (1 + d * roots))

    prediction = model(0.0000095 * f0)
    observed = f[np.argmin(abs(f[:, None] - prediction), axis=0)]
    keep = abs(observed / prediction - 1) < 0.045
    if np.count_nonzero(keep) < 3:
        raise ValueError(f"too few bending modes around {f0:.1f} Hz")
    result = optimize.least_squares(lambda d: np.log(model(d)[keep] / observed[keep]),
                                    [0.003], bounds=(0, 0.05))
    return result.x[0], np.median(1200 * abs(result.fun) / np.log(2)), sum(keep)


def render_path(engine, settings, notes, seconds):
    report = engine.dsp(signals=["notes"], notes=notes, seconds=seconds, patch={"params": settings},
                        save=True, sample_rate=48000)
    issues = [p for p in report["problems"] if not p.startswith("still sounding")]
    if issues:
        raise ValueError(f"{settings}: {issues}")
    return report.sig["path"]


def render(engine, stroke, seconds):
    settings = {"instrument": stroke.family}
    duration = seconds - 0.01 if stroke.roll else 0.12
    if stroke.swell:
        # The recorded crescendo reaches its crest about 1.4 s in.
        settings.update(stroke="swell", rise=1220, roll_rate=10.3)
        duration = min(duration, 1.39)
    elif stroke.roll and (stroke.family == "timpani" or stroke.key in (79, 81)):
        settings["stroke"] = "roll"
    note = dict(key=stroke.key, velocity=stroke.velocity, start_s=0.0, length_s=duration)
    return read(render_path(engine, settings, [note], seconds), seconds)


def passage(engine, sources, family, events):
    """Match a score to the nearest recorded layers and alternate repeated takes."""
    rate = 48000
    reference = np.zeros((round(SECONDS * rate), 2))
    notes = []
    counts = {}
    for event in events:
        slot, key, velocity = event[:3]
        start = slot * SIXTEENTH
        hold = event[3] if len(event) > 3 else 0.115
        notes.append(dict(key=key, velocity=velocity, start_s=start, length_s=hold))
        kettle_roll = family == "timpani" and key >= 72
        roll = kettle_roll or (family == "section" and key in (39, 41, 48, 55))
        sounding = key - 36 if kettle_roll else key
        layers = [s for s in sources if s.family == family and s.key == sounding
                  and s.roll == roll]
        layer = min(layers, key=lambda s: abs(s.velocity - velocity))
        index = counts.get(layer, 0)
        counts[layer] = (index + 1) % len(layer.files)
        x, sr = read(layer.files[index], SECONDS - start)
        if sr != rate:
            factor = math.gcd(sr, rate)
            x = signal.resample_poly(x, rate // factor, sr // factor, axis=0)
        sample = round(start * rate)
        x = x[:len(reference) - sample]
        if layer.roll:
            tail = x[round(hold * rate):]
            tail *= np.exp(-np.arange(len(tail)) / (0.036 * rate))[:, None]
        fade = min(len(x) // 4, round(0.05 * rate))
        x[-fade:] *= np.linspace(1, 0, fade)[:, None]
        # Different recording gains would otherwise dominate the phrasing.
        gain = velocity ** (2.0 if family == "timpani" else 1.58)
        reference[sample:sample + len(x)] += x * (gain / np.max(abs(x[:rate])))
    path = render_path(engine, {"instrument": family}, notes, SECONDS)
    return reference, sf.read(path, frames=len(reference), always_2d=True)[0]


def listen(pair):
    """Stream a level-matched stereo WAV without installing any audio assets."""
    buffers = []
    for x in pair:
        x = x / np.sqrt(np.mean(x * x))
        x[-4800:] *= np.linspace(1, 0, 4800)[:, None]
        buffers.extend((x, np.zeros((10560, 2))))
    both = np.concatenate(buffers)
    output = io.BytesIO()
    sf.write(output, both * (0.85 / np.max(abs(both))), 48000, format="WAV", subtype="PCM_24")
    sys.stdout.buffer.write(output.getvalue())


def phrases(args, engine):
    sources = list(takes(args.library))
    if args.audition:
        listen(passage(engine, sources, *PARTS[args.audition]))
        return
    print("                centroid Hz    crest dB   40 ms RMS")
    print("                 take model  take model  correlation")
    for name, part in PARTS.items():
        pair = passage(engine, sources, *part)
        hz = [centre(x, 48000, 0, SECONDS) for x in pair]
        crest = [db(abs(x).max() / np.sqrt(np.mean(x * x))) for x in pair]
        env = [np.sqrt(np.mean(x.reshape(-1, 1920 * 2) ** 2, axis=1)) for x in pair]
        r = np.corrcoef(*env)[0, 1]
        print(f"{name:16} {hz[0]:4.0f} {hz[1]:5.0f}  {crest[0]:4.1f} {crest[1]:5.1f}      {r:4.2f}")


def run(args, engine):
    print("                    peak   RMS   tune   0-48 100-280     t10    t20    t40  stereo")
    print("                    dBFS  dBpk  cents      Hz      Hz      s      s      s       r")
    rows = {}
    losses = {}
    selected = [item for item in takes(args.library) if args.select.search(item.label)]
    if not selected:
        raise ValueError("no playing conditions matched --select")
    for item in selected:
        refs = [read(p, args.seconds) for p in item.files]
        ref = np.median([measure(x, sr, item) for x, sr in refs], axis=0)

        if item.family in ("marimba", "xylophone", "glockenspiel"):
            losses.setdefault(item.family, []).append((item.pitch, 20 / ref[6]))

        def show(label, r, x, sr):
            print(f"{label:19} {r[0]:5.1f} {r[1]:5.1f} {r[2]:+6.1f} {r[3]:6.0f} {r[4]:7.0f} "
                  f"{r[5]:6.3f} {r[6]:6.3f} {r[7]:6.3f} {r[8]:7.2f}")
            if args.modes:
                for start, end in [(0.0, 0.075), (0.1, 0.53)]:
                    f, level = modes(x, sr, start, end)
                    print(f"  {1000 * start:3.0f} ms  " + "  ".join(
                        f"{a:.1f}/{b:+.0f}" for a, b in list(zip(f, level))[:10]))
            if item.roll:
                print(f"  roll {roll_rate(x, sr):.1f} strokes/s")
            if item.family == "tubular_bells":
                d, error, count = fit_tube(x, sr, item.pitch)
                print(f"  shear term {d:.5f} over {count} modes, median error {error:.1f} cents")

        show(item.label, ref, *refs[0])
        if engine is not None:
            x, sr = render(engine, item, args.seconds)
            model = measure(x, sr, item)
            show("  Flint", model, x, sr)
            rows.setdefault(item.group, []).append((ref, model))

    print(f"{len(selected)} conditions from {sum(len(item.files) for item in selected)} takes")
    for family, points in losses.items():
        if len(points) >= 3:
            law = fit_loss(points, 1 if family == "xylophone" else 2)
            print(f"{family} effective loss: {law}")
    for family, pairs in rows.items():
        a, b = np.moveaxis(np.array(pairs), 1, 0)
        unit = "condition" if len(pairs) == 1 else "conditions"
        print(f"{family} ({len(pairs)} {unit}), medians for takes / model")
        columns = [("attack Hz", 3), ("body Hz", 4)]
        if not family.endswith("-roll"):
            columns.append(("t20 s", 6))
        for what, col in columns:
            print(f"  {what}: {np.median(a[:, col]):.3g} / {np.median(b[:, col]):.3g}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("library", type=Path, help="VSCO-2-CE-1.1.0 folder")
    parser.add_argument("--select", default="", help="regular expression for the condition label")
    parser.add_argument("--modes", action="store_true", help="also show prominent modes in the first take")
    parser.add_argument("--seconds", type=float, default=4.0)
    option = parser.add_mutually_exclusive_group()
    option.add_argument("--phrases", action="store_true", help="compare the ten short scores")
    option.add_argument("--audition", choices=PARTS, help="stream a stereo WAV to stdout, takes first")
    parser.add_argument("--sandbox", type=Path)
    parser.add_argument("--plugin", type=Path)
    parser.add_argument("--work", type=Path, help="scratch folder outside the source tree")
    args = parser.parse_args()
    compare_parts = args.phrases or args.audition
    if compare_parts and (args.select or args.modes or args.seconds != 4.0):
        parser.error("--select, --modes and --seconds apply to single conditions")
    if args.audition and sys.stdout.isatty():
        parser.error("pipe the stereo WAV to an audio player or redirect it to a local file")
    try:
        args.select = re.compile(args.select)
    except re.error as error:
        parser.error(f"invalid selection: {error}")
    if not (args.library / "Percussion").is_dir():
        parser.error("expected the root of VSCO-2-CE-1.1.0 with a Percussion folder")
    if not 1 <= args.seconds <= 10:
        parser.error("--seconds must be between 1 and 10")
    if not compare_parts and not any((args.sandbox, args.plugin, args.work)):
        run(args, None)
        return
    if not all((args.sandbox, args.plugin, args.work)):
        parser.error("comparison requires --sandbox, --plugin and --work")
    sys.path.insert(0, os.fspath(Path(__file__).resolve().parents[2] / "stock" / "response"))
    from harness import Response, Sandbox

    args.work.mkdir(exist_ok=True, parents=True)
    with tempfile.TemporaryDirectory(dir=args.work.resolve()) as tmp:
        engine = Response(Sandbox(args.sandbox.resolve(), tmp), args.plugin.resolve())
        if compare_parts:
            phrases(args, engine)
        else:
            run(args, engine)


if __name__ == "__main__":
    main()
