# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Musical rejection, noise density, stereo selection and exact residual monitoring."""

import math
import random

from sound import Sound, db, rms, write_pcm


def check(t):
    def run(rate=48000, hz=1000, seconds=.51, signal="sine", key=None, **params):
        return t.dsp(signals=[signal], sample_rate=rate, frequency_hz=hz, seconds=seconds,
                     save=True, patch={"params": params}, **({"sidechain": key} if key else {}))

    for rate, n in ((22050, 256), (44100, 512), (48000, 512), (96000, 1024),
                    (192000, 2048), (384000, 4096)):
        for i, window in enumerate(("short", "medium", "long", "deep")):
            r = run(rate, seconds=.13, signal="impulse", window=window, depth=0)
            tag = f"Impulse at {rate} Hz with {window} window"
            t.near(tag + " latency", r["latency"], min(8192, n * 2 ** i) * 5 // 4, 0)
            z = Sound(r).channel()
            t.near(tag + " first frame", db(z[0]), -12, .001)
            t.near(tag + " remaining frames", max(abs(v) for v in z[1:]), 0, 0)

    # A partial can straddle several analysis lines. Following their
    # phase prevents the gain from varying with sub-bin position.
    for hz in (800, 875, 984, 1001, 3180, 7253, 13001, 19000):
        r = run(hz=hz, depth=9)
        t.near(f"Tone at {hz} Hz", Sound(r).tone(hz, .28, .49), -21, .13)

    for placement in ("stereo", "mid", "side", "left", "right"):
        params = {"placement": placement, "depth": 17, "contrast": 4, "mix": 79, "threshold": -83}
        signals = [Sound(run(signal="noise", listen=tap, **params)).audio
                   for tap in ("dry", "result", "removed")]
        dry, audible, residue = signals
        t.under(placement + " output and residue reconstruct the input",
                max(abs(a - b - c) for a, b, c in zip(dry, audible, residue)), 6e-8)
        t.ok(placement + " dry equals zero depth",
             dry == Sound(run(signal="noise", depth=0, placement=placement)).audio)
        if placement in ("left", "right"):
            c = 0 if placement == "right" else 1
            t.ok(placement + " leaves the other channel intact", dry[c::2] == audible[c::2])
            t.over(placement + " does remove energy", rms(residue[1 - c::2]), 1e-6)

    def path(name, *channels):
        return write_pcm(t.sandbox.work / (name + ".wav"), 48000, *channels)

    def pair(source, side=None, rate=48000, **params):
        return t.dsp(signals=["file"], audio_file=source, save=True, sample_rate=rate,
                     patch={"params": params}, **({"sidechain_file": side} if side else {}))

    def sine(hz, n=48000):
        return [.12 * math.sin(math.tau * i * hz / 48000) for i in range(n)]

    a, b = sine(937.5), sine(3375)
    source = path("sum-difference", [x + y for x, y in zip(a, b)], [x - y for x, y in zip(a, b)])
    for placement, target, preserve in (("mid", 937.5, 3375), ("side", 3375, 937.5)):
        y = Sound(pair(source, placement=placement, depth=15))
        for c in (0, 1):
            t.near(placement + " selected", y.tone(target, .5, .95, c), db(.12) - 15, .04)
            t.near(placement + " preserved", y.tone(preserve, .5, .95, c), db(.12), .001)

    # Opposite key phases should trigger the same reduction as a centre send.
    key = path("key", b, [-y for y in b])
    params = {"mode": "space", "threshold": -36, "depth": 11, "spread": 19}
    y = Sound(pair(source, key, **params))
    t.near("Frequency of the key", y.tone(3375, .45, .95), db(.12) - 11, .01)
    t.near("Outside the key", y.tone(937.5, .45, .95), db(.12), .001)
    t.ok("No key preserves the input",
         Sound(pair(source, **params)).audio == Sound(pair(source, depth=0)).audio)
    t.ok("The external monitor preserves both key channels",
         Sound(pair(source, key, listen="key")).channel(0, 1, 1) ==
         Sound(pair(key, depth=0)).channel(0, 1, 1))
    mask = {f"contour{i}.weight": 0 for i in range(26, 38)}
    t.near("Paint protects the note", Sound(pair(source, key, **mask, **params)).tone(3375, .45, .95),
           db(.12), .001)

    # Energy at the same level, with and without predictable phase.
    rng = random.Random(300)
    raw = [rng.uniform(-1, 1) for _ in range(48000)]
    consonant = [sum(v * h for v, h in zip(raw[i:i + 5], (-1, -.1, 1.8, -.1, -1)))
                 for i in range(len(raw) - 4)]
    scale = .085 / rms(consonant)
    hiss = [scale * s for s in consonant]
    breath = path("breath", hiss)
    params = {"mode": "ess", "window": "short", "attack": 0, "depth": 9, "edge": 3300}
    air = Sound(pair(breath, **params))
    t.under("Unpredictable treble", air.level(.3, .92) - db(rms(hiss)), -7.3)
    held = Sound(pair(path("held", sine(7481)), **params))
    t.near("Held high note", held.tone(7481, .3, .92), db(.12), .02)
    low = Sound(pair(path("body", sine(393)), **params))
    t.near("Below Edge", low.tone(393, .45, .94), db(.12), .001)

    floor = [rng.uniform(-.007, .007) for _ in range(120000)]
    recording = path("room", floor)
    tones = sine(1609, len(floor))
    mix = path("music", [x + y for x, y in zip(floor, tones)])
    for size, rate in (("short", 44100), ("medium", 48000), ("long", 96000), ("deep", 48000)):
        params = {"mode": "hush", "threshold": -47, "depth": 14, "attack": 1, "release": 63,
                  "window": size, "spread": 14}
        damped = Sound(pair(recording, rate=rate, **params))
        normal = Sound(pair(recording, rate=rate, depth=0))
        t.within(size + " steady background", damped.level(.75, 2.4) - normal.level(.75, 2.4),
                 -14.01, -12.5)
        with_note = Sound(pair(mix, rate=rate, **params))
        t.near(size + " foreground survives", with_note.tone(1609, .4, 2.3), db(.12), .025)


def editor(t):
    def keys(*names):
        return [{"action": "key", "key": k} for k in names]

    def click(x, y):
        return {"action": "click", "x": x, "y": y}

    def drag(x, y, u, v, **kw):
        return {"action": "drag", "x": x, "y": y, "to_x": u, "to_y": v, **kw}

    r = t.preview([click(320, 32), *keys("g", "9", ".", "2", "Tab", "3", "8", "Tab",
                                          "-", "1", "7", "Tab", "5", ".", "3", "k", "Enter", "d")])
    for name, value in (("depth", 9.2), ("threshold", -38), ("excess", -17), ("edge", 5300)):
        t.near("Type " + name, r[name], value, .001)
    t.ok("Hear consonants", r["mode"] == "ess" and r["listen"] == "removed")
    r = t.preview([drag(68, 408, 748, 336)])
    for j in range(41):
        t.near("Freehand point " + str(j), r.get(f"contour{j + 1}.weight", 100), 2.5 * j, .001)
    r = t.preview([drag(136, 214, 272, 219), *keys("i", "z"), click(280, 568), click(838, 563)])
    t.ok("Range isolation", r["contour1.weight"] == 0 and r["contour14.weight"] == 50 and
         r.get("contour8.weight", 100) == 100)
    t.ok("Side only, long analysis", r["placement"] == "side" and r["window"] == "deep")
    r = t.preview([click(210, 241), *keys("4", "p", "l")], signal="noise", seconds=2)
    t.ok("Noise print sets a measured floor", -80 < r["threshold"] < -8)
    t.over("Pink noise loses energy per Hz in the treble", r["contour12.colour"] - r["contour36.colour"], 11)
    # A captured contour must be usable by a fresh processor. Recall it
    # with another time resolution and test a longer run of the same bed.
    recall = dict(r, window="long", depth=12)
    x = t.dsp(signals=["noise"], seconds=3, save=True, patch={"params": recall})
    y = t.dsp(signals=["noise"], seconds=3, save=True, patch={"params": {"depth": 0}})
    t.over("Recalled pink print", Sound(y).level(1, 2.4) - Sound(x).level(1, 2.4), 6)
    r = t.preview([click(555, 32), click(882, 334)], signal="silence", seconds=.6)
    t.ok("Silence leaves the print untouched", len(r) == 1 and r["mode"] == "hush")
