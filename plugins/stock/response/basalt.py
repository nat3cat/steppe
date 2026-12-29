# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Cabinet paths, phase, arrival times, grid distortion and alignment controls."""

import math

from sound import Sound, db, tone, write_pcm


def residual(x, hz):
    """Ratio of nonharmonic to total power over a whole number of periods."""
    total = math.fsum(y*y for y in x) * len(x)
    power = math.fsum(x) ** 2
    for f in range(hz, 24000, hz):
        phi = math.tau * f / 48000
        u = math.fsum(y*math.cos(phi*i) for i, y in enumerate(x))
        v = math.fsum(y*math.sin(phi*i) for i, y in enumerate(x))
        power += 2*(u*u + v*v)
    return db(math.sqrt(max(0., 1-power/total)))


def check(t):
    def run(hz=1000, level=-16, rate=48000, seconds=.38, path=None, silent=False, **params):
        return t.dsp(signals=["file" if path else "sine"], save=True, sample_rate=rate,
                     frequency_hz=hz, seconds=seconds, level_db=level, clean=True,
                     allow=("no output with the sine",) if silent else (),
                     patch={"params": params}, **({"audio_file": path} if path else {}))

    same = {"b.mic": "coil", "b.radius": 19, "b.angle": 0, "b.distance": .045}
    for rate in (22050, 44100, 48000, 96000, 192000, 384000):
        for mode in ("off", "x2", "x4", "x8"):
            opts = dict(oversampling=mode, rate=rate, seconds=.1)
            label = f"{rate} {mode}"
            dry = run(**opts, listen="dry", output=-35)
            t.near(label + " latency", dry["latency"], 1, 0)
            line = run(**opts, stage="line", listen="head", output=0)
            t.ok(label + " direct feed and dry agree", Sound(dry).audio == Sound(line).audio)
        null = Sound(run(invert=True, balance=50, silent=True, rate=rate, seconds=.19, **same))
        t.silent(f"Matched mics null at {rate}", null.level(.01, .18))

    pulse = [0.]*12000
    pulse[0] = .25
    impulse = write_pcm(t.sandbox.work / "cone.wav", 48000, pulse, pulse)
    mics = {"a.distance": .018, "b.distance": .7, "b.radius": 19, "b.mic": "coil",
            "b.angle": 0, "stage": "line", "output": 0, "path": impulse, "balance": 50,
            "seconds": .25}

    def hit(**args):
        return Sound(run(**mics, **args))

    split = hit(spread=100)
    reverse = hit(spread=-100)
    a, b = hit(listen="a"), hit(listen="b")
    t.ok("Spread puts one microphone on each side",
         split.channel() == a.channel() and split.channel(index=1) == b.channel())
    t.ok("Reversing spread swaps the sides",
         reverse.channel() == b.channel() and reverse.channel(index=1) == a.channel())
    inverted = hit(invert=True)
    err = max(abs(x-(u-v)*.5) for x, u, v in zip(inverted.channel(), a.channel(), b.channel()))
    t.under("Opposing microphones give the half difference", err, 2.e-8)

    def peak(x):
        return max(range(len(x)), key=lambda k: abs(x[k]))

    free = hit(spread=100, align=False)
    t.within("Unaligned flight in frames", peak(free.channel(index=1))-peak(free.channel()), 76, 99)
    t.under("Aligned flight in frames",
            abs(peak(split.channel(index=1))-peak(split.channel())), 7)
    # Moving the time origin must leave the colour of the distant mic
    # intact. Its fractional interpolation changes with the new origin.
    distant, aligned = free.channel(index=1), split.channel(index=1)
    t.over("Removing common flight brings the far mic forward",
           peak(distant) - peak(aligned), 76)
    for hz in (110, 500, 1400, 3800, 6500):
        def magnitude(audio):
            w = math.tau * hz / 48000
            return db(math.hypot(math.fsum(v * math.cos(w * i) for i, v in enumerate(audio)),
                                 math.fsum(v * math.sin(w * i) for i, v in enumerate(audio))))
        t.near(f"Aligned distant mic at {hz} Hz", magnitude(aligned), magnitude(distant), .12)

    def level(hz, **kwargs):
        return Sound(run(hz, stage="line", listen="a", output=0, **kwargs)).tone(hz, .16, .35)

    t.over("Cap to surround treble change", level(4000, **{"a.radius": 0}) -
           level(4000, **{"a.radius": 94}), 9)
    t.over("Back EMF damps the low resonance",
           level(111, brake=0)-level(111, brake=100), 5)
    t.over("The deeper cabinet reaches lower",
           level(52, cone="deep")-level(52, cone="pocket"), 11)

    # The tenth of a second after settling contains whole cycles at each
    # of these frequencies. Compare only at the same drive and level.
    for hz in (470, 1070, 1900, 3490):
        for os, ceiling in (("off", -76), ("x2", -88), ("x4", -88), ("x8", -88)):
            x = Sound(run(hz, level=-8, drive=19, power=6, stage="stack", bias=23, sag=0,
                          oversampling=os, output=-12)).channel(.2, .3)
            t.under(f"Stack {hz} Hz, {os} inharmonic dB", residual(x, hz), ceiling)
            if hz == 1070:
                t.within(f"Driven level, {os}", tone(x, hz, 48000), -12., -9.)
                t.over(f"Stack still breaks up, {os}", tone(x, 3 * hz, 48000), -24.)

    # A high chord tests the interaction between grids. The difference
    # tone and every other legitimate product lie on the pitch grid.
    for pitch, a, b, floor in ((1310, 3, 4, -18), (1070, 4, 7, -21), (570, 11, 13, -35)):
        ratio = (a / b) ** .84
        x = [10 ** (-.4) * (math.sin(a * w) + ratio * math.sin(b * w + .137)) / (1 + ratio)
             for w in (math.tau * pitch * i / 48000 for i in range(24000))]
        path = write_pcm(t.sandbox.work / f"chord-{pitch}.wav", 48000, x, x)
        sound = Sound(run(path=path, seconds=.5, drive=19, power=6, stage="stack",
                          bias=23, sag=0, output=-12))
        label = f"Stack {a * pitch} and {b * pitch} Hz"
        t.under(label + " fold", residual(sound.channel(.3, .4), pitch), -73)
        t.over(label + " level", sound.level(.3, .4), floor)

    hard = dict(stage="stack", drive=21, power=9, bias=0, output=-12)
    stiff = run(210, sag=0, **hard)
    soft = run(210, sag=100, **hard)
    t.near("Rigid supply", stiff.read("supply"), 100, .002)
    t.under("Voltage under load", soft.read("supply"), 60)
    t.under("Lower rails reduce level",
            Sound(soft).level(.17, .36)-Sound(stiff).level(.17, .36), -3.5)


def editor(t):
    def click(x, y):
        return dict(action="click", x=x, y=y)

    def key(k):
        return dict(action="key", key=k)

    def drag(x, y, u, v, **mods):
        return dict(action="drag", x=x, y=y, to_x=u, to_y=v, **mods)

    m = t.preview([drag(331, 382, 391, 339, ctrl=True), key("Down"), key("Tab"),
                   key("Left"), key("p"), key("l"), key("i"), click(905, 563)])
    t.near("Log distance scale", m.get("a.distance", 0), .045*(.8/.012)**(60/372), 1.e-8)
    t.near("Lock across, then move down", m.get("a.radius", 0), 18, 1.e-7)
    t.near("Tab then left", m.get("b.distance", 0), .139, 1.e-7)
    t.ok("Polarity, flight and equal mix", m.get("align") is False and
         m.get("invert") is True and m.get("balance") == 50, str(m))
    actions = [drag(381, 382, 364, 355), key("b"), key("Left"), key("b"),
               click(495, 617), key("4"), key("."), key("3"), key("Enter"),
               click(445, 182), key("-"), key("4"), key("."), key("7"), key("Enter")]
    edit = t.preview(actions)
    t.near("Drag by the body", edit.get("a.angle", 0), 38.154113, .001)
    t.ok("Centimetres and signed gain", edit.get("b.distance") == .043 and
         edit.get("mid") == -4.7 and "listen" not in edit, str(edit))
    silent = t.preview([click(1072, 669), click(491, 386), click(1010, 317), key("p")])
    t.ok("Help and pin change no audio controls", not silent, str(silent))
