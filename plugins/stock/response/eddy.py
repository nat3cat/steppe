# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Measure each mode at known points of the orbit and during a sweep."""

import math

from sound import Sound, db, write_pcm


def check(t):
    def run(clock=48000, path=None, side=None, quiet=False, hz=1000, seconds=.36, **params):
        return t.dsp(signals=["file" if path else "sine"], sample_rate=clock, seconds=seconds,
                     patch={"params": params}, frequency_hz=hz, level_db=-12, clean=True,
                     allow=("no output with the file", "no output with the sine") if quiet else
                     ("no output with the sine (silent key)",) if side else (),
                     save=True, **({"sidechain_file": side} if side else {}),
                     **({"audio_file": path} if path else {}))

    def file(name, rate, *args):
        return write_pcm(t.sandbox.work / (name + ".wav"), rate, *args)

    for sr in (22050, 44100, 48000, 96000, 192000):
        # The saved render compensates latency. A late impulse leaves room
        # on either side to see a sweep in front of the dry sound as well.
        mark = int(sr * .06)
        p = [0.] * (sr // 5)
        p[mark] = .5
        click = file("impulse-%d" % sr, sr, p, p)
        for offset in (-.002, 0, .002):
            stationary = dict(mode="flange", grid="park", offset=offset * 1000, span=0,
                              through=True, invert=True)
            result = run(sr, click, mix=50, quiet=offset == 0, **stationary)
            data = Sound(result)
            t.near("Through latency", result["latency"], round(.008 * sr), 0)
            if not offset:
                t.silent("sample-exact cancellation at the crossing", data.level(0, .17))
            else:
                expected = mark + round(offset * sr)
                y = data.channel()
                at = min(range(len(y)), key=y.__getitem__)
                t.near("negative wet impulse", at, expected, 0)
                t.near("unmoved dry impulse", y[mark], .25, 1e-7)
        # A first-order pair contributes exactly pi radians at its tuning frequency.
        fixed = dict(grid="park", mode="phase", notches=1, centre=1000, sweep=0)
        t.under("one pair nulls at Centre", Sound(run(sr, **fixed)).tone(1000, .14, .34), -115)
        t.near("all-pass magnitude", Sound(run(sr, mix=100, hz=2170, **fixed)).tone(2170, .12, .32),
               -12, .0003)

    impulse = [0.] * 12000
    impulse[1000] = .5
    steps = file("left", 48000, impulse, [0.] * 12000)
    for power, height in ((True, .5 / math.sqrt(2)), (False, .25)):
        blend = Sound(run(path=steps, grid="park", voices=1, time=10, depth=0, power=power))
        samples = blend.channel()
        t.near("dry coefficient", samples[1000], height, 1e-7)
        t.near("wet coefficient", samples[1480], height, 1e-7)
    motion = run(path=steps, grid="park", voices=1, depth=0, time=10, mix=100, feedback=50,
                 twist=90, shade=22000)
    echoes = Sound(motion)
    t.near("zero latency without Through", motion["latency"], 0, 0)
    for i, (left, right) in enumerate(((.5, 0), (0, .25), (-.125, 0), (0, -.0625), (.03125, 0))):
        for c, sample in enumerate((left, right)):
            at = 1000 + 480 * (i + 1)
            t.near("quarter turn per repeat", echoes.channel(index=c)[at], sample, 1e-7)

    for hz in (220, 3000, 7500):
        fractional = run(grid="park", voices=1, depth=0, time=1000 * 400.5 / 48000, mix=100, hz=hz)
        t.near("half-frame moving reader at %d Hz" % hz,
               Sound(fractional).tone(hz, .12, .32), -12, .008)

    def gains(**params):
        stationary = dict(mode="pulse", amount=100, grid="park", mix=100)
        data = Sound(run(**stationary, **params))
        return [data.tone(1000, .11, .31, c) for c in range(2)]

    for angle, pair in ((0, (.5, 1)), (90, (1, .5)), (180, (.5, 0)), (270, (0, .5))):
        for i, level in enumerate(gains(start=angle)):
            if pair[i] == 0:
                t.silent("stationary minimum", level)
            else:
                t.near("quadrature", level, -12 + db(pair[i]), .0002)
    same = gains(start=0, spread=0)
    t.near("both channels follow Left", same[0], same[1], 1e-7)
    pan = gains(action="pan", **{"knot1.left": -100, "knot1.right": 100})
    t.near("hard left keeps both channels' power", pan[0], -12 + db(math.sqrt(2)), .0003)
    t.silent("hard left leaves no right", pan[1])
    motion = Sound(run(mode="pulse", rate=5, amount=100, drift=0, mix=100, seconds=1.1))
    t.near("tremolo carrier", motion.tone(1000, .01, 1.01), -12 + db(.5), .0003)
    t.near("tremolo sidebands at Rate", motion.tone(1005, .01, 1.01), -12 + db(.25), .023)

    key = file("side", 48000, [0.] * 4800 + [.8] * 4800 + [0.] * 9600)
    follower = dict(mode="pulse", grid="park", source="key", push=109, start=270, spread=0,
                    release=30, amount=100, mix=100)
    result = run(side=key, **follower)
    t.ok("silent sidechain leaves the gain at zero", "no output with the sine (silent key)" in result["problems"])
    keyed = Sound(result)
    t.silent("parked before the key", keyed.level(.03, .095))
    t.over("sidechain lifts the parked path", keyed.level(.14, .19), -23)
    t.under("back at rest", keyed.level(.32, .35), -115)


def editor(t):
    def click(x, y, **flags):
        return dict(action="click", x=x, y=y, **flags)

    def key(name):
        return dict(action="key", key=name)

    def drag(x, y, u, v, **flags):
        return dict(action="drag", x=x, y=y, to_x=u, to_y=v, **flags)

    loop = t.preview([drag(108, 230, 340, 417)])
    # A straight stroke closes back down its length. Each of the two
    # ends takes one knot. Intervening knots occur in reflected pairs.
    t.near("first point X", loop.get("knot1.left", 0), -13500 / 177, 1.e-6)
    t.near("last point Y", loop.get("knot7.right", 0), -11700 / 177, 1.e-6)
    for i in range(1, 6):
        for coord in ("left", "right"):
            t.near("same spot on the return journey", loop.get("knot%d.%s" % (i + 1, coord), 555),
                   loop.get("knot%d.%s" % (13 - i, coord), 777), 1e-7)
    values = t.preview([drag(243, 123, 199, 190, shift=True), key("Tab"), key("Left"), key("Down")])
    t.near("lock one coordinate", values.get("knot1.right", 0), 100 - 6700 / 177, .00001)
    t.ok("tab then nudge", "knot1.left" not in values and values.get("knot2.left") == 47.5
         and values.get("knot2.right") == 84.1, str(values))
    lane = t.preview([drag(531, 134, 784, 88)])
    for i in range(7):
        t.near("draw over intervening knots", lane.get("knot%d.left" % (i + 1), 101),
               -100 + 200 * i / 6, 1e-6)
    t.ok("no movement in the other lane", all("right" not in k for k in lane), str(lane))

    backward = t.preview([drag(784, 151, 531, 197, ctrl=True)])
    for i in range(7):
        target = -100 + 200 * i / 6
        t.near("reverse line on Left", backward.get("knot%d.left" % (i + 1), 101), target, 1e-6)
        t.near("reverse line on Right", backward.get("knot%d.right" % (i + 1), 0 if i == 3 else 101),
               target, 1e-6)
    parked = t.preview([drag(731, 175, 843, 166, alt=True, shift=True)])
    t.ok("park and scrub by knot", parked == {"grid": "park", "start": 210}, str(parked))
    edits = t.preview([click(544, 251), key("Down"), key("Right"), key("Enter"),
                       click(417, 44), click(553, 423), key("-"), key("4"), key("."),
                       key("7"), key("Enter"), click(847, 38), key("i")])
    t.ok("set a negative delay with the keyboard", edits == {
        "grid": "n2", "mode": "flange", "offset": -4.7, "through": True, "invert": True}, str(edits))
    phase = t.preview([click(552, 34), click(545, 412), key("2"), key("k"), key("Enter"),
                       click(658, 429), key("1"), key("Escape")])
    t.ok("commit a value in kHz and cancel the next one",
         phase == {"mode": "phase", "centre": 2000}, str(phase))
    power = t.preview([click(530, 586), click(744, 589)], patch={"params": {"mix": 86}})
    t.ok("centre detent gives an exact half", power.get("mix") == 50, str(power))
    t.ok("linear chorus blend on demand", power.get("power") is False, str(power))
