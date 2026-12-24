# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""The shared pickup, the contacts at each end, the capacitor and both shafts."""

import math

from harness import note
from sound import Sound, db, rms


def bars(code, bank="a"):
    return {bank + str(i + 1): int(v) for i, v in enumerate(code)}


def check(t):
    direct = dict(harmonic="off", eccentric=0, pickup=0, leakage=0,
                  amount=0, train=0, velocity=0, **bars("008000000"))

    def render(key=69, keys=None, params=None, rate=48000, seconds=.55, **others):
        notes = keys or [note(key, length=seconds - .04)]
        return t.dsp(signals=["notes"], notes=notes, save=True, sample_rate=rate, seconds=seconds,
                     patch={"params": {**direct, **(params or {})}}, **others)

    def play(key=69, keys=None, **changes):
        return Sound(render(key, keys, changes))

    for sr in (22050, 32000, 44100, 48000, 96000, 192000, 384000):
        result = render(rate=sr, clean=True)
        tone = Sound(result)
        expected = 2 * (math.ceil(.59 * sr / 320) + 2) + math.ceil(.325 * sr / 343) + 4
        t.near("Fixed cabinet latency even with dry console", result["latency"], expected, 0)
        t.near("A single wheel at A4", tone.tone(440., .16, .46),
               tone.level(.16, .46) + db(math.sqrt(2)), .0001)
        t.under("Clean pickup", tone.tone(880., .16, .46), -124)
        t.ok("A single centred source", tone.channel() == tone.channel(index=1))

    t.silent("No current with every contact down", render(params=bars("000000000")).read("peak"))
    levels = [play(a3=i).level(.1, .48) for i in range(1, 9)]
    for a, b in zip(levels, levels[1:]):
        t.near("One step is a doubling of power", b-a, db(math.sqrt(2)), .0001)
    for j, step in enumerate((-12, 7, 0, 12, 19, 24, 28, 31, 36)):
        pitch = 440 * 2**(step/12)
        wave = play(**bars("0"*j + "8" + "0"*(8-j)))
        t.near("Each contact draws its own pitch", wave.tone(pitch, .12, .44),
               wave.level(.12, .44) + db(math.sqrt(2)), .06)
    for key, offset, fold in ((0, -24, 24), (23, 0, 35), (114, 0, 114), (127, 48, 103)):
        pitch = 440 * 2**((fold-69)/12)
        tone = play(key, wire3=offset)
        t.over("Out-of-range contact folds by octaves", tone.tone(pitch, .1, .48), -44)
    for p in (392., 432., 443., 490.):
        wave = play(reference=p)
        t.over("A4 turns the whole wheel", wave.tone(p, .1, .47), -31)
    frequencies = [440, 880, 1320]
    for pitch, expected in zip(frequencies, (-27, -44, -65)):
        t.over("Closing the pickup adds partials", play(pickup=100).tone(pitch, .1, .47), expected)

    wires = dict(wire1=0, a1=8)
    coupled = play(**wires)
    t.near("A single loaded pickup shares voltage between unisons",
           coupled.level(.1, .48)-levels[-1], db(2/1.038), .001)
    b = bars("800000000", "b")
    t.ok("Split includes the boundary", play(54, **b, routing="split", split_key=54).audio ==
         play(54, **b, blend=100).audio)
    t.ok("Next key plays A", play(55, **b, routing="split", split_key=54).audio == play(55).audio)
    mix = play(**b, blend=50)
    t.near("Centre keeps the original at half level",
           mix.tone(440, .1, .48) - play().tone(440, .1, .48), db(.5), .0001)
    t.near("Centre brings in the lower partial",
           mix.tone(220, .1, .48) - play(**b, blend=100).tone(220, .1, .48), db(.5), .0001)

    # Keep the original key held when the second strike arrives.
    notes = [note(69, length=.4), note(64, start=.24, length=.19)]
    attack = {**bars("000000000"), "harmonic": "second", "fall": 120}
    lone = play(keys=notes, **attack)
    each = play(keys=notes, relay="each", **attack)
    t.over("First key takes the full charge", lone.level(.01, .03), -41)
    t.near("Forty dB per decay time", lone.level(.13, .15)-lone.level(.01, .03), -40, .4)
    t.under("Legato phrase has no second strike", lone.level(.25, .275), -100)
    t.over("Independent strikes at the same overlap", each.level(.25, .275), -41)
    notes[0]["length_s"] = .075
    t.over("Staccato recharges the relay", play(keys=notes, **attack).level(.25, .275), -41)
    t.under("Only A has percussion", play(40, routing="split", **attack, **bars("000000000", "b"))
            .level(.01, .03), -120)

    click = play(click=100)
    quiet = play(click=0)
    t.over("A hard contact makes a distinct attack", click.level(.001, .0025) -
           quiet.level(.001, .0025), 6)
    t.near("Contact settles", click.level(.09, .43), quiet.level(.09, .43), .0001)
    t.over("The scanner adds moving sidebands",
           play(scanner="v3", pace=8).tone(448, .08, .46), -41)
    wide = play(scanner="c3", stereo=80)
    t.over("Two scanner contacts hear different delays",
           db(rms([l-r for l, r in zip(wide.channel(), wide.channel(index=1))])), -40)
    for speed, hi, lo in (("fast", 6.71, -5.69), ("slow", .772, -.63), ("park", 0., 0.)):
        box = render(params=dict(rotor=speed, amount=100))
        t.near("Horn speed", box.read("treble"), hi, .04)
        t.near("Drum speed", box.read("bass"), lo, .04)
    low = Sound(render(params=dict(swell=40, tone=100)))
    t.near("Swell controls level and tone",
           low.level(.14, .37)-click.level(.14, .37), db(.4/.84), .1)

    messages = [(0, 0x90, 69, 100), (300, 0xb0, 1, 127), (700, 0xb0, 1, 0), (1040, 0x80, 69, 0)]
    for target, amount in [("blend", 100), ("swell", -84)]:
        patch = {"params": {**direct, **bars("800000000", "b")},
                 "routes": {"modwheel>" + target: {"amount": amount}}}
        w = Sound(t.midi(messages, patch=patch, seconds=1.06, tail_s=.05))
        t.over(target + " starts on A", w.tone(440, .13, .28), -34)
        t.under(target + " fades A out", w.tone(440, .48, .67), -100)
        t.near(target + " returns to A", w.tone(440, .84, 1.), w.tone(440, .13, .28), .02)
        if target == "blend":
            t.over("held note crosses to B", w.tone(220, .48, .67), -34)
        else:
            t.under("expression pedal closes both manuals", w.level(.48, .67), -100)
            t.within("the pedal travels between positions", w.level(.301, .305) - w.level(.2, .3),
                     -12., -.5)

    stage = Sound(t.midi(messages, preset="Stage • Bars on the wheel", seconds=1.06, tail_s=.05))
    t.over("wheel registration brings in the fifth",
           stage.tone(659.26, .48, .67) - stage.tone(659.26, .13, .28), 22)


def editor(t):
    def click(x, y, **mods):
        return dict(action="click", x=x, y=y, **mods)

    def key(k, **mods):
        return dict(action="key", key=k, **mods)

    def drag(x, y, to_x, to_y, **mods):
        return dict(action="drag", x=x, y=y, to_x=to_x, to_y=to_y, **mods)

    a = t.preview([click(186, 99)] + [key(k) for k in "123556788"])
    t.ok("Nine digits change a whole registration", a == bars("123556788"), a)
    t.ok("Esc cancels the draft", not t.preview([click(190, 98), key("4"), key("Escape")]))
    b = t.preview([click(584, 99), key("0"), key("1"), key("Enter"), key("b", shift=True)])
    t.ok("Partial entry and solo B", b == {"b1": 0, "b2": 1, "blend": 100.}, b)
    move = t.preview([drag(48, 170, 392, 318, alt=True)])
    initial = {**bars("687400023"), **bars("838000237", "b")}
    t.ok("Sweep interpolates through skipped contacts in both manuals",
         {**initial, **move} == {**bars("012345678"), **bars("012345678", "b")}, move)
    swap = t.preview([click(337, 98, shift=True)])
    t.ok("Swap preserves both registrations",
         {**initial, **swap} == {**bars("838000237"), **bars("687400023", "b")}, swap)
    tune = t.preview([click(949, 32), click(620, 436), key("4"), key("4"), key("2"), key("Enter"),
                      key("w"), click(66, 436), key("-"), key("7"), key("Enter"),
                      key("Space"), key("c")])
    t.ok("Numerical entry in two views and live switches", tune == dict(
        reference=442., wire1=-7, rotor="fast", scanner="c1"), tune)
    split = t.preview([click(576, 603, shift=True)])
    t.ok("Shift-click middle C to split the keyboard",
         split == {"routing": "split", "split_key": 60}, split)
    t.preview([drag(36, 574, 1110, 599), click(1111, 34)], seconds=.12)
