# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Undertow's calibrated curve, integration, lead time, keys and direct editing."""

import math

from sound import Sound, db


def check(t):
    def run(rate=48000, level=-12, hz=1000, signal="sine", key=None, seconds=.5, **params):
        return t.dsp(signals=[signal], save=True, seconds=seconds, sample_rate=rate,
                     frequency_hz=hz, level_db=level,
                     patch={"params": {"attack": .6, "threshold": -24, "ratio": 3, "rms": 0,
                                       "knee": 0, "memory": 0, **params}},
                     **({"sidechain": key} if key else {}))

    # The knee is centred on threshold. For a step well above it, doubling
    # the power blend from half to all RMS loses a further 1.76 dB.
    for level in [-40, -26, -24, -21, -12, -6, 0]:
        r = run(level=level)
        expected = max(0, (level + 24) * 2 / 3)
        t.near(f"{level} dBFS, steady gain", r.read("gain"), -expected, .02)
        t.near(f"{level} dBFS, reduction", r.read("reduction"), expected, .02)
    t.near("knee centre at 3:1", run(level=-24, knee=16).read("reduction"), 1.0, .02)
    t.near("limited to 3 dB", run(level=-2, range=3, knee=9).read("gain"), -3, .02)
    t.near("unity ratio", run(ratio=1, knee=20).read("gain"), 0, .001)
    for rms in (0, 25, 50, 75, 100):
        r = run(rms=rms)
        key = -12 + 10 * math.log10(1 - rms / 200)
        t.near(f"detector at {rms}% RMS", r.read("key_level"), key, .01)
        t.near(f"reduction at {rms}% RMS", r.read("reduction"), (key + 24) * 2 / 3, .01)
    t.under("100 Hz sine at full RMS, distortion in percent",
            run(hz=100, attack=15, rms=100, seconds=1.2).read("thd"), .015)
    t.near("linear parallel blend", run(mix=50).read("gain"), db(.5 + .5 * 10 ** -.4), .01)
    t.near("power matching", run(match=True, seconds=3).read("makeup"), 8, .12)
    t.near("matching limit", run(match=True, seconds=2, threshold=-45).read("makeup"), 12, .02)

    for rate in (22050, 44100, 48000, 96000, 192000):
        for ms in (0, 1, 6, 12):
            r = run(rate=rate, signal="impulse", seconds=.1, level=-6, threshold=-30,
                    attack=3, lookahead=f"ms{ms}" if ms else "off")
            n = int(rate * ms * .001 + .5)
            t.near(f"{rate} Hz latency at {ms} ms", r["latency"], n, 0)
            want = -6 - 16 * (1 - math.exp(-(n + 1) / (.003 * rate)))
            t.near(f"{rate} Hz leading sample at {ms} ms", db(Sound(r).audio[0]), want, .001)

    for opt in ({"mix": 0}, {"ratio": 1}, {"range": 0}, {"output": 12, "monitor": "bypass"},
                {"channels": "side"}, {"source": "external"}):
        t.near(f"unchanged at {opt}", run(**opt).read("gain"), 0, .002)
    for which in ("mid", "mid_side", "stereo"):
        t.near(f"centred input in {which}", run(channels=which).read("gain"), -8, .01)

    def clip(**params):
        return Sound(run(signal="noise", lookahead="ms3", **params)).channel()

    dry = clip(monitor="bypass")
    wet = clip(mix=72)
    removed = clip(mix=72, monitor="removed", output=-11)
    t.under("removed plus compressed equals aligned dry before output",
            max(abs(x - a - b) for x, a, b in zip(dry, wet, removed)), 2e-8)
    t.ok("dry path exact", dry == clip(range=0))
    # The key's filters ring on after the signal; the compressor alone doesn't.
    t.ok("key at open settings", dry == clip(monitor="key")[:len(dry)])
    t.silent("no phantom external key", run(source="external", monitor="key").read("peak"))
    for f, loss in ((1000, -12), (50, 0)):
        r = run(source="external", low_cut=250, seconds=2,
                key={"signal": "sine", "frequency_hz": f, "level_db": -6})
        t.near(f"{f} Hz external key through 250 Hz HP", r.sig["sidechain"]["gain_change_db"],
               loss, .03)
        if f == 1000:
            # The high-pass transient at the onset charges the peak cell.
            # Check it apart from the settled ratio on the sustained key.
            sample = Sound(r)
            t.within("extra initial cut from high-pass step",
                     sample.level(1.35, 1.45) - sample.level(.52, .55), .2, .55)
            t.near("settled key after the filter rings out", sample.level(1.35, 1.45),
                   -27.0, .01)
    for f, params in [(1000, {"low_cut": 1000}), (4000, {"high_cut": 4000})]:
        r = run(monitor="key", hz=f, **params)
        t.near(f"audition {params}", r.read("gain"), -3.0103, .02)

    def after_key(length, memory, hold=0):
        end = 1.25
        r = run(source="external", release=100, hold=hold, seconds=1.5, memory=memory, attack=.2,
                key={"signal": "sine", "frequency_hz": 1000, "level_db": -6,
                     "start_s": end-length, "length_s": length})
        return Sound(r).level(end+.099, end+.109)
    brief = after_key(.01, 100)
    long = after_key(1.2, 100)
    t.over("charged memory releases more slowly, dB", brief-long, 1.7)
    t.near("zero memory releases both alike", after_key(.01, 0), after_key(1.2, 0), .01)
    t.near("hold pins the reduction", after_key(.01, 0, 120), -27.0103, .01)


def editor(t):
    def click(x, y, action="click", **args):
        return {"action": action, "x": x, "y": y, **args}

    def type_keys(*values):
        return [{"action": "key", "key": c} for c in values]

    e = t.preview([click(69, 446), *type_keys("-", "2", "6", ".", "5", "Tab",
                                             "4", ".", "5", "Enter", "k")])
    t.near("threshold from the keyboard", e["threshold"], -26.5, 1e-5)
    t.near("Tab goes to ratio", e["ratio"], 4.5, 1e-5)
    t.ok("audition shortcut", e["monitor"] == "key")
    e = t.preview([click(85, 602), *type_keys("1", ".", "8", "k", "Enter"),
                   click(438, 599), *type_keys("8", "5", "Enter"),
                   click(300, 495), click(800, 532), click(678, 580)])
    t.near("low cut in kHz", e["low_cut"], 1800, .001)
    t.near("RMS in percent", e["rms"], 85, .001)
    t.ok("external key button", e["source"] == "external")
    t.ok("3 ms ahead", e["lookahead"] == "ms3")
    t.ok("auto makeup", e["match"])
    e = t.preview([click(480, 233), click(480, 128.5),
                   click(180, 130, "wheel", steps=3), click(540, 28)])
    t.near("threshold on level graph", e["threshold"], -27, .001)
    t.near("cap on reduction graph", e["range"], 6, .001)
    t.near("knee on transfer graph", e["knee"], 10.5, .001)
    t.ok("side only", e["channels"] == "side")
    e = t.preview([click(253, 145, "drag", to_x=253, to_y=157),
                   click(238, 536, "drag", to_x=238, to_y=521)])
    t.near("drag ratio", e["ratio"], 6, .001)
    t.near("drag detector tilt", e["tilt"], 6, .001)
