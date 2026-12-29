# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Spring reversals, calibration, spectral folding, routing, delay and the pressure plot."""

import math

from sound import Sound, db, rms, tone, write_pcm

RATE = 48000


def residual(y, hz):
    """Remove all harmonics below Nyquist by projection over whole periods."""
    n = len(y)
    power = 2 * math.fsum(v * v for v in y) / n
    for h in range(hz, RATE // 2, hz):
        omega = math.tau * h / RATE
        a = 2 * math.fsum(v * math.cos(omega * i) for i, v in enumerate(y)) / n
        b = 2 * math.fsum(v * math.sin(omega * i) for i, v in enumerate(y)) / n
        power -= a * a + b * b
    return db(math.sqrt(max(0, power)))


def check(t):
    def render(rate=RATE, level=-12, hz=1000, seconds=.4, path=None, allow=(), **params):
        args = dict(audio_file=path) if path else {}
        return t.dsp(signals=["file" if path else "sine"], save=True, sample_rate=rate,
                     frequency_hz=hz, seconds=seconds, level_db=level, clean=True, allow=allow,
                     patch={"params": params}, **args)

    # An untouched bank should pass the input exactly, even with a shelf.
    linear = dict(memory=0, heat=0, recover=0, dc_block=False)
    for rate in (22050, 44100, 48000, 96000, 192000, 384000):
        for choice in ("off", "x2", "x4", "x8"):
            params = dict(tilt=-18, drive=0, oversampling=choice, hardness=95, **linear)
            r = render(rate, level=-21, seconds=.1, **params)
            label = f"{rate} Hz {choice}"
            t.near("Delay " + label, r["latency"], 1, 0)
            dry = Sound(render(rate, level=-21, seconds=.1, listen="dry", **params))
            n = round(.1 * rate)
            t.ok("Linear path " + label, Sound(r).channel()[:n] == dry.channel()[:n])

    # Compute a reference cycle by quadrature. At these frequencies just
    # the first few harmonics of a symmetric bank fit below Nyquist.
    lengths = (.048664, .099199, .181553, .308827, .440780, .614846, .800142, .990117,
               1.181028, 1.435576, 1.745339, 2.713929)
    limits = [.15 * .88 + .85 * r for r in lengths]

    def force(phase):
        v = 2 * math.cos(phase)
        return sum(min(r, max(-r, v)) for r in limits) / 12

    n = 8192
    cycle = [force(math.tau * i / n) for i in range(n)]
    harmonics = {k: 2 * math.fsum(v * math.cos(k * math.tau * i / n)
                                   for i, v in enumerate(cycle)) / n for k in (1, 3, 5)}

    def taper(hz, k):
        if k == 1:
            return 1
        edge = math.cos(math.pi / k)
        x = (math.cos(math.tau * hz / RATE) - edge) / (math.cos(.78 * math.pi / k) - edge)
        u = max(0, min(1, x))
        return u * u * (3 - 2 * u)

    for hz, plain in ((3410, -39.9), (4700, -35.), (6500, -26.5)):
        clamped = [force(math.tau * hz * i / RATE) for i in range(4800)]
        t.near(f"{hz} Hz uncorrected", residual(clamped, hz), plain, .12)
        expected = math.sqrt(.5 * sum((a * taper(hz, k)) ** 2 for k, a in harmonics.items()))
        for mode in ("off", "x2", "x4", "x8"):
            params = dict(drive=18, hardness=15, oversampling=mode, **linear)
            sound = Sound(render(hz=hz, level=db(2) - 18, **params))
            y = [v * 10 ** .9 for v in sound.channel(.2, .3)]
            t.under(f"{hz} Hz non-harmonic energy, {mode}", residual(y, hz), -110)
            t.near(f"{hz} Hz fundamental, {mode}", tone(y, hz, RATE), db(harmonics[1]), .01)
            t.near(f"{hz} Hz retained energy, {mode}", db(rms(y) / expected), 0, .004)

    # Include slower contacts and moving stops. A stationary, memoryless
    # sine alone would exercise only the periodic branch.
    for hz, bound in ((470, -78), (1070, -72), (1900, -57), (3410, -85), (4700, -85), (6500, -85)):
        params = dict(drive=18, hardness=15, **linear)
        if hz >= 3410:
            params.update(memory=65, heat=35)
        sound = Sound(render(hz=hz, level=db(2) - 18, seconds=.9, **params))
        y = [v * 10 ** .9 for v in sound.channel(.6, .7)]
        t.under(f"{hz} Hz spring residual", residual(y, hz), bound)

    # Beat two high notes against one another. All legitimate sum and
    # difference products are multiples of the common pitch. Folded
    # harmonics and modulation at the coefficient update rate are not.
    params = dict(drive=18, hardness=15, memory=65, heat=35, recover=0, dc_block=False)
    for pitch, a, b, bound in ((710, 5, 6, -43), (570, 11, 13, -65), (1070, 9, 10, -60)):
        ratio = (a / b) ** .84
        x = [2 * 10 ** (-.9) * (math.sin(a * w) + ratio * math.sin(b * w + .137)) / (1 + ratio)
             for w in (math.tau * pitch * i / RATE for i in range(43200))]
        path = write_pcm(t.sandbox.work / f"pair-{pitch}.wav", RATE, x, x)
        sound = Sound(render(path=path, seconds=.9, **params))
        y = sound.channel(.6, .7)
        label = f"{a * pitch} and {b * pitch} Hz"
        # Intermodulation can also land at DC with the blocker off.
        offset = math.fsum(y) / len(y)
        t.under("Rest position on " + label, abs(offset), .001)
        ac = [v - offset for v in y]
        t.under("Fold on " + label, residual(ac, pitch) - db(math.sqrt(2) * rms(ac)), bound)
        t.over("Pair level " + label, db(rms(y)), -30)

    # Recover knows the fundamental of a clipped quarter-scale sinusoid.
    for pressure in (0, 12, 24, 31):
        s = Sound(render(hz=100, level=db(.25), drive=pressure, recover=100, heat=0,
                         memory=0, dc_block=False, hardness=24))
        t.near(f"Fundamental at +{pressure} dB", s.tone(100, .16, .36), db(.25), .01)

    # A step past both stops followed by a much smaller constant input.
    # With one common threshold, the displaced rest point is analytic.
    x = [.875] * 4800 + [.0625] * 9600
    step = write_pcm(t.sandbox.work / "step.wav", RATE, x, [-v for v in x])

    def relax(ms, depth):
        return Sound(render(path=step, allow=("a DC offset",), drive=db(2), hardness=100, relax=ms,
                            **{**linear, "memory": depth}))

    for ms in (2, 20, 95):
        s = relax(ms, 70)
        for i in (40, 480, 2400):
            anchor = .88 * .95 * .7 * math.exp(-1000 * (i + 1) / (ms * RATE))
            expected = .0625 - .5 * anchor
            t.near(f"Anchor {ms} ms after {i} frames", s.channel()[4800 + i], expected, 2e-6)
            t.near("Opposite load", s.channel(index=1)[4800 + i], -expected, 2e-6)
    t.near("No displacement", relax(95, 0).channel()[4850], .0625, 1e-8)

    # A single fast contact cannot start a sustained vibration. The
    # first return to rest still follows the physical anchor.
    pulse = [.875] + [0.] * 4799
    path = write_pcm(t.sandbox.work / "pulse.wav", RATE, pulse, pulse)
    s = Sound(render(path=path, seconds=.1, allow=("a DC offset",), drive=db(2),
                     hardness=100, relax=24, **{**linear, "memory": 70}))
    for i in (2, 24, 32, 70, 240, 1100):
        anchor = .88 * .95 * .7 * math.exp(-1000 * i / (24 * RATE))
        t.near("Release after one contact", s.channel()[i], -.5 * anchor, 2e-6)

    a = [((i * 673) % 21017 - 10450) / 32768 for i in range(15900)]
    b = [((i * 301) % 9243 - 4451) / 32768 for i in range(15900)]
    path = write_pcm(t.sandbox.work / "pair.wav", RATE, a, b)
    for mode in ("off", "x4"):
        for place in ("stereo", "mid", "side"):
            params = dict(drive=21, hardness=49, heat=59, memory=73, bias=-5,
                          oversampling=mode, place=place, path=path, tilt=-3)
            dry = [v for pair in zip(a, b) for v in pair]
            wet = Sound(render(**params)).audio[:len(dry)]
            change = Sound(render(listen="change", **params)).audio[:len(dry)]
            label = f"{mode} {place}"
            t.ok("Aligned dry " + label, dry == list(Sound(render(mix=0, **params)).audio[:len(dry)]))
            t.under("Null " + label, max(abs(x - y - z) for x, y, z in zip(wet, dry, change)), 6e-8)
            t.over("Audible change " + label, rms(change), .03)
            if place != "stereo":
                sign = -1 if place == "mid" else 1
                t.near("Orthogonal null " + label,
                       max(abs(x + sign * y) for x, y in zip(change[::2], change[1::2])), 0, 0)

    warm = Sound(render(level=-6, drive=12, heat=95, hardness=60, memory=0, seconds=.8))
    cold = Sound(render(level=-6, drive=12, heat=0, hardness=60, memory=0, seconds=.8))
    t.over("Heat lowers the yield force", cold.level(.4, .8) - warm.level(.4, .8), 5)
    s = Sound(render(hz=200, drive=14, bias=77, hardness=27, seconds=.95))
    t.over("Second harmonic", s.tone(400, .55, .9), -40)
    t.under("Offset after settling", abs(sum(s.channel(.55, .9))) / (.35 * RATE), 1e-6)


def editor(t):
    def keys(*names):
        return [{"action": "key", "key": name} for name in names]

    def click(x, y):
        return {"action": "click", "x": x, "y": y}

    p = t.preview([click(589, 152), *keys("1", "4", ".", "8", "Tab", "9", "3", "Tab", "-",
                                         "5", "5", "Tab", "7", "9", "Tab", "8", ".", "1", "Tab",
                                         "7", "Tab", "-", "3", "Tab", "2", ".", "5", "k", "Tab",
                                         "5", "Tab", "-", "9", "Tab", "4", "1", "Enter", "e")])
    for key, want in zip(("drive", "hardness", "bias", "memory", "relax", "heat", "tilt", "pivot",
                          "recover", "trim", "mix"), (14.8, 93, -55, 79, 8.1, 7, -3, 2500, 5, -9, 41)):
        t.near("Entry " + key, p[key], want, 1e-5)
    t.ok("Hear Change", p["listen"] == "change")
    p = t.preview([{"action": "drag", "x": 170, "y": 301, "to_x": 220, "to_y": 261},
                   click(582, 34), click(420, 561), click(277, 561), *keys("d", "p")])
    t.near("Plot pressure", p["drive"], 9, .001)
    t.near("Plot bias", p["bias"], 28, .001)
    t.ok("Channel and monitor", p["place"] == "side" and p["listen"] == "dry")
    t.ok("Rate and coupling", p["oversampling"] == "x4" and not p["dc_block"])
