# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Hysteresis, pre-opening, expansion, repeated attacks and learning by example."""

import math

from sound import Sound, db, write_pcm

RATE = 48000


def check(t):
    def run(rate=RATE, level=-24, hz=1000, signal="sine", path=None, side=None, seconds=.6, **params):
        return t.dsp(signals=[signal if not path else "file"], save=True, sample_rate=rate,
                     level_db=level, seconds=seconds, frequency_hz=hz, patch={"params": params},
                     **({"sidechain": side} if side else {}), **({"audio_file": path} if path else {}))

    for level in (-48, -32, -16):
        for action in ("gate", "duck", "expand"):
            args = dict(mode=action, ratio=2.5, threshold=-27, range=18, release=28)
            out = run(level=level, **args)
            if action == "expand":
                expect = min(18, 1.5 * max(0, -27 - level))
            else:
                expect = 18 if ((level < -27) == (action == "gate")) else 0
            t.near(f"{action} at {level}", Sound(out).tone(1000, .4, .6), level - expect, .002)
            t.near(f"{action} gain at {level}", out.read("gain_meter"), -expect, .004)

    # A low monophonic step, a crossing, sustain inside the gap, close.
    n = 48
    x = [.00390625] * (100 * n) + [.5] * (50 * n) + [.125] * (60 * n) + [.00390625] * (150 * n)
    path = write_pcm(t.sandbox.work / "plateau.wav", RATE, x, [-a for a in x])
    args = dict(path=path, threshold=-12, hysteresis=9, hold=16, attack=10, release=40, range=96)
    for preview, anticipation in (("live", 0), ("ms9", 3), ("ms36", 12)):
        sample = Sound(run(lookahead=preview, **args))
        y, z = sample.channel(), sample.channel(index=1)
        t.near("Closed before the attack " + preview, max(abs(u) for u in y[:(100-anticipation)*n]), 0, 0)
        first = (100 - anticipation) * n
        # The detector holds its two-millisecond peak through the end of
        # anticipation. Hold starts on the first frame without that peak.
        last = (210 + 2 + 16) * n - 2
        for j in (1, 25, 50, 75, 100):
            u = j * .01
            a = first + round(u * 10 * n) - 1
            b = last + round(u * 40 * n)
            rise = (a - first + 1) / (10 * n)
            fall = (b - last) / (40 * n)
            t.near(f"Opening {preview} {j}%", y[a] / x[a], rise**2 * (3 - 2 * rise), 1e-6)
            t.near(f"Closing {preview} {j}%", y[b] / x[b], 1 - fall**2 * (3 - 2 * fall), 1e-6)
        t.near(f"Unbroken sustain {preview}", min(y[i] / x[i] for i in range(160*n, last)), 1, 0)
        t.near("Stereo link " + preview, max(abs(l+r) for l, r in zip(y, z)), 0, 0)
        t.near("Closed floor " + preview, max(abs(v) for v in y[280*n:]), 0, 0)

    for rate in (22050, 44100, 48000, 96000, 192000, 384000):
        for ms in (0, 3, 9, 18, 36):
            count = int(rate*ms*.001+.5)
            lead = count - int(count*2/3+.5)
            r = run(rate, -12, signal="impulse", attack=15, hold=0, hysteresis=30, threshold=-90,
                    range=96, release=24, seconds=.1, lookahead=f"ms{ms}" if ms else "live")
            t.near(f"Latency {rate} Hz {ms} ms", r["latency"], count, 0)
            u = (lead + 1) / (.015*rate)
            t.near(f"First sample {rate} Hz {ms} ms", Sound(r).audio[0], 10**(-12/20)*u*u*(3-2*u), 1e-7)
            t.near("Close even below the meter floor", r.read("gain_meter"), -96, 0)

    for hz, want in ((50, -24), (1000, -36)):
        s = run(side={"signal": "sine", "frequency_hz": hz, "level_db": -9},
                key="external", mode="duck", low_cut=340, threshold=-24, range=12, seconds=2)
        t.near(f"Duck from {hz} Hz external key", Sound(s).tone(1000, 1.25, 1.45), want, .02)
    for option in ({"key": "external"}, {"mode": "expand", "ratio": 1}, {"listen": "dry"},
                   {"range": 0}, {"listen": "key"}):
        t.near("Unity " + str(option), run(threshold=0, **option).read("gain"), 0, .001)
    t.silent("Silent unplugged key", run(key="external", listen="key").read("peak"))
    for param in ("low_cut", "high_cut"):
        t.near("Key " + param, run(listen="key", **{param: 1000}).read("gain"), -3.0103, .02)

    # Two attacks well above threshold with no closing in between.
    x = [.03125] * 7200 + [.25] * 7200
    path = write_pcm(t.sandbox.work / "pair.wav", RATE, x, [-v for v in x])
    s = dict(path=path, mode="shape", strike=6, body=-9, length=44, threshold=-42, attack=.2,
             hold=11, retrigger=6, lookahead="live")
    y = Sound(run(**s)).channel()
    for i in (0, 7200):
        t.over("Raised strike", db(y[i+130] / x[i+130]), 5.6)
        t.near("Quiet body", db(y[i+5000] / x[i+5000]), -9, .001)
    delta = Sound(run(listen="change", **s)).channel()
    t.under("Adding Change reconstructs Result", max(abs(a+b-c) for a,b,c in zip(x,delta,y)), 3e-8)


def editor(t):
    def keys(*names):
        return [{"action": "key", "key": name} for name in names]

    def click(x, y, **extra):
        return {"action": "click", "x": x, "y": y, **extra}

    def drag(x, y, u, v, **extra):
        return {"action": "drag", "x": x, "y": y, "to_x": u, "to_y": v, **extra}

    # Two separated notes in an exact two-second history. Select their
    # attacks, then feed the resulting patch a new quiet example of one
    # and a much louder interferer. Exercise the stereo energy detector.
    def notes(name, lo, hi):
        x = [0.] * (2 * RATE)
        for j in range(2):
            hz, a = ((228, lo), (5166, hi))[j]
            for i in range(RATE // 2):
                x[RATE*j + i] = a*math.sin(math.tau*i*hz/RATE)
        return write_pcm(t.sandbox.work/(name+".wav"), RATE, x, [-v for v in x])

    # A loud broadband signal lights all twelve rows at once.
    t.preview([], signal="noise", level_db=0, seconds=4.1)
    learn = notes("examples", .4, .02)
    test = notes("test", .009, .6)
    events = [click(475, 87), click(680, 87), drag(66, 205, 113, 205),
              drag(395, 163, 458, 164, alt=True)]
    args = dict(signal="file", audio_file=learn)
    learned = t.preview(events, **args)
    t.near("Keep low component", learned["band4.keep"], 0, 1)
    t.near("Reject high component", learned["band10.reject"], 0, 1)
    t.under("Keep distant bands separate", learned["band4.reject"], -22)
    t.under("Reject distant bands separate", learned["band10.keep"], -22)

    def listen(params):
        return Sound(t.dsp(signals=["file"], sample_rate=RATE, audio_file=test, save=True,
                           patch={"params": {"lookahead": "ms36", "threshold": -52, "attack": 1,
                                             "range": 54, "hold": 12, "release": 30, **params}}))

    heard = listen(learned)
    t.near("Open for the softer note", heard.tone(228, .15, .44), db(.009), .03)
    t.near("Close for the louder one", heard.tone(5166, 1.17, 1.44), db(.6)-54, .02)
    t.near("Ignore the profiles", listen({**learned, "selectivity": 0}).tone(5166, 1.2, 1.4),
           db(.6), .01)
    both = t.preview(events + [click(797, 80), drag(395, 186, 460, 160, ctrl=True),
                               click(873, 80), click(979, 82)], **args)
    t.over("Merge in the high note", both["band10.keep"], -1)
    t.over("Retain the low note", both["band4.keep"], -1)
    t.ok("Clear only Reject", not any(k.endswith(".reject") and v > -60 for k,v in both.items()))

    p = t.preview([click(482, 30), click(72, 506), *keys("-", "4", "3", "Tab", "1", "2", "Tab",
                   "-", "5", "Tab", "1", ".", "2", "Enter", "e"),
                   click(840, 421), *keys("2", "5", "0", "Tab", "4", "k", "Enter")])
    t.ok("Shaping and solo", p["mode"] == "shape" and p["listen"] == "change")
    for k, want in (("threshold", -43), ("hysteresis", 12), ("strike", -5), ("body", 1.2),
                    ("low_cut", 250), ("high_cut", 4000)):
        t.near(k + " entry", p[k], want, .001)
    p = t.preview([drag(800, 127, 982, 155), drag(125, 275, 140, 310.5),
                   drag(572, 322, 572, 339.25, alt=True), click(448, 579)])
    t.over("Draw across intermediate bands", p["band6.keep"], -30)
    t.near("Threshold from the level history", p["threshold"], -34, .001)
    t.near("Set closing level directly", p["hysteresis"], 20, .001)
    t.ok("Long recognition window", p["lookahead"] == "ms36")
