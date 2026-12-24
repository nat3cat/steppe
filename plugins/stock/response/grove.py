# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""The individual stops, their registration, and the response of the loaded windchest."""

import cmath
import math

from harness import note
from sound import Sound, db, rms


def pitch(sound, expected):
    """Read the phase advance at the written pitch over an exact half second."""
    def angle(start):
        window = sound.channel(start, start + .36)
        turn = 2 * math.pi * expected / sound.rate
        phase = 2 * math.pi / len(window)
        return sum(v * (1 - math.cos(phase * j)) * cmath.exp(1j * turn * j)
                   for j, v in enumerate(window))

    return cmath.phase(angle(.72) / angle(1.22) * cmath.exp(-1j * math.pi * expected)) / math.pi


def check(t):
    dry = dict(distance=0, width=0, bloom=0, scatter=0, chiff=0, action=0, touch=0)

    def play(key=69, velocity=.8, sr=48000, room=False, **patch):
        params = {} if room else dry.copy()
        params.update(patch)
        result = t.dsp(signals=["notes"], notes=[note(key, velocity, length=1.7)],
                       save=True, seconds=1.8, sample_rate=sr, patch={"params": params}, clean=True)
        return Sound(result)

    for sr in (22050, 44100, 48000, 96000):
        full = play(sr=sr)
        half = play(sr=sr, gedackt=50)
        t.near("full stop in Hz", pitch(full, 440.), 0., .003)
        t.near("part-drawn stop in Hz", pitch(half, 440.), 0., .003)
        t.near("half-drawn level", half.level(.75, 1.5) - full.level(.75, 1.5), -6.02, .02)
        t.ok("no stereo difference with width at zero", full.channel() == full.channel(index=1))

    t.ok("mechanical action with touch off", play(63, .25).audio == play(63, .99).audio)
    t.least("touch can follow velocity", play(63, .9, touch=100).level(.6, 1.5) -
            play(63, .2, touch=100).level(.6, 1.5), 12)
    stopped = play(60)
    t.least("the third harmonic of the stopped pipe exceeds its octave",
            stopped.tone(784.88, .8, 1.5) - stopped.tone(523.25, .8, 1.5), 18)

    c = 440 * 2 ** (-9 / 12)
    for key, a, hz in [(67, "pure_fifths", c * 3/2), (64, "meantone", c * 5/4)]:
        t.near(f"{a} in Hz", pitch(play(key, accord=a), hz), 0., .003)
    for name, multiplier in [("bassoon", .5), ("principal", 1), ("octave", 2),
                             ("nazard", 3), ("fifteenth", 4), ("mixture", 6)]:
        sound = play(60, gedackt=0, **{name: 100})
        t.least("speaking " + name, sound.tone(c * multiplier, .75, 1.5), -60)
    tower = play(48, route="pedal", flute=0, bourdon=0, bombarde=100)
    t.least("an odd partial of the 32-foot tongue",
            tower.tone(c * 1.125, 1., 1.55) - tower.tone(c * 1.10, 1., 1.55), 30)
    t.ok("split sends the boundary key to the pedal",
         play(48, route="split", split=48).audio == play(48, route="pedal").audio)
    t.ok("split sends the next key to the manual",
         play(49, route="split", split=48).audio == play(49).audio)
    low, high = play(36, route="pedal"), play(84)
    t.least("the largest pedal pipes take longer to fill",
            high.level(.05, .12) - high.level(.9, 1.5) -
            low.level(.05, .12) + low.level(.9, 1.5), 7)
    large = play(60, room=True)
    t.least("a diffuse return after key-up", large.level(2.1, 2.3), -74)
    t.most("the unreflected pipe stops", stopped.level(2.1, 2.3), -96)
    t.least("closing the shutters", stopped.level(.9, 1.4) -
            play(60, swell=0).level(.9, 1.4), 13)
    off = t.dsp(signals=["notes"], patch={"params": {"gedackt": 0}})
    t.silent("all stops in", off.read("peak"))
    chord = [note(k, .83, .005*i, .82) for i, k in enumerate([36, 43, 48, 52, 55, 62, 67, 71])]
    tutti = dict(route="split", principal=100, octave=100, bassoon=100, nazard=100, trumpet=100,
                 mixture=100, bombarde=100, choral=100, posaune=100, subbass=100)
    rich = t.dsp(signals=["notes"], notes=chord, seconds=1., patch={"params": tutti}, clean=True)
    t.within("forte chord headroom", rich.read("peak"), -17, -1)

    def sweep(key, amount):
        patch = {"params": dry, "routes": {"modwheel>" + key: {"amount": amount}}}
        return Sound(t.midi([(0, 0x90, 69, 90), (350, 0xb0, 1, 127), (1200, 0x80, 69, 0)],
                            patch=patch, seconds=1.23, tail_s=.1))

    base = sweep("swell", 0)
    closed = sweep("swell", -100)
    t.over("the wheel closes the shutters", base.level(.68, 1.14) - closed.level(.68, 1.14), 13)
    t.near("gain on a held key", sweep("output", -12).level(.68, 1.14) -
           base.level(.68, 1.14), -12, .001)
    sharp = sweep("pitch", 50)
    t.over("half a semitone on the wheel", sharp.tone(452.89, .61, 1.14) -
           sharp.tone(440, .61, 1.14), 40)
    for key in ("bloom", "chiff", "trem"):
        moving = sweep(key, 100)
        t.ok(key + " waits for the wheel", base.channel(0, .35) == moving.channel(0, .35))
        t.over(key + " reaches a speaking pipe",
               db(rms([x-y for x, y in zip(base.channel(.42, 1.1), moving.channel(.42, 1.1))])), -95)

    shutters = Sound(t.midi([(0, 0x90, 69, 90), (520, 0xb0, 1, 127), (1200, 0x80, 69, 0)],
                            preset="Shutters • Open on the wheel", seconds=1.24, tail_s=.1))
    t.over("opening the box in Shutters", shutters.level(.84, 1.17) - shutters.level(.21, .48), 5)


def editor(t):
    def click(x, y, **keys):
        return dict(action="click", x=x, y=y, **keys)

    def key(name, **mods):
        return dict(action="key", key=name, **mods)

    edit = t.preview([click(69, 172), key("p", shift=True), click(315, 43),
                      dict(action="drag", x=375, y=144, to_x=375, to_y=194),
                      click(364, 356), click(557, 352)], seconds=.5)
    t.near("principal by drag", edit["principal"], 55, .001)
    t.near("manual full removes flute", edit["gedackt"], 0, .001)
    t.near("pedal full adds the 32-foot reed", edit["bombarde"], 100, .001)
    t.ok("tuning and split", edit["accord"] == "meantone" and edit["route"] == "split", edit)
    touch = t.preview([click(567, 144, ctrl=True), click(325, 590, alt=True),
                       dict(action="wheel", x=567, y=144, steps=-2)])
    t.near("isolate and trim Nazard", touch["nazard"], 90, .01)
    t.near("isolate silences Gedackt", touch["gedackt"], 0., .001)
    t.near("place split at the white key G3", touch["split"], 55., 0.)
    t.ok("split gesture changes division", touch["route"] == "split")
