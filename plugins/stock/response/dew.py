# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Check the radiated sound of the harp, the seven pedals and the playable drawing."""

from harness import note
from sound import Sound, db, rms


def check(t):
    def play(key=69, v=.72, length=1., rate=48000, **params):
        result = t.dsp(signals=["notes"], notes=[note(key, v, length=length)],
                       save=True, sample_rate=rate, seconds=max(length + .05, 1.1),
                       patch={"params": params}, clean=True)
        return Sound(result)

    dry = dict(body=0, sympathy=0, width=0, distance=0, nail=0, output=0)
    for rate in [22050, 44100, 48000, 96000]:
        a = play(rate=rate, **dry)
        level = a.tone(440, .12, .48)
        t.within(f"concert A at {rate}", level, -39, -19)
        t.least("concert pitch above either neighbouring semitone",
                level - max(a.tone(f, .12, .48) for f in (415, 466)), 37)
        t.ok("centre microphone has no side signal", a.channel() == a.channel(index=1))
        overtone = play(rate=rate, harmonic=True, **dry)
        t.least("harmonic touch removes fundamental",
                overtone.tone(880, .06, .24) - overtone.tone(440, .06, .24), 56)
    up = play(69, pedals=True, a="sharp", **dry)
    t.least("A pedal raises A", up.tone(466, .08, .38) - up.tone(440, .08, .38), 36)
    black = [play(70, pedals=mode, a="sharp", **dry).audio for mode in (True, False)]
    t.ok("the A sharp key stays still", black[0] == black[1])
    releases = [play(45, length=.14, damping=mode, **dry).level(.37, .45)
                for mode in ("let_ring", "finger", "palm")]
    t.least("fingertip stops a ringing string", releases[0] - releases[1], 19)
    t.least("palm stops it faster", releases[1] - releases[2], 40)

    low = play(28, .90, 1.9)
    high = play(93, .72, 1.9)
    t.within("wound string survives the first second",
             low.level(1.0, 1.4) - low.level(.02, .08), -12, -1)
    t.most("short treble string dies away", high.level(1.0, 1.4) - high.level(.02, .08), -30)
    # At D7, the board can be heard a full two octaves below the string.
    wood = play(98, .91, body=90, distance=0, nail=0, output=0)
    string = play(98, .91, **dry)
    t.least("the wood has its own pitches",
            wood.tone(553, 0., .05) - string.tone(553, 0., .05), 35)
    t.rising("finger force", {v: play(60, v).level(.015, .16) for v in (.19, .56, .95)})
    t.least("the other strings respond across the bridge",
            db(rms(play(60, length=.05, damping="palm", sympathy=100, distance=0)
                   .channel(.3, .4))), -83)
    course = [28, 29, 31, 33, 35, 36, 38]
    for velocity in (.55, .90):
        gliss = [note(course[i % 7] + (i // 7) * 12, velocity, .013 * i, .17)
                 for i in range(44)]
        gesture = t.dsp(signals=["notes"], notes=gliss, seconds=1., clean=True)
        t.within("glissando peak", gesture.read("peak"), -16, -1)

    def sweep(name, amount):
        patch = {"params": dry, "routes": {"modwheel>" + name: {"amount": amount}}}
        return Sound(t.midi([(0, 0x90, 48, 110), (210, 0xb0, 1, 127), (910, 0x80, 48, 0)],
                            patch=patch, seconds=.93, tail_s=.1))

    still = sweep("body", 0)
    for name in ("sympathy", "body"):
        moved = sweep(name, 100)
        t.ok(name + " starts still", moved.channel(0, .21) == still.channel(0, .21))
        t.over(name + " changes the ringing note",
               db(rms([x-y for x, y in zip(still.channel(.27, .81), moved.channel(.27, .81))])), -86)
    quiet = sweep("output", -18)
    t.near("the wheel takes 18 dB off the tail",
           quiet.level(.47, .81) - still.level(.47, .81), -18, .001)
    t.within("no step in level when the controller moves",
             quiet.level(.211, .217) - still.level(.211, .217), -14, -1)

    def tide(value):
        return Sound(t.midi([(0, 0x90, 48, 110), (160, 0x80, 48, 0), (230, 0xb0, 1, value)],
                            preset="Tide • Resonance on the wheel", seconds=.75, tail_s=.1))

    a, b = tide(0), tide(127)
    t.ok("same pluck in Tide", a.channel(0, .23) == b.channel(0, .23))
    t.over("Tide keeps listening after key-up",
           db(rms([x-y for x, y in zip(a.channel(.27, .61), b.channel(.27, .61))])), -82)


def editor(t):
    def key(name, **mods):
        return dict(action="key", key=name, **mods)

    def click(x, y, **mods):
        return dict(action="click", x=x, y=y, **mods)

    chart = t.preview([click(345, 475), key("5"), key("1", shift=True), key("h"), key("r")],
                      seconds=.3)
    t.ok("click enables chart", chart["pedals"])
    t.ok("left and right feet", [chart[i] for i in "bfd"] == ["flat", "sharp", "flat"], chart)
    t.ok("touch and release", chart["harmonic"] and chart["damping"] == "finger")
    ribbon = t.preview([click(706, 63), click(939, 108), click(939, 485),
                        dict(action="drag", x=39, y=270, to_x=640, to_y=232)])
    t.near("finger by the bridge", ribbon["position"], 6., .01)
    t.near("brightest tilt", ribbon["color"], 8., .01)
    t.near("distant microphones", ribbon["distance"], 100., .01)
