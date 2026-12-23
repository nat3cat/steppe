# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Check the channel matrix, sample alignment, bass fold, metering and matching gesture."""

import cmath
import math

from sound import Sound, db, write_pcm

RATE = 48000


def take(t, name, *channels):
    return write_pcm(t.sandbox.work / (name + ".wav"), RATE, *channels)


def burst(position, polarity=1.0):
    # The same smooth, broad-band pulse at any sub-frame position. The
    # trailing silence is longer than the whole display history.
    def sample(d):
        if abs(d) > 80:
            return 0.0
        x = d * .72 * math.pi
        return polarity * .69 * (math.sin(x) / x if x else 1.0) * math.exp(-.0008 * d * d)

    return [sample(i - 3200 - position) for i in range(15480)]


def check(t):
    def render(file=None, rate=RATE, hz=1000, signal="sine", seconds=.35, **params):
        quiet = params.get("mute", False) or params.get("gain") == -90
        return t.dsp(allow=("no output with the file",) if quiet else (), signals=["file" if file else signal], save=True, seconds=seconds,
                     level_db=-12, sample_rate=rate, frequency_hz=hz, clean=True,
                     patch={"params": params}, **({"audio_file": file} if file else {}))

    a = [((i * 13) % 7919 - 3989) / 32768 for i in range(8300)]
    b = [((i * 301) % 6553 - 3171) / 32768 for i in range(8300)]
    test = take(t, "independent", a, b)

    def matrix(name, fn, **params):
        out = Sound(render(test, **params))
        expected = [v for x, y in zip(a, b) for v in fn(x, y)]
        t.near(name, max(abs(v - w) for v, w in zip(out.audio, expected)), 0, 0)
        t.ok(name + " passes both full channels", len(out.audio) >= len(expected))

    matrix("Exact unity", lambda l, r: (l, r))
    matrix("Exact unity through compensation", lambda l, r: (l, r), precision=True)
    matrix("Channel exchange", lambda l, r: (r, l), swap=True)
    matrix("Independent polarity", lambda l, r: (-l, r), flip_a=True)
    matrix("Mid-side input", lambda m, s: (m + s, m - s), decode=True)
    matrix("Mid-side output", lambda l, r: ((l + r) / 2, (l - r) / 2), listen="ms")
    matrix("Decoded then encoded", lambda l, r: (l, r), decode=True, listen="ms")
    matrix("Mono listen", lambda l, r: ((l + r) / 2,) * 2, listen="mono")
    matrix("Side listen", lambda l, r: ((l - r) / 2,) * 2, listen="side")
    matrix("Listen A", lambda l, r: (l, l), listen="left")
    matrix("Listen B", lambda l, r: (r, r), listen="right")
    matrix("Ignore inactive offset", lambda l, r: (l, r), offset=431)
    matrix("Two hundred percent", lambda l, r: (1.5 * l - .5 * r, 1.5 * r - .5 * l), width=200)
    matrix("Centre", lambda l, r: ((l + r) / 2,) * 2, width=0)
    matrix("Balance left", lambda l, r: (l, .25 * r), balance=-75)
    matrix("Balance right", lambda l, r: (0, r), balance=100)
    matrix("Level off", lambda l, r: (0, 0), gain=-90)
    matrix("Mute", lambda l, r: (0, 0), mute=True)
    for trim in (-21, -3.25, 0, 4.33):
        result = render(gain=trim)
        t.near(f"Gain at {trim} dB", result.read("gain"), trim, .001)
        t.near(f"Level at {trim} dB", result.read("peak_meter"), trim - 12, .001)
    for channel in ("a", "b"):
        result = render(**{f"trim_{channel}": -13.9}, listen="right" if channel == "b" else "left")
        t.near("Trim " + channel, result.read("gain"), -13.9, .001)
    for sign in (True, False):
        t.near("Correlation", render(flip_b=sign).read("correlation"), -1 if sign else 1, 1e-6)

    for rate in (22050, 44100, 48000, 96000, 192000, 384000):
        for skew in (-135, 192, 0):
            r = render(rate=rate, seconds=.12, skew=skew, signal="impulse", precision=skew < 0)
            word = f"{rate} Hz, skew {skew}"
            t.near(word + " latency", r["latency"], 2064 if skew < 0 else 0, 0)
            for ch, pos in enumerate((max(-skew, 0), max(skew, 0))):
                clip = Sound(r).channel(index=ch)
                t.near(f"{word}, input {ch}", db(clip[pos]), -12, .001)
                t.ok(word + " single impulse", sum(x != 0 for x in clip) == 1)

    tick = take(t, "one", burst(0), burst(0))
    for offset in (-2048, -87.37, 0, 2048):
        result = Sound(render(tick, precision=True, offset=offset, skew=1.25))
        for index, skew in enumerate((0, 1.25)):
            out = result.channel(index=index)
            expected = 3200 + offset + skew
            ref = burst(0)
            for hz in (60, 8000, 14500):
                def transform(x, delay):
                    return sum(y * cmath.exp(-1j * math.tau * (i - delay) * hz / RATE)
                               for i, y in enumerate(x) if y)

                z = transform(out, expected) / transform(ref, 3200)
                t.near(f"Precision, {offset + skew} frames at {hz} Hz, dB", db(z), 0, .003)
                t.near("Phase in radians", cmath.phase(z), 0, .0006)

    for hz in (25, 50, 100, 200, 1000):
        r = render(hz=hz, flip_b=True, mono_bass=True, corner=100, seconds=1.2)
        expected = -10 * math.log10(1 + (100 / hz)**4)
        t.near(f"Side at {hz} Hz, dB", Sound(r).tone(hz, .2, 1.1) + 12, expected, .015)
        center = render(hz=hz, mono_bass=True, corner=100)
        t.near("The mid channel keeps full bandwidth", center.read("gain"), 0, .002)
    folded = Sound(render(test, mono_bass=True, width=160, corner=380))
    residual = max(abs(x + y - a0 - b0)
                   for x, y, a0, b0 in zip(folded.channel(), folded.channel(index=1), a, b))
    t.under("Bass fold and width preserve the sum", residual, 2e-8)


def editor(t):
    def click(x, y, **extras):
        return dict(action="click", x=x, y=y, **extras)

    def keys(*names):
        return [dict(action="key", key=k) for k in names]

    match = click(529, 333)
    for i, gap in enumerate((.45, 87.81, -25, -644.225, 2011.0)):
        path = take(t, "close" + str(i), burst(gap), burst(0, -.7))
        params = t.preview([match], audio_file=path)
        t.near("Delay the early microphone", params.get("skew", 0), gap, .018)
        t.ok("Flip the reversed microphone", params.get("flip_b", False))
    for gap in (54.09, -119.67):
        main = take(t, "main", burst(0))
        key = take(t, "ref", burst(gap, -.74))
        params = t.preview([click(159, 94), match], audio_file=main, sidechain_file=key,
                           patch={"params": {"precision": True}})
        t.near("Advance or retard the pair", params["offset"], gap, .02)
        t.ok("Invert both microphone inputs", params["flip_a"] and params["flip_b"])
    for signal in ("sine", "silence"):
        params = t.preview([match], seconds=.4, frequency_hz=800, signal=signal,
                           patch={"params": {"skew": 24}})
        t.ok("No guess from " + signal, params == {})
    keys_in = keys("-", "4", ".", "3", "Enter", "Right")
    typed = t.preview([click(783, 285), *keys_in, *keys("m")])
    t.near("Time entry and arrows", typed["skew"], -3.3, .0001)
    t.ok("M for mono", typed["listen"] == "mono")
    time = t.preview([click(904, 245), click(787, 286), *keys("1", ".", "2", "5", "Enter")])
    t.near("1.25 ms in frames", time["skew"], 60, .001)
    pad = t.preview([dict(action="drag", x=155, y=450, to_x=119, to_y=426)])
    t.near("Field horizontal balance", pad["balance"], -30, 1e-4)
    t.near("Field vertical width", pad["width"], 137.5, 1e-4)
    chart = t.preview([dict(action="drag", x=310, y=247, to_x=345, to_y=247)])
    t.near("B waveform drag", chart["skew"], 64, .001)
