# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""The diagonal, peaks between samples, folded energy and editing the curve."""

import math
import random
import shutil
from pathlib import Path

from sound import Sound, db, write_pcm

RATE = 48000


def partials(samples, hz, end):
    """Peak amplitudes and the residual over a whole number of cycles."""
    count = len(samples)
    power = 2 * math.fsum(x * x for x in samples) / count
    peaks = []
    for harmonic in range(hz, end, hz):
        w = math.tau * harmonic / RATE
        re = 2 * math.fsum(x * math.cos(i * w) for i, x in enumerate(samples)) / count
        im = 2 * math.fsum(x * math.sin(i * w) for i, x in enumerate(samples)) / count
        power -= re * re + im * im
        peaks.append(math.hypot(re, im))
    return peaks, math.sqrt(max(power, 0.0))


def spectrum(samples, hz):
    peaks, residual = partials(samples, hz, RATE // 2)
    return db(peaks[0]), db(residual / peaks[0])


def colour(t):
    # Equal peaks can conceal a nearly square wave. Keep an audible third
    # while making the upper partials fall away even on sustained overload.
    for hz, level, width in ((44, 16, .25), (116, 4, 8), (116, 16, 8), (440, 4, 16)):
        result = t.dsp(signals=["sine"], frequency_hz=hz, sample_rate=RATE, seconds=.5,
                       level_db=db(level) - 31, save=True, clean=True,
                       patch={"params": {"drive": 30, "shoulder": width}})
        samples = Sound(result).channel(.25, .5)
        a, residual = partials(samples, hz, 7 * hz)
        label = f"{hz} Hz at {level} times Ceiling"
        t.within(f"{label} fundamental", db(a[0]), -2, 0)
        t.within(f"{label} third (dBc)", db(a[2] / a[0]), -24, -17)
        t.most(f"{label} fifth (dBc)", db(a[4] / a[0]), -37 if hz == 116 else -32)
        t.most(f"{label} remaining energy (dBc)", db(residual / a[0]),
               -47 if hz == 116 else -41)

    # A high note 20 dB below a heavily driven bass must survive. The
    # first pair of modulation products can outweigh it on a flat clip.
    x = [.5 * math.sin(math.tau * 60 * i / RATE + .3) +
         .05 * math.sin(math.tau * 7060 * i / RATE) for i in range(RATE // 2)]
    path = write_pcm(t.sandbox.work / "two-tones.wav", RATE, x)
    result = t.dsp(audio_file=path, sample_rate=RATE, save=True, clean=True,
                   patch={"params": {"drive": db(8) - 1}})
    wave = Sound(result)
    bass, lo, high, hi = [wave.tone(f, .25, .5) for f in (60, 6940, 7060, 7180)]
    sides = math.hypot(10 ** ((lo - high) / 20), 10 ** ((hi - high) / 20))
    t.over("Treble relative to driven bass (dB)", high - bass, -26)
    t.under("Combined sidebands relative to treble (dB)", db(sides), -11)


def check(t):
    colour(t)
    for rate in (22050, 44100, 48000, 96000, 192000):
        x = [round(7000 * math.sin(2.87 * i)) / 32768 for i in range(6000)]
        path = write_pcm(t.sandbox.work / f"treble-{rate}.wav", rate, x)
        result = t.dsp(audio_file=path, sample_rate=rate, save=True, clean=True)
        t.near(f"{rate} Hz delay", result["latency"], 1, 0)
        t.ok(f"{rate} Hz quiet treble survives exactly",
             list(Sound(result).channel()[:len(x)]) == x)

    # Adjacent samples at a quarter of the sample rate give the sine's
    # two quadratures. Both are below a narrow joint.
    x = [.6875, .6875, -.6875, -.6875] * 4800
    path = write_pcm(t.sandbox.work / "pairs.wav", RATE, x, [-v for v in x])
    result = t.dsp(audio_file=path, sample_rate=RATE, save=True, clean=True,
                   patch={"params": {"shoulder": 1.8}})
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
    joint = 10 ** (-8 / 20)

    def direct(x):
        d = (abs(x) - joint) / (1 - joint)
        if d <= 0:
            return x
        sine = d / math.hypot(1.5, d)
        return math.copysign(joint + (1 - joint) * sine * (1.5 - .5 * sine**2), x)

    for hz in (3410, 4700, 6500):
        baseline = [direct(2 * math.sin(math.tau * hz * i / RATE)) for i in range(4800)]
        raw, fold = spectrum(baseline, hz)
        result = t.dsp(signals=["sine"], frequency_hz=hz, sample_rate=RATE, seconds=.3,
                       level_db=db(2) - 13, patch={"params": {"drive": 12}},
                       clean=True, save=True)
        tone, aliases = spectrum(Sound(result).channel(.1, .2), hz)
        t.near(f"{hz} Hz fundamental relative to ceiling", tone + 1, raw, 1.2)
        t.least(f"{hz} Hz rejection of folded energy in dB", fold - aliases, 45)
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
                patch={"params": {"drive": 9}},
                automation=[dict(param="ceiling", value=-5.5, at_s=.075),
                            dict(param="drive", value=18, at_s=.125),
                            dict(param="shoulder", value=.55, at_s=.176)])
    native = t.dsp(**args, clean=True)
    player = t.sandbox.exec({"command": "dsp.test", "args": {"script": "cornice", **args}},
                            "player")
    t.near("Player latency", player["latency"], 1, 0)
    t.ok("Player reports no faults", not player["problems"], player["problems"])
    t.ok("Player and native renders agree sample for sample",
         Sound(player).audio == Sound(native).audio)


def editor(t):
    def drag(x, y, dx, dy, **args):
        return dict(action="drag", x=x, y=y, to_x=x + dx, to_y=y + dy, **args)

    edits = t.preview([drag(187, 188, 0, 8), drag(410, 148, 0, 10),
                       drag(120, 249, 0, -15)])
    t.near("Drag the joint", edits["shoulder"], 9.6, .001)
    t.near("Drag the horizon", edits["ceiling"], -3, .001)
    t.near("Drag the slope", edits["drive"], 3, .001)
    edits = t.preview([drag(181, 362, 0, -20, shift=True),
                       dict(action="click", x=429, y=362)] +
                      [dict(action="key", key=k) for k in ("-", "3", ".", "5", "Enter", "Tab")] +
                      [dict(action="key", key="Up", shift=True)])
    t.near("Fine drag", edits["drive"], .2, .001)
    t.near("Type a ceiling", edits["ceiling"], -3.5, .001)
    t.near("Tab and fine nudge", edits["shoulder"], 8.01, .001)
    edits = t.preview([dict(action="double_click", x=94, y=360)],
                      patch={"params": {"drive": 7}})
    t.near("Double click resets Drive", edits["drive"], 0, 0)

    for value in ("off", "samples200"):
        edits = t.preview([dict(action="click", x=264, y=46),
                           dict(action="key", key="l"),
                           dict(action="key", key="d"),
                           dict(action="key", key="Up")],
                          patch={"params": {"lookahead": value, "drive": 5}})
        t.ok(f"Retire {value} from the editor", "lookahead" not in edits, edits)
        t.near("Other settings are retained", edits["drive"], 5.1, .001)
    edits = t.preview([dict(action="click", x=85, y=360),
                       dict(action="key", key="Tab", shift=True),
                       dict(action="key", key="Right")])
    t.near("Reverse tab reaches Shoulder", edits["shoulder"], 8.1, .001)
