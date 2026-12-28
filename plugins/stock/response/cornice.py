# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""The diagonal, peaks between samples, folded energy and editing the curve."""

import math
import random
import shutil
from pathlib import Path

from sound import Sound, db, write_pcm

RATE = 48000


def spectrum(samples, hz):
    """Project out every in-band harmonic over an integer number of cycles."""
    count = len(samples)
    power = 2 * math.fsum(x * x for x in samples) / count
    fundamental = 0.0
    for harmonic in range(hz, RATE // 2, hz):
        w = math.tau * harmonic / RATE
        re = 2 * math.fsum(x * math.cos(i * w) for i, x in enumerate(samples)) / count
        im = 2 * math.fsum(x * math.sin(i * w) for i, x in enumerate(samples)) / count
        power -= re * re + im * im
        if harmonic == hz:
            fundamental = math.hypot(re, im)
    return db(fundamental), db(math.sqrt(max(power, 0.0)) / fundamental)


def check(t):
    for latency in (0, 200):
        response(t, latency)


def response(t, latency):
    select = {"lookahead": "samples200"} if latency else {}
    mode = f"{latency} samples"
    for rate in (22050, 44100, 48000, 96000, 192000):
        x = [round(7000 * math.sin(2.87 * i)) / 32768 for i in range(6000)]
        path = write_pcm(t.sandbox.work / f"treble-{rate}.wav", rate, x)
        result = t.dsp(audio_file=path, sample_rate=rate, save=True, clean=True,
                       patch={"params": select})
        t.near(f"{rate} Hz delay, {mode}", result["latency"], latency, 0)
        t.ok(f"{rate} Hz quiet treble survives exactly, {mode}",
             list(Sound(result).channel()[:len(x)]) == x)

    # Adjacent samples at a quarter of the sample rate give the sine's
    # two quadratures. Both are below the joint at the default settings.
    x = [.6875, .6875, -.6875, -.6875] * 4800
    path = write_pcm(t.sandbox.work / "pairs.wav", RATE, x, [-v for v in x])
    result = t.dsp(audio_file=path, sample_rate=RATE, save=True, clean=True,
                   patch={"params": select})
    wave = Sound(result)
    a = wave.channel(.1, .3)
    b = wave.channel(.1, .3, 1)
    t.ok("Opposite channels remain opposite", all(l == -r for l, r in zip(a, b)))
    crest = max(math.hypot(l, r) for l, r in zip(a, a[1:]))
    t.over("Input crests above the ceiling", db(math.hypot(*x[:2])), -1)
    t.within("Reconstructed quarter-rate crest", db(crest), -1.35, -1)
    t.near("Input meter", result.read("input_peak"), db(x[0]), .002)
    peak = max(map(abs, a))
    t.near("Output meter", result.read("output_peak"), db(peak), .0006)
    t.near("Difference meter", result.read("removed"), db(x[0] / peak), .0006)

    # Compare the same geometric shoulder evaluated point by point.
    joint = 10 ** (-1.8 / 20)

    def direct(x):
        d = (abs(x) - joint) / (1 - joint)
        if d <= 0:
            return x
        return math.copysign(joint + (1 - joint) * d / math.hypot(1, d), x)

    for hz in (3410, 4700, 6500):
        baseline = [direct(2 * math.sin(math.tau * hz * i / RATE)) for i in range(4800)]
        raw, fold = spectrum(baseline, hz)
        result = t.dsp(signals=["sine"], frequency_hz=hz, sample_rate=RATE, seconds=.3,
                       level_db=db(2) - 13, patch={"params": {"drive": 12, **select}},
                       clean=True, save=True)
        tone, aliases = spectrum(Sound(result).channel(.1, .2), hz)
        t.near(f"{hz} Hz fundamental relative to ceiling", tone + 1, raw, 1.2)
        t.least(f"{hz} Hz rejection of folded energy in dB", fold - aliases,
                16 if latency else 45)
        t.most(f"{hz} Hz sample peak", result.read("peak"), -1)

    # Exercise the player with a genuinely bent signal and moving settings.
    work = t.sandbox.work / "player" / "scripts" / "cornice"
    work.mkdir(parents=True, exist_ok=True)
    script = Path(t.plugin).parents[1] / "stock" / "stock-cornice" / "cornice.cpp"
    shutil.copyfile(script, work / "cornice.cpp")
    noise = random.Random(94)
    series = [noise.randrange(-19000, 19001) / 32768 for _ in range(RATE // 4)]
    path = write_pcm(t.sandbox.work / "motion.wav", RATE, series, [-v for v in series])
    args = dict(audio_file=path, sample_rate=RATE, save=True,
                patch={"params": {"drive": 9, **select}},
                automation=[dict(param="ceiling", value=-5.5, at_s=.075),
                            dict(param="drive", value=18, at_s=.125),
                            dict(param="shoulder", value=.55, at_s=.176)])
    native = t.dsp(**args, clean=True)
    player = t.sandbox.exec({"command": "dsp.test", "args": {"script": "cornice", **args}},
                            "player")
    t.near(f"Player latency, {mode}", player["latency"], latency, 0)
    t.ok("Player reports no faults", not player["problems"], player["problems"])
    t.ok("Player and native renders agree sample for sample",
         Sound(player).audio == Sound(native).audio)


def editor(t):
    def drag(x, y, dx, dy, **args):
        return dict(action="drag", x=x, y=y, to_x=x + dx, to_y=y + dy, **args)

    edits = t.preview([drag(227, 157, 0, 8), drag(410, 148, 0, 10),
                       drag(120, 249, 0, -15)])
    t.near("Drag the joint", edits["shoulder"], 3.4, .001)
    t.near("Drag the horizon", edits["ceiling"], -3, .001)
    t.near("Drag the slope", edits["drive"], 3, .001)
    edits = t.preview([drag(181, 362, 0, -20, shift=True),
                       dict(action="click", x=429, y=362)] +
                      [dict(action="key", key=k) for k in ("-", "3", ".", "5", "Enter", "Tab")] +
                      [dict(action="key", key="Up", shift=True)])
    t.near("Fine drag", edits["drive"], .2, .001)
    t.near("Type a ceiling", edits["ceiling"], -3.5, .001)
    t.near("Tab and fine nudge", edits["shoulder"], 1.81, .001)
    edits = t.preview([dict(action="double_click", x=94, y=360)],
                      patch={"params": {"drive": 7}})
    t.near("Double click resets Drive", edits["drive"], 0, 0)

    edits = t.preview([dict(action="click", x=264, y=46)])
    t.ok("Select lookahead", edits["lookahead"] == "samples200", edits)
    edits = t.preview([dict(action="click", x=85, y=360), dict(action="key", key="l")],
                      patch={"params": {"lookahead": "samples200"}})
    t.ok("Return to zero latency", edits["lookahead"] == "off", edits)
    edits = t.preview([dict(action="click", x=85, y=360),
                       dict(action="key", key="Tab", shift=True),
                       dict(action="key", key="Right")])
    t.ok("Reverse tab reaches Lookahead", edits["lookahead"] == "samples200", edits)
