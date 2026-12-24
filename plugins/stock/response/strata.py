# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Strata's string lengths, pickup nodes, touch, fingering and split rig."""

import cmath
import math

from harness import note
from sound import read_float

RATE = 48000
DIRECT = {"amp": 0, "tone": 100, "split": 100, "pickup": 50, "variation": 0, "frets": 0,
          "output": -8}


def stereo(path):
    rate, channels, samples = read_float(path)
    if channels != 2 or rate != RATE:
        raise ValueError("Expected a stereo render at 48 kHz")
    return samples[::2], samples[1::2]


def listen(t, params=None, keys=None, seconds=1.2):
    r = t.dsp(clean=True, sample_rate=RATE, seconds=seconds, save=True, signals=["notes"],
              patch={"params": params or {}}, notes=keys or [note(28, .7, length=seconds - .1)])
    return stereo(r.sig["path"])


def part(x, start, end):
    return x[round(start * RATE):round(end * RATE)]


def db(x):
    return 20 * math.log10(max(1.e-12, x))


def level(x):
    return db(math.sqrt(sum(a * a for a in x) / len(x)))


def edge(x):
    """Relative brightness from the level of the first difference."""
    return level([b - a for a, b in zip(x, x[1:])]) - level(x)


def window(x):
    return [v * (1 - math.cos(math.tau * i / len(x))) for i, v in enumerate(x)]


def component(x, hz):
    """Level of one sinusoid in a Hann-windowed section by the Goertzel recurrence."""
    c = 2 * math.cos(math.tau * hz / RATE)
    z1 = z2 = 0.0
    for sample in x:
        z1, z2 = sample + c * z1 - z2, z1
    power = z1 * z1 + z2 * z2 - c * z1 * z2
    return db(2 * math.sqrt(max(0, power)) / len(x))


def peak_hz(x, around, reach):
    step = .55 * RATE / len(x)
    count = math.ceil(reach / step) + 1
    grid = [around + i * step for i in range(-count, count + 1)]
    power = [component(x, f) for f in grid]
    i = max(range(1, len(grid) - 1), key=power.__getitem__)
    a, b, c = power[i - 1:i + 2]
    return grid[i] + .5 * step * (c - a) / max(1.e-8, (b - a) + (b - c))


def strings(t):
    for key in (28, 33, 38, 43, 52, 64):
        neck, bridge = listen(t, DIRECT, [note(key, .66, length=1.18)])
        signal = window(part(neck, .32, 1.15))
        nominal = 440 * 2 ** ((key - 69) / 12)
        hz = peak_hz(signal, nominal, 1.2)
        t.near(f"key {key} settled pitch in cents", 1200 * math.log2(hz / nominal), 0, 3)
        if key == 28:
            high = peak_hz(signal, 11 * hz, 7)
            stiffness = ((high / (11 * hz)) ** 2 - 1) / (11 ** 2 - 1)
            t.within("low E stiffness in parts per million", 1.e6 * stiffness, 138, 179)
            other = window(part(bridge, .32, 1.15))
            delta = component(other, 4 * hz) - component(signal, 4 * hz)
            t.over("the fourth partial almost misses the neck magnet, dB", delta, 19)
            t.over("the second favours the neck, dB", component(signal, 2 * hz)
                   - component(other, 2 * hz), 2)
    open_d = window(part(listen(t, DIRECT, [note(38, .64, length=1.15)])[0], .1, .9))
    stopped = window(part(listen(t, {**DIRECT, "home": 10}, [note(38, .64, length=1.15)])[0],
                          .1, .9))
    t.over("stopping D on low E moves the fourth away from the pickup null, dB",
           peak_level(stopped, 294) - peak_level(open_d, 294), 11)


def peak_level(x, around):
    return component(x, peak_hz(x, around, 4))


def attack_pitch(x, at):
    """Pitch of A2 relative to the same string at rest, in cents."""
    radius = round(RATE * 2 / 110)
    indices = range(-radius, radius + 1)
    basis = [cmath.exp(-1j * math.tau * 110 * i / RATE) * (1 + math.cos(math.pi * i / radius))
             for i in indices]

    def phase(time):
        return sum(b * x[round(time * RATE) + i] for b, i in zip(basis, indices))

    def advance(time):
        return phase(time + .006) * phase(time - .006).conjugate()

    extra = cmath.phase(advance(at) * advance(.58).conjugate())
    return 1200 * math.log2(1 + extra / (math.tau * 110 * .012))


def touch(t):
    strikes = [note(33, v, start=i * .6, length=.41)
               for i, v in enumerate((.29, .47, .755, 1.0))]
    line = listen(t, {"variation": 0}, strikes, 2.5)[0]
    sections = [part(line, i * .6 + .02, i * .6 + .21) for i in range(4)]
    t.rising("finger strength raises the level", dict(enumerate(map(level, sections))))
    t.over("pulling harder opens the upper partials, dB", edge(sections[3]) - edge(sections[0]), 6)
    t.within("dynamic range of the driven finger strokes, dB",
             level(sections[3]) - level(sections[0]), 7, 18)
    light, hard = [listen(t, DIRECT, [note(45, v, length=.78)], .85)[0] for v in (.32, 1.0)]
    t.near("a light stroke barely stretches A", attack_pitch(light, .055), 0, 1.5)
    t.within("a full stroke sharpens A at 55 ms, cents", attack_pitch(hard, .055), 4, 11)
    t.within("A settles as tension falls by 125 ms, cents", attack_pitch(hard, .125), .5, 4)

    def stroke(params):
        return listen(t, {"variation": 0, **params}, [note(38, .71, length=1.04)])[0]

    sounds = {kind: edge(part(stroke({"stroke": kind}), .01, .23))
              for kind in ("thumb", "finger", "pick")}
    t.rising("the pad, fingertip and pick in order of brightness", sounds)
    for name, brighter, darker, at, end, bound in (
            ("pluck", 6, 95, .03, .19, 3), ("freshness", 99, 0, .43, .94, 2),
            ("pickup", 100, 0, .06, .34, 8), ("frets", 100, 0, .0, .05, 2)):
        delta = edge(part(stroke({name: brighter}), at, end)) - edge(part(stroke({name: darker}), at, end))
        t.over(f"{name} changes the brightness, dB", delta, bound)
    # The tone circuit should pass the fundamental and reject the high
    # partials, even on a note dominated by its first two harmonics.
    bright, dark = [window(part(stroke({"tone": p}), .07, .4)) for p in (100, 0)]
    t.near("rolling the tone off keeps the fundamental",
           component(bright, 73.4) - component(dark, 73.4), 0, 1.5)
    t.over("tone rejects the 23rd partial of open D, dB",
           peak_level(bright, 1710) - peak_level(dark, 1710), 21)
    x = stroke({"mute": 100})
    t.over("a dead stroke still speaks", level(part(x, 0, .03)), -30)
    t.under("a dead stroke has stopped by a quarter second", level(part(x, .25, .38)), -72)
    t.over("a light palm leaves a pitched sustain", level(part(stroke({"mute": 23}), .25, .38)), -30)
    for release, low, high in ((32, 15, 85), (450, 290, 700)):
        r = t.dsp(clean=True, signals=["notes"], notes=[note(33, .83, length=.22)],
                  patch={"params": {"release": release}}, seconds=.5)
        t.within(f"{release} ms damping after the finger lifts", r.read("release"), low, high)

    repeat = [note(33, .71, i * .9, .26) for i in range(2)]
    for variation in (0, 80):
        y = listen(t, {"variation": variation}, repeat, 1.5)[0]
        difference = [a - b for a, b in zip(part(y, 0, .22), part(y, .9, 1.12))]
        if variation:
            t.over("alternate fingers move the waveform", level(difference), -43)
        else:
            t.under("with variation off the same finger repeats", level(difference), -114)


def hand(t):
    for mode, keys, voices in (("chords", (28, 33, 38, 43), 4), ("chords", (28, 31), 1),
                               ("chords", (59, 64), 2), ("chords", (60, 64), 1),
                               ("chords", (28, 35, 40), 3),
                               ("line", (28, 33, 38, 43), 1)):
        r = t.dsp(clean=True, signals=["notes"], notes=[note(key, .76, length=.48) for key in keys],
                  seconds=.5, patch={"params": {"fingering": mode}})
        t.near(f"{mode} active strings for {keys}", r.read("active"), voices, 0)

    jump = [note(33, .86, 0, .34), note(40, .73, .25, .83)]
    for mode, time, low, high in (("line", 320, 81, 84), ("slide", 320, 65, 71),
                                  ("slide", 52, 81, 84)):
        y = listen(t, {**DIRECT, "home": 5, "fingering": mode, "slide_time": time}, jump)[0]
        t.within(f"{mode} {time} ms halfway through an overlapping fifth",
                 peak_hz(window(part(y, .365, .462)), 72, 20), low, high)
        t.near(f"{mode} {time} ms lands on E", peak_hz(window(part(y, .69, 1.06)), 82, 3), 82.41, .45)
    for key, destination in ((33, 36), (36, 33)):
        run = [note(key, .86, 0, .34), note(destination, .75, .24, .56)]
        connected = listen(t, DIRECT, run, .9)[0]
        expected = 440 * 2 ** ((destination - 69) / 12)
        t.near(f"hammer or pull {key} to {destination}",
               peak_hz(window(part(connected, .32, .75)), expected, 3), expected, .38)
        t.over("no gap while the left hand moves", level(part(connected, .24, .253)), -38)

    # Kill the pitched motion before shifting to hear just the moving hand.
    params = {"fingering": "slide", "mute": 100, "frets": 100, "slide_time": 116,
              "tone": 100, "pickup": 50, "amp": 100, "split": 100, "output": 0, "variation": 0}
    light, hard = [listen(t, params, [note(33, .72, 0, .48), note(42, v, .36, .44)], .91)[1]
                   for v in (.24, .99)]
    scrape = part(hard, .38, .50)
    t.under("the palm damps the note before the shift", level(part(hard, .30, .35)), -83)
    t.over("landing velocity controls pressure on the winding, dB",
           level(scrape) - level(part(light, .38, .50)), 10)
    t.within("bridge level of a hard shift, dBFS", level(scrape), -24, -13)
    t.within("moving contact resonance, Hz", peak_hz(window(scrape), 1150, 340), 910, 1370)
    t.under("the scrape dies away on landing", level(part(hard, .62, .76)), -105)


def landing(t):
    # On G3 the next string is the D, lightly held at the eleventh fret.
    keys = [note(55, .79, length=.92)]
    free = listen(t, DIRECT, keys)[0]
    brushed = listen(t, {**DIRECT, "frets": 60}, keys)[0]
    early = window(part(brushed, .032, .207))
    near = component(early, 138.59)
    t.over("a rest stroke can catch the D string",
           near - component(window(part(free, .032, .207)), 138.59), 12)
    t.under("the played string is much louder", near - component(early, 196), -17)
    t.under("the touched string dies away",
            component(window(part(brushed, .52, .74)), 138.59) - near, -16)
    quiet, struck = [listen(t, {**DIRECT, "frets": amount, "mute": 100},
                             [note(33, .88, length=.55)])[1] for amount in (0, 65)]
    t.over("the short string at the bridge still rings with a flat palm",
           edge(part(struck, .002, .017)) - edge(part(quiet, .002, .017)), 5)


def falls(t):
    # In the twelfth position the finger can return from A2 to the open A.
    params = {**DIRECT, "fingering": "fall", "slide_time": 240, "release": 400}
    keys = [note(45, .77, length=.30)]
    x = listen(t, params, keys, 1.38)[0]
    t.near("hold A2 until lifting the key", peak_hz(window(part(x, .12, .29)), 110, 5), 110, .9)
    t.near("six frets in Slide Time", peak_hz(window(part(x, .47, .61)), 78, 12), 77.78, 3)
    t.near("land back on the open A", peak_hz(window(part(x, .79, .91)), 55, 6), 55, 1.2)
    t.under("damp after landing", level(part(x, 1.24, 1.35)), -94)
    fast = listen(t, {**params, "slide_time": 63}, keys, .94)[0]
    t.near("move faster down the same neck",
           peak_hz(window(part(fast, .44, .57)), 55, 6), 55, 1.2)
    short = listen(t, {**params, "home": 2}, keys, .86)[0]
    t.near("two frets reach the nut of the G string",
           peak_hz(window(part(short, .39, .55)), 98, 9), 98, 1.2)
    pedal = performance(t, {"params": params},
                        [(0, 0x90, 45, 97), (80, 0xB0, 64, 127),
                         (270, 0x80, 45, 0), (650, 0xB0, 64, 0)])
    t.near("pedal keeps the hand in position",
           peak_hz(window(part(pedal, .44, .63)), 110, 5), 110, .9)
    t.near("pedal up starts the fall",
           peak_hz(window(part(pedal, .84, .98)), 78, 12), 77.78, 3)


def rig(t):
    keys = [note(33, .71, length=.55)]
    left, right = listen(t, {"split": 0}, keys, .72)
    t.ok("zero split is mono", left == right)
    neck, bridge = listen(t, DIRECT, keys, .72)
    dry, _ = listen(t, {**DIRECT, "drive": 21}, keys, .72)
    t.ok("drive cannot reach the direct cable", dry == neck)
    mono = listen(t, {**DIRECT, "split": 0}, keys, .72)[0]
    residual = [m - (a + b) / 2 for m, a, b in zip(mono, neck, bridge)]
    t.under("split preserves the direct mono sum, dBFS", level(residual), -128)
    colours = {}
    for amp, drive in ((0, -15), (100, -15), (100, 20)):
        y = listen(t, {"variation": 0, "amp": amp, "drive": drive, "pickup": 100},
                   [note(38, .71, length=.55)], .72)[0]
        colours[amp, drive] = edge(part(y, .07, .40))
    t.rising("cabinet and drive brighten the bridge path", colours)
    t.over("drive brings out the upper harmonics, dB", colours[100, 20] - colours[100, -15], 6)
    r = t.dsp(clean=True, allow=("no sound with the notes",), signals=["notes"], notes=keys,
              seconds=.8, patch={"params": {"output": -42}})
    t.silent("minimum output", r.read("peak"))
    low, high = [listen(t, {"output": setting}, keys, .72)[0] for setting in (-41, -35)]
    t.near("finite settings just above off keep their dB scale", level(high) - level(low), 6, .01)
    moves = [("tone", .1, 0), ("drive", .15, 15), ("amp", .2, 0), ("tone", .22, 100),
             ("pickup", .24, 100), ("output", .27, 6), ("split", .29, 100),
             ("drive", .33, -9), ("amp", .37, 100), ("mute", .4, 100), ("output", .55, -42)]
    r = t.dsp(clean=True, sample_rate=RATE, seconds=1.15, signals=["notes"],
              notes=[note(31, .7, length=.71)],
              automation=[{"param": k, "at_s": s, "value": v} for k, s, v in moves])
    t.under("changing the rig under a note keeps extra steps small",
            r.sig["automation"]["excess_step"], .05)
    for rate in (8000, 22050, 44100, 48000, 96000, 384000):
        r = t.dsp(clean=True, sample_rate=rate, seconds=.82, signals=["silence", "notes"],
                  notes=[note(k, .99, i * .015, .48) for i, k in enumerate((28, 35, 40, 47, 52))],
                  patch={"params": {"stroke": "pick", "fingering": "chords", "frets": 94,
                                    "split": 100, "drive": 10, "output": 6}})
        t.silent(f"{rate} Hz idle", r.read("peak", 0))
        t.within(f"{rate} Hz headroom under voice steals", r.read("peak", 1), -12, -.08)
        t.near(f"{rate} Hz released strings", r.read("active", 1), 0, 0)

    moves = [note(key, 1.0, i * .125, .14) for i, key in enumerate((48, 64, 43, 64, 43, 64))]
    r = t.dsp(clean=True, sample_rate=8000, seconds=1.22, signals=["notes"], notes=moves,
              patch={"params": {"fingering": "slide", "frets": 100, "mute": 100, "slide_time": 25}})
    t.near("rapid shifts at the lowest rate die away", r.read("active"), 0, 0)
    # A short shift high on the G string nearly stops at either end.
    # Keep the resonator stable even when a new shift reverses the first.
    moves = [note(key, .96, i * .053, .061) for i, key in enumerate((63, 64, 63, 61, 63, 64, 62))]
    r = t.dsp(clean=True, sample_rate=8000, seconds=1.38, signals=["notes"], notes=moves,
              patch={"params": {"fingering": "fall", "frets": 100, "slide_time": 138}})
    t.near("slow contact on the G string releases cleanly", r.read("active"), 0, 0)


def performance(t, patch, messages):
    result = t.midi(messages, patch=patch, ppq=480, seconds=1.76, tail_s=.5)
    t.near("no reported latency", result["latency_samples"], 0, 0)
    return stereo(result["path"])[0]


def expression(t):
    y = performance(t, {"params": {**DIRECT, "bend_range": 7, "split": 0, "pickup": 0}},
                    [(0, 0x90, 33, 92), (270, 0xE0, 127, 127), (510, 0xB0, 64, 127),
                     (690, 0xE0, 0, 64), (730, 0x80, 33, 0), (1130, 0xB0, 64, 0)])
    t.near("a full bend raises A a fifth", peak_hz(window(part(y, .37, .68)), 82, 4), 82.41, .5)
    t.near("centred wheel restores A under sustain",
           peak_hz(window(part(y, .86, 1.15)), 55, 4), 55, .35)
    t.over("pedal holds the released note", level(part(y, .86, 1.15)), -39)
    t.under("the damper closes when the pedal lifts", level(part(y, 1.37, 1.59)), -92)
    y = performance(t, {"params": {**DIRECT, "split": 0, "pickup": 0}},
                    [(0, 0x90, 45, 93), (240, 0xA0, 45, 127), (900, 0xA0, 45, 0),
                     (1470, 0x80, 45, 0)])
    pressed = peak_hz(window(part(y, .38, .90)), 110, 3)
    relaxed = peak_hz(window(part(y, 1.03, 1.49)), 110, 3)
    t.near("polyphonic pressure stretches the string, cents",
           1200 * math.log2(pressed / relaxed), 6, 1.5)


def patches(t):
    presets = t.sandbox.exec({"command": "preset.list",
                              "args": {"source": "factory", "plugin": t.plugin}})["presets"]
    names = {item["name"] for item in presets}
    t.ok("factory techniques", {"Two Cabinets", "Backbeat Ghosts", "Five Fret Slide", "Dead String Slide",
                                "Mute on the Wheel", "Open Fifths", "Down the Neck"} <= names)
    steps = [{"command": "plugin.load", "args": {"plugin": t.plugin}, "as": "bass"}]
    for name in ("Two Cabinets", "Mute on the Wheel", "Open Fifths", "Down the Neck"):
        steps.append({"command": "preset.load",
                      "args": {"instance": "${bass.instance}", "name": name, "source": "factory"}})
        steps.append({"command": "patch.get", "args": {"instance": "${bass.instance}"}})
    twin, wheel, fifths, down = [item["patch"] for item in t.sandbox.exec(
        {"batch": {"steps": steps}})["results"][2::2]]
    t.near("the split preset isolates the pickups", twin["params"]["split"], 100, 0)
    t.near("the wheel can close the mute", wheel["routes"]["modwheel>mute"]["amount"]
           + wheel["params"]["mute"], 100, 0)
    y = performance(t, wheel, [(0, 0x90, 33, 102), (317, 0xB0, 1, 127), (1200, 0x80, 33, 0)])
    t.over("wheel patch starts open", level(part(y, .15, .31)), -32)
    t.under("the wheel stops a sounding string", level(part(y, .84, 1.12)), -95)
    t.ok("fifths leave the wheel route behind", not fifths.get("routes"))
    t.ok("fifths select independent strings", fifths["params"]["fingering"] == "chords")
    x, y = [performance(t, down, [(0, 0x90, 45, 105), (187, 0xB0, 1, value), (340, 0x80, 45, 0)])
            for value in (0, 127)]
    t.over("the wheel speeds the exit on Down the Neck",
           level(part(x, .69, .74)) - level(part(y, .69, .74)), 22)


def editor(t):
    edits = t.preview([{"action": "click", "x": 333, "y": 46},
                       {"action": "click", "x": 597, "y": 46},
                       {"action": "drag", "x": 81, "y": 400, "to_x": 81, "to_y": 320},
                       {"action": "click", "x": 748, "y": 160},
                       {"action": "click", "x": 348, "y": 505},
                       {"action": "wheel", "x": 882, "y": 383, "steps": -2}])
    t.ok("both hands select their techniques", edits["stroke"] == "thumb" and edits["fingering"] == "slide")
    t.near("drag palm mute", edits["mute"], 48, .1)
    t.near("pluck position on the thumb rail", edits["pluck"], 12, .1)
    t.within("slide rail follows the selector", edits["slide_time"], 450, 480)
    t.near("wheel output", edits["output"], -4.55, .01)
    edits = t.preview([{"action": "click", "x": 692, "y": 46},
                       {"action": "click", "x": 348, "y": 505}])
    t.ok("Fall unlocks the travel time", edits.get("fingering") == "fall" and
         edits.get("slide_time", 0) > 450, edits)
    edits = t.preview([{"action": "click", "x": 340, "y": 505},
                       {"action": "drag", "x": 123, "y": 228, "to_x": 366, "to_y": 233}])
    t.ok("playing a line leaves the disabled slide time and all parameters alone", not edits)
    edits = t.preview([{"action": "click", "x": 81, "y": 380},
                       {"action": "key", "key": "Up"}, {"action": "key", "key": "Tab"},
                       {"action": "key", "key": "Right", "shift": True},
                       {"action": "key", "key": "Tab", "shift": True},
                       {"action": "key", "key": "Home"}])
    t.ok("keyboard traversal and Home restore the mute", set(edits) == {"frets"})
    t.near("Shift makes a fine adjustment", edits["frets"], 48.3, .005)
    edits = t.preview([{"action": "click", "x": 494, "y": 506},
                       {"action": "drag", "x": 767, "y": 384, "to_x": 767, "to_y": 318},
                       {"action": "wheel", "x": 891, "y": 386, "steps": 2},
                       {"action": "double_click", "x": 891, "y": 386}])
    t.ok("the DI disables drive and double-click restores output", edits == {"amp": 0})


def check(t):
    strings(t)
    touch(t)
    hand(t)
    landing(t)
    falls(t)
    rig(t)
    expression(t)
    patches(t)
