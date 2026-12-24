# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Measure the external bass bank, optionally comparing the built instrument."""

import argparse
import io
from pathlib import Path
import sys
import tempfile

import numpy as np
import soundfile as sf

sys.dont_write_bytecode = True
from measure import (OPEN, RATE, VELOCITY, attack_pitch, audio, db, extract, fall_pitch, level, losses,
                     measurements, phase_delay, pickups, plucking_point, spectrum, takes)
from phrases import SCORES, gestures, join, phrase


class Render:
    """Use the test harness's private home so the installed plug-ins never participate."""

    def __init__(self, args, work):
        sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "stock" / "response"))
        import harness
        self.sandbox = harness.Sandbox(args.sandbox.resolve(), work)
        self.note = harness.note
        self.plugin = str(args.plugin.resolve())
        self.settings = {}
        if not args.defaults:
            steps = [{"command": "plugin.load", "as": "p", "args": {"plugin": self.plugin}},
                     {"command": "preset.load", "args": {"instance": "${p.instance}",
                      "name": "Two Cabinets", "source": "factory"}},
                     {"command": "patch.get", "args": {"instance": "${p.instance}"}}]
            reply = self.sandbox.exec({"batch": {"steps": steps}})
            self.settings = reply["results"][-1]["patch"]["params"]

    def __call__(self, notes, params, seconds):
        args = {"plugin": self.plugin, "patch": {"params": {**self.settings, **params}},
                "signals": ["notes"], "notes": [self.note(*event) for event in notes],
                "save": True, "sample_rate": RATE * 2, "seconds": seconds}
        reply = self.sandbox.exec({"command": "dsp.test", "args": args})
        if reply["problems"]:
            raise ValueError(reply["problems"])
        return audio(reply["signals"][0]["path"], seconds)


def played(take, render):
    stroke = "thumb" if take.layer.startswith("T") else "finger"
    return render([(take.key, VELOCITY[take.layer], 0, 1.96)], {"stroke": stroke}, 2.0)


def report_model(title, modes, damping, attack):
    print(f"\n{title}   {len(modes)} coherent sets of partials")
    print("                 E         A         D         G")
    values = [np.median([m.stiffness / m.take.ratio ** 2 for m in modes
                         if m.take.string == key and m.take.key <= 52]) for key in OPEN]
    print("B, ppm  ", " ".join(f"{1.e6 * v:9.1f}" for v in values))
    pitch = np.quantile([m.cents for m in modes], [.02, .50, .98])
    print("Pitch, cents, 2nd / 50th / 98th percentiles", np.round(pitch, 2))
    print("Excess pitch in cents through key 47, medians at 55 and 120 ms")
    for name, tags in (("Light finger", ("A", "B")), ("Hard finger", ("E", "F")),
                       ("Hard thumb", ("TC",))):
        cents = np.nanmedian([pair for t, pair in attack.items() if t.layer in tags], axis=0)
        print(f"  {name:>12} {cents[0]:6.1f} {cents[1]:6.1f}")
    neck, bridge = pickups(modes)
    print(f"Pickup fractions from bridge   neck {neck:.4f}   bridge {bridge:.4f}")
    print(f"Effective bridge lag including filters   {phase_delay(modes, neck, bridge):.3f} ms")
    print("Soft strokes, estimated pluck fractions from bridge")
    for layer in ("A", "B", "TA", "TB"):
        print(f"  {layer:>2}  {plucking_point(modes, layer, neck, bridge):.3f}")
    print("Partial decay in dB/s         early      later")
    freq, early, late = np.vstack(damping).T
    edges = (0, 250, 550, 900, 1750, 2900)
    for low, high in zip(edges, edges[1:]):
        here = (freq > low) & (freq <= high)
        print(f"  {low:4}–{high:4} Hz            {np.median(early[here]):7.2f}"
              f"    {np.nanmedian(late[here]):7.2f}")


def collect(bank, render):
    modes, damping, attack, rows = [], [], {}, {}
    for take in bank:
        if take.layer not in VELOCITY:
            continue
        x = played(take, render) if render else audio(take.path, 2.0)
        rows[take] = measurements(x)
        row = extract(take, x)
        if row is not None:
            modes.append(row)
            if take.key <= 52:
                damping.append(losses(row, x))
            if take.key <= 47:
                attack[take] = [attack_pitch(row, x, t) for t in (.055, .120)]
    return modes, damping, attack, rows


def summary(recorded, model):
    print("\nMean through key 47, bank / instrument when available")
    labels = ("RMS dBFS", "peak dBFS", "early Hz", "later Hz", "B-N dB", "L/R corr")
    width = 14 if model else 10
    print("Layer" + "".join(f"{name:>{width}}" for name in labels))
    for tag in VELOCITY:
        group = [t for t in recorded if t.layer == tag and t.key <= 47]
        means = [np.mean([source[t] for t in group], axis=0) for source in (recorded, model)
                 if source is not None]
        formatted = ["/".join(f"{v:.{digits}f}" for v in values)
                     for digits, values in zip((1, 1, 0, 0, 1, 2), zip(*means))]
        print(f"{tag:>5}" + "".join(f"{v:>{width}}" for v in formatted))
    if model:
        print("\nMedian instrument minus bank, all strengths")
        print("Keys     RMS dB   peak dB  early Hz  later Hz    B-N dB  L/R corr")
        for lo, hi in ((28, 32), (33, 37), (38, 42), (43, 47), (48, 64)):
            delta = [model[t] - recorded[t] for t in recorded if lo <= t.key <= hi]
            print(f"{lo}–{hi}", " ".join(f"{q:8.2f}" for q in np.median(delta, axis=0)))


def report_gestures(bank, render, folder):
    spans = (0, 25, 60, 120, 180, 240)

    def slide(x):
        z, step = spectrum(x, .025, .22)
        f = np.arange(len(z)) * step
        use = (f > 700) & (f < 2800)
        peak = f[use][np.argmax(np.linalg.norm(z[use], axis=1))]
        return [peak, *(level(side) for side in x[:round(.15 * RATE)].T)]

    def levels(x):
        ms = RATE // 1000
        return [level(x[a * ms:b * ms].mean(axis=1)) for a, b in zip(spans, spans[1:])]

    def falls(x):
        return [fall_pitch(x, t) for t in (.055, .210, .375)]

    for name, read, label in (
        ("shifts", slide, "Slides, median peak in 700–2800 Hz, then left and right dBFS"),
        ("falls", falls, "Release slides, median pitch at 55, 210 and 375 ms in Hz"),
        ("ghosts", levels, f"Dead strokes, median dBFS by ms {spans}"),
    ):
        print(f"\n{label}")
        x, y = gestures(name, bank, render)
        print("  Bank      ", np.median([read(t) for t in x], axis=0).round(1))
        if render:
            print("  Instrument", np.median([read(t) for t in y], axis=0).round(1))
            if folder:
                sf.write(folder / f"strata-{name}.wav", join(y), RATE, subtype="FLOAT")


def passages(bank, render, folder):
    print("\nPassages, bank / instrument")
    print("             RMS dBFS     peak dBFS   crest dB")
    for name in SCORES:
        x, y = phrase(name, bank, render)
        if folder:
            sf.write(folder / f"strata-{name}.wav", y, RATE, subtype="FLOAT")
        mixed = np.array([x.mean(axis=1), y.mean(axis=1)])
        rms = np.array([level(z) for z in mixed])
        peak = db(abs(mixed).max(axis=1))
        print(f"{name:>8}", "   ".join(f"{a:5.1f}/{b:5.1f}" for a, b in (rms, peak, peak - rms)))


def listen(which, bank, render):
    if which in SCORES:
        x, y = phrase(which, bank, render)
    elif which in ("shifts", "falls", "ghosts"):
        x, y = [join(group[:8]) for group in gestures(which, bank, render)]
    else:
        try:
            layer, key = which.split(":")
            take = next(t for t in bank if t.layer == layer and t.key == int(key)
                        and t.layer in VELOCITY)
        except (StopIteration, ValueError):
            raise ValueError("choose a score or a recorded layer and sounding key, e.g. D:28") from None
        x, y = audio(take.path, 1.48), played(take, render)[:round(1.48 * RATE)]
        for sound in (x, y):
            sound[-960:] *= np.linspace(1, 0, 960)[:, None]
    a, b = x.mean(axis=1), y.mean(axis=1)
    b *= 10 ** ((level(a) - level(b)) / 20)
    pair = np.concatenate((a, np.zeros(RATE // 4), b))
    stream = io.BytesIO()
    sf.write(stream, .93 * pair / np.max(np.abs(pair)), RATE, format="WAV", subtype="PCM_16")
    sys.stdout.buffer.write(stream.getvalue())


def run(args, bank, render):
    if args.listen:
        listen(args.listen, bank, render)
        return
    modes, damping, attack, recorded = collect(bank, None)
    report_model("Bank", modes, damping, attack)
    model = None
    if render:
        modes, damping, attack, model = collect(bank, render)
        if not args.defaults:
            report_model("Two Cabinets", modes, damping, attack)
    summary(recorded, model)
    if args.auditions:
        args.auditions.mkdir(exist_ok=True, parents=True)
    report_gestures(bank, render, args.auditions)
    if render:
        passages(bank, render, args.auditions)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("sfz", type=Path, help="directory of the ten SFZ maps")
    parser.add_argument("--plugin", type=Path, help="built Strata CLAP")
    parser.add_argument("--sandbox", type=Path, help="built command sandbox")
    parser.add_argument("--work", type=Path, help="parent for a temporary private home")
    parser.add_argument("--defaults", action="store_true",
                        help="use the initial sound instead of Two Cabinets")
    output = parser.add_mutually_exclusive_group()
    output.add_argument("--listen", help="send a matched mono WAV to stdout for a layer and key "
                        "(D:28) or " + ", ".join((*SCORES, "shifts", "falls", "ghosts")))
    output.add_argument("--auditions", type=Path, help="save the instrument's stereo scores here")
    args = parser.parse_args()
    if args.listen and sys.stdout.isatty():
        parser.error("pipe --listen to a WAV player")
    compare = any((args.plugin, args.sandbox, args.work, args.defaults, args.listen, args.auditions))
    if compare and not all((args.plugin, args.sandbox, args.work)):
        parser.error("provide --plugin, --sandbox and --work together")
    try:
        bank = takes(args.sfz)
        print(f"Read {len(bank)} takes", file=sys.stderr)
        if not compare:
            run(args, bank, None)
            return
        if not args.plugin.exists():
            parser.error(f"cannot find plug-in {args.plugin}")
        if not args.sandbox.is_file():
            parser.error(f"cannot find sandbox {args.sandbox}")
        args.work.mkdir(exist_ok=True, parents=True)
        with tempfile.TemporaryDirectory(dir=args.work.resolve()) as work:
            run(args, bank, Render(args, Path(work)))
    except (ValueError, OSError, sf.LibsndfileError) as error:
        parser.error(str(error))


if __name__ == "__main__":
    main()
