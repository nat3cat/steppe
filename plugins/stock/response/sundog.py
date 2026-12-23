# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""The harmonic pair, central oscillator, keyboard behaviour and drawing gestures."""

import math

from harness import note
from sound import Sound, db, read_float, rms, tone


def line(n):
    return {f"rays_{j}": 100 if n == j else 0 for j in range(1, 25)}


def check(t):
    plain = dict(level=0, sub=0, scatter=0, halo=100, attack=.5, decay=10, sustain=100,
                 release=48, vibrato=0, spread=100, detune=0, travel=0, turn=0,
                 mode="open", ensemble=0, space=0, velocity=0, output=-12)

    def play(key=69, rate=48000, notes=None, length=1.35, span=1.5, routes=None,
             silent=False, **settings):
        patch = {"params": {**plain, **settings}}
        if routes is not None:
            patch["routes"] = routes
        events = notes or [note(key, .91, length=length)]
        allow = ("no sound with the notes",) if silent else ()
        return Sound(t.dsp(allow=allow, signals=["notes"], notes=events, seconds=span, sample_rate=rate,
                           patch=patch, save=True, clean=True))

    # A complete period in a steady oscillator must recur at every frame.
    # Test what could fold above Nyquist at the pitch it would reappear.
    for sr in (22050, 44100, 48000, 96000):
        base = play(rate=sr, **line(1))
        t.near("one 440 Hz line", base.tone(440, .1, 1.1), db(.65) - 12, .005)
        t.under("no second harmonic", base.tone(880, .1, 1.1), -120)
        odd = play(rate=sr, interval=2, **line(3))
        t.near("third line of an odd series", odd.tone(2200, .1, 1.1), db(.65) - 12, .005)
        t.under("no carrier in a painted overtone", odd.tone(440, .1, 1.1), -120)
        lost = play(key=93, rate=sr, interval=2.0, silent=True, **line(24))
        t.silent("a line too high to play", lost.level(.1, 1.1))

        hz = 440 * 2 ** (41 / 12)
        high = play(key=110, rate=sr, core="saw", level=100, halo=0)
        t.near("pitch and gain survive an octave table change", high.tone(hz, .1, 1.1),
               db(.64) - 12, .01)
        first_lost = math.ceil(sr * .5 / hz)
        fold = sr - hz * first_lost
        t.under("the missing saw harmonic leaves no reflection", high.tone(fold, .1, 1.1), -100)

    sub = play(halo=0, sub=100)
    t.near("single sub octave", sub.tone(220, .1, 1.1), db(.86) - 12, .005)
    square = play(core="pulse", level=100, duty=50, halo=0)
    thin = play(core="pulse", level=100, duty=25, halo=0)
    t.under("a half-width pulse cancels the octave", square.tone(880, .1, 1.1), -110)
    t.over("a quarter-width pulse has an octave", thin.tone(880, .1, 1.1), -27)
    inharmonic = play(stiff=50, **line(9))
    shifted = 440 * 9 * math.sqrt(1 + .017 * .5 ** 3 * 80)
    t.over("stretch is progressive", inharmonic.tone(shifted, .2, .9), -16)
    t.under("no copy at the old pitch", inharmonic.tone(3960, .2, .9), -110)

    spread = play(detune=36, **line(1))
    for side in (0, 1):
        hz = 440 * 2 ** ((side * 2 - 1) * 36 / 1200)
        t.near("two flanks tune in cents", spread.tone(hz, .1, 1.1, side), db(.65) - 12, .005)
        t.under("width separates the flanks", spread.tone(hz, .1, 1.1, 1 - side), -95)
    mono = play(spread=0, detune=36, **line(1))
    t.ok("width at zero gives dual mono", mono.channel() == mono.channel(index=1))

    # Start two copies on line 1. The rising one goes straight to 2,
    # the falling one reflects and follows one step behind it. Both
    # change channel at each end. Eight steps make one return.
    moving = dict(travel=100, reach=4, speed=8, **line(1))
    pair = play(**moving)
    up = ((1, 2), (2, 3), (3, 4), (4,), (), (), (), (1,))
    down = ((), (), (), (4,), (3, 4), (2, 3), (1, 2), (1,))
    for side, path in enumerate((up, down)):
        for k, lines in enumerate(path):
            at = (k + 1) / 8
            for j in range(1, 5):
                label = f"line {j} in lane {side} after {k + 1} steps"
                level = pair.tone(440 * j, at - .02, at + .02, side)
                if j in lines:
                    t.near(label, level, db(.65) - 12, .12)
                else:
                    t.under(label, level, -51)
    error = max(abs(a - b) for a, b in zip(pair.channel(.1, .3), pair.channel(1.1, 1.3)))
    t.under("one second later", error, .000001)
    fixed = play(**moving, sync="sixteenth")
    t.ok("sixteenths at 120 BPM", fixed.audio == pair.audio)
    beyond = play(travel=100, turn=-87, reach=6, **line(7))
    t.ok("the lines above Reach stay put", beyond.audio == play(**line(7)).audio)
    turned = play(**{**moving, "turn": -59})
    t.over("changing the scattering angle changes the path",
           rms([a - b for a, b in zip(pair.audio, turned.audio)]), .04)

    # The second key overlaps the first. Disabled glide must not tune the
    # second note from the first in a chord or across a lifted finger.
    together = [note(60, .88, 0, .99), note(67, .81, .31, .46)]
    detached = [note(60, .88, 0, .28), note(67, .81, .41, .5)]
    for kind, pattern in (("poly", together), ("legato", detached)):
        t.ok(kind + " starts in tune",
             play(play=kind, notes=pattern, glide=0).audio ==
             play(play=kind, notes=pattern, glide=525).audio)
    t.ok("joining keys engages legato travel",
         play(play="legato", notes=together, glide=0).audio !=
         play(play="legato", notes=together, glide=525).audio)

    # Exact note shapes. The level at key-up is one eighth for a cubic rise.
    fast = play(attack=400, bend_a=100, length=.2, release=200, bend_r=0, **line(1))
    slow = play(attack=400, bend_a=-100, length=.2, release=200, bend_r=0, **line(1))
    t.near("early release from complementary curves", fast.level(.21, .34) - slow.level(.21, .34),
           db(7), .01)
    t.silent("release reaches zero at the specified time", slow.level(.401, .51))
    filtered = dict(mode="low_pass", cutoff=600, depth=0, follow=0, touch=0,
                    resonance=0, **line(10))
    closed = play(**filtered)
    opened = play(routes={"shape>cutoff": {"amount": 4}}, hold=100, rise=10, fall=35, **filtered)
    t.over("the second envelope opens the low-pass through a route",
           opened.level(.2, .6) - closed.level(.2, .6), 30)

    # Sustain and pitch bend go through the MIDI reader and factory loader.
    events = [(0, 0x90, 69, 97), (100, 0xb0, 64, 127), (180, 0x80, 69, 0),
              (400, 0xe0, 127, 127), (750, 0xb0, 64, 0)]
    path = t.midi(events, preset="Init - Draw", seconds=1.0)["path"]
    rate, channels, samples = read_float(path)

    def heard(start, end):
        return samples[round(rate * start) * channels:round(rate * end) * channels:channels]

    t.over("the damper holds the voice", tone(heard(.25, .375), 440, rate), -23)
    t.over("pitch bend retunes a pedalled note", tone(heard(.5, .7), 440 * 2 ** (2 / 12), rate), -23)
    t.silent("lifting the pedal releases the key", db(rms(heard(.9, 1.0))))


def editor(t):
    def click(x, y, **kw):
        return dict(action="click", x=x, y=y, **kw)

    def drag(x, y, a, b, **kw):
        return dict(action="drag", x=x, y=y, to_x=a, to_y=b, **kw)

    def type_keys(*names):
        return [dict(action="key", key=k) for k in names]

    straight = t.preview([drag(36.5, 215, 657.5, 91, shift=True)])
    for i in range(24):
        t.near("a single stroke crosses line " + str(i + 1), straight[f"rays_{i + 1}"],
               100 * i / 23, .0001)
    bars = t.preview([click(251, 24), click(65, 153), *type_keys("Up", "Right", "Up")])
    t.near("select and nudge", bars["rays_2"], 55, .001)
    t.near("move the selection", bars["rays_3"], 5, .001)
    undo = t.preview([click(251, 24), click(65, 153), *type_keys("u")])
    t.near("undo restores the whole launch", undo["rays_2"], 0, .001)
    sky = t.preview([click(809.5, 98.5), drag(320, 244, 482, 244),
                     click(720, 227), *type_keys("Down", "Down", "Enter")])
    t.near("height", sky["travel"], 75, .001)
    t.near("bearing", sky["turn"], -50, .001)
    t.ok("clock and upper reflection", sky["sync"] == "quarter" and sky["reach"] == 17)
    numbers = t.preview([click(728, 327), *type_keys("1", ".", "3", "k", "Tab", "6", "9", "Enter"),
                         drag(42, 462, 42, 430), click(894, 284)])
    t.near("typed frequency", numbers["cutoff"], 1300, .001)
    t.near("tab to resonance", numbers["resonance"], 69, .001)
    t.over("bow the first segment", numbers["bend_a"], 55)
    t.ok("filter buttons", numbers["mode"] == "band_pass")
