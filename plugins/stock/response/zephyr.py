# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Concert pitch, radiation, the breath envelope and changes of fingering."""

import cmath
import math
import statistics
import struct

from harness import note
from sound import db, read_float, rms


def hz(key):
    return 440 * 2 ** ((key - 69) / 12)


def level(samples):
    return db(rms(samples))


class Sound:
    def __init__(self, path):
        self.rate, channels, self.pcm = read_float(path)
        if channels != 2:
            raise ValueError("Expected a stereo render")

    def window(self, start, end, side=False):
        a, b = 2 * round(start * self.rate), 2 * round(end * self.rate)
        sign = -1 if side else 1
        return [(l + sign * r) / 2 for l, r in zip(self.pcm[a:b:2], self.pcm[a + 1:b:2])]

    def loudness(self, start, end, side=False):
        return level(self.window(start, end, side))

    def mode(self, frequency, start, duration):
        # A Hann-windowed measurement at precisely this frequency. Each
        # observation starts with zero phase, whatever time it begins at.
        samples = self.window(start, start + duration)
        rotation = cmath.exp(-2j * math.pi * frequency / self.rate)
        phase = 1
        step = 2 * math.pi / len(samples)
        value = 0j
        for i, sample in enumerate(samples):
            value += sample * (1 - math.cos(step * i)) * phase
            phase *= rotation
        return value * (2 / len(samples))

    def pitch(self, frequency, start, span=.052, distance=.02):
        # Compare two short windows. A missing first harmonic on a low reed
        # is harmless when this is measured on the strongest mode instead.
        a = self.mode(frequency, start, span)
        b = self.mode(frequency, start + distance, span)
        advance = b * a.conjugate() * cmath.exp(-2j * math.pi * frequency * distance)
        detune = cmath.phase(advance) / (2 * math.pi * frequency * distance)
        return 1200 * math.log2(1 + detune)

    def envelope(self, end, width=.01):
        return [self.loudness(i * width, (i + 1) * width) for i in range(round(end / width))]


def play(t, wind, notes, seconds, params=None, rate=24000, changes=()):
    values = dict(instrument=wind, motion=0, vibrato=0, room=0, air=0, keys=0, release=66)
    values.update(params or {})
    r = t.dsp(patch={"params": values}, sample_rate=rate, notes=notes, signals=["notes"],
              save=True, seconds=seconds, **({"automation": list(changes)} if changes else {}))
    t.ok(f"{wind} clean render at {rate} Hz", not r["problems"], r["problems"])
    return Sound(r.sig["path"])


def profiles(t, wind, keys):
    # Room and movement off so both modes of a register can be compared
    # at concert pitch without the peaks moving through our windows.
    notes = [note(k, .72, i * .7, .55) for i, k in enumerate(keys)]
    sound = play(t, wind, notes, len(keys) * .7)
    modes = {}
    errors = []
    for i, k in enumerate(keys):
        start = .7 * i + .32
        f = hz(k)
        values = [abs(sound.mode(f * n, start, .17)) for n in range(1, 13) if f * n < 10500]
        loudest = values.index(max(values)) + 1
        errors.append(abs(sound.pitch(loudest * f, start, .09)))
        modes[k] = values
    t.under(f"{wind} largest tuning error over the compass, cents", max(errors), 1.5)
    t.over(f"{wind} weakest speaking mode, dBFS", min(db(max(v)) for v in modes.values()), -39)
    return modes


def centroid(key, amplitudes):
    return hz(key) * sum(i * a * a for i, a in enumerate(amplitudes, 1)) / sum(
        a * a for a in amplitudes)


def balance(t):
    flute = profiles(t, "flute", [60, 64, 79, 96])
    piccolo = profiles(t, "piccolo", [74, 79, 96, 108])
    clarinet = profiles(t, "clarinet", [50, 58, 65, 77, 89])
    oboe = profiles(t, "oboe", [58, 65, 70, 77, 89])
    bassoon = profiles(t, "bassoon", [34, 41, 48, 55, 60, 75])
    t.over("low flute speaks into the second mode", db(flute[64][1] / flute[64][0]), -8)
    t.under("first mode takes over in the upper register", db(flute[79][1] / flute[79][0]), -12)
    t.over("piccolo has a stronger third at the very same G5",
           db(piccolo[79][2] / flute[79][2]), 5)
    t.over("closed cylinder prefers odd modes below the break",
           db(clarinet[50][2] / clarinet[50][1]), 18)
    t.over("the clarion register lets the octave through",
           db(clarinet[77][1] / clarinet[65][1]), 18)
    for key in [65, 70, 77]:
        t.within(f"oboe keeps its reed formant at {key}", centroid(key, oboe[key]), 930, 1500)
    t.over("oboe main resonance passes from mode three to two",
           db(oboe[77][1] / oboe[77][2]), 13)
    t.under("bassoon bottom barely radiates its first mode",
            db(bassoon[34][0] / max(bassoon[34])), -24)
    for key in [34, 41, 48, 55, 60]:
        t.within(f"bassoon keeps its low formant at {key}", centroid(key, bassoon[key]), 370, 675)

    # The lower register is briefly audible on the long cone. Above C4
    # the spacing goes from half the playing frequency to a third of it.
    entry = play(t, "bassoon", [note(60, .72, 0, .68), note(72, .72, 1, .68)], 1.8)
    for i, (key, ratio) in enumerate(((60, 1.5), (72, 4 / 3))):
        partner = ratio * hz(key)
        main = abs(entry.mode(2 * hz(key), i + .39, .075))
        near = db(abs(entry.mode(partner, i + .075, .075)) / main)
        far = db(abs(entry.mode(partner, i + .39, .075)) / main)
        t.within(f"bassoon overblows at {key}, dB below the second mode", near, -46, -19)
        t.under(f"lower register dies away at {key}", far, -62)


def breath(t):
    touch = [note(64, v, i * .7, .59) for i, v in enumerate((.25, .60, .97))]
    dynamic = play(t, "flute", touch, 2.1, {"touch": 100})
    flat = play(t, "flute", touch, 2.1, {"touch": 0})
    levels = [dynamic.loudness(.4 + .7 * i, .55 + .7 * i) for i in range(3)]
    t.rising("velocity supplies the air", dict(zip(("soft", "medium", "hard"), levels)))
    t.over("useful velocity range, dB", levels[2] - levels[0], 11)
    t.near("zero Touch leaves the wind controller in charge",
           flat.loudness(.4, .55), flat.loudness(1.8, 1.95), .45)
    sustained = [note(64, .65, 0, 1.65)]
    push = play(t, "flute", sustained, 1.7, {"pressure": 28}, changes=[
        {"at_s": .58, "param": "pressure", "value": 66},
        {"at_s": 1.05, "param": "pressure", "value": 96}])
    t.over("pressure raises the held note, dB", push.loudness(1.4, 1.58) - push.loudness(.36, .54), 10)

    def colour(sound, at):
        return db(abs(sound.mode(2 * hz(64), at, .14) / sound.mode(hz(64), at, .14)))

    t.over("pressure transfers energy into the second mode, dB",
           colour(push, 1.4) - colour(push, .39), 9)
    bright = play(t, "flute", sustained, 1.7, {"focus": 100})
    dark = play(t, "flute", sustained, 1.7, {"focus": 0})
    t.over("a narrower jet changes colour too", colour(bright, .37) - colour(dark, .37), 5)

    def attack(x):
        curve = x.envelope(.5)
        threshold = max(curve) - 6
        return next(i for i, v in enumerate(curve) if v >= threshold) * 10

    phrase = [note(62, .71, length=.55)]
    firm = play(t, "clarinet", phrase, .75, {"tongue": 100, "release": 280})
    soft = play(t, "clarinet", phrase, .75, {"tongue": 0})
    t.over("tonguing shortens the build by milliseconds", attack(soft) - attack(firm), 90)
    t.over("a long release still sounds after 160 ms",
           firm.loudness(.71, .76) - soft.loudness(.71, .76), 20)
    noisy = play(t, "clarinet", phrase, .75, {"tongue": 0, "air": 95})
    pads = play(t, "clarinet", phrase, .75, {"tongue": 0, "keys": 100})

    def difference(x, at):
        return level([a - b for a, b in zip(soft.window(at, at + .025), x.window(at, at + .025))])

    t.over("turbulence persists", difference(noisy, .37), -63)
    t.over("key seats under the moving finger", difference(pads, 0), -69)
    t.under("a seated pad makes no continuing click", difference(pads, .38), -100)
    t.over("lifting the finger opens the pad", difference(pads, .55), -78)


def articulations(t):
    lengths = {}
    for wind in ("piccolo", "clarinet", "flute", "oboe", "bassoon"):
        short = play(t, wind, [note(69, .7, length=1)], 1, {"playing": "short"})
        envelope = short.envelope(.95, .005)
        threshold = max(envelope) - 20
        active = [i for i, x in enumerate(envelope) if x > threshold]
        lengths[wind] = (active[-1] - active[0]) * 5
        t.under(f"{wind} lets go while the key is still down", short.loudness(.83, .92), -85)
    t.within("flute stroke, ms", lengths["flute"], 160, 230)
    t.under("piccolo stops sooner", lengths["piccolo"], lengths["flute"] - 20)
    t.within("clarinet stroke, ms", lengths["clarinet"], 140, 210)
    for key in ("oboe", "bassoon"):
        t.within(f"{key} supports a longer stroke, ms", lengths[key], 265, 400)
    long = play(t, "flute", [note(69, .7, length=1)], 1, {"playing": "short", "length": 400})
    t.over("Length moves the automatic cutoff", long.loudness(.27, .32), -40)

    keys = [note(60, .76, 0, 1.12), note(67, .83, .44, .32)]
    poly = play(t, "flute", keys, 1.2)
    slur = play(t, "flute", keys, 1.2, {"playing": "legato", "connection": 9})
    slow = play(t, "flute", keys, 1.2, {"playing": "legato", "connection": 76})

    def root(x, at, length=.10):
        return db(abs(x.mode(hz(60), at, length)))

    t.over("Poly keeps C4 while G4 sounds", root(poly, .58), -33)
    t.under("Legato leaves the old pitch", root(slur, .58), -63)
    t.over("a slur carries air into G4 without a new tongue stroke",
           db(abs(slur.mode(hz(67), .461, .035))), -33)
    t.over("Connection lengthens the overlap",
           root(slow, .459, .034) - root(slur, .459, .034), 11)
    t.over("releasing G4 returns to the held C4", root(slur, .92), -33)

    # Interrupt a slow slur twice before its first wave dies, then trill
    # faster than the chosen overlap. The interrupted note must not click,
    # and each new one must still have enough air to speak.
    run = [note(62, .80, 0, .404), note(63, .80, .4, .037), note(64, .80, .436, .006)]
    run.extend(note(62 + i % 3, .80, .439 + i * .024, .028) for i in range(14))
    fast = play(t, "clarinet", run, .9, {"playing": "legato", "connection": 85}, rate=48000)
    x = fast.window(.437, .442)
    t.under("no hard cut when three waves overlap", max(abs(b - a) for a, b in zip(x, x[1:])), .027)
    t.over("rapid slurs keep their support", fast.loudness(.53, .73) - fast.loudness(.22, .35), -4)


def expression(t):
    def pitch_curve(sound, start, count):
        return [sound.pitch(440, start + .02 * i, .033, .009) for i in range(count)]

    def spread(values):
        return statistics.pstdev(values)

    v = play(t, "flute", [note(69, .71, length=2.3)], 2.3,
             {"vibrato": 87, "delay": 670, "rate": 5.6})
    t.under("Delay keeps the initial tone straight", spread(pitch_curve(v, .18, 9)), .8)
    f = pitch_curve(v, .86, 66)
    t.within("vibrato depth, RMS cents", spread(f), 6.2, 10.2)
    rates = [i / 10 for i in range(30, 85)]
    peaks = [abs(sum(x * cmath.exp(-2j * math.pi * rate * i * .02)
                     for i, x in enumerate(f))) for rate in rates]
    t.near("Rate sets the pulse in Hz", rates[peaks.index(max(peaks))], 5.6, .15)
    line = [note(69, .76, length=1.45)]
    lively = play(t, "flute", line, 1.6, {"motion": 90})
    t.within("Motion supplies small irregular changes without vibrato, cents",
             spread(pitch_curve(lively, .25, 50)), .18, 4)
    tuned = play(t, "flute", line, 1.6, {"tune": 42})
    t.near("Tune moves the playing pitch in cents", tuned.pitch(440, .5), 42, .5)
    quieter = play(t, "flute", line, 1.6, {"tune": 42, "volume": -12})
    t.near("Volume trims the output in dB",
           quieter.loudness(.45, .64) - tuned.loudness(.45, .64), -12, .04)
    wet = play(t, "flute", line, 3.9, {"room": 84})
    t.under("dry centre is mono", tuned.loudness(.4, .56, True), -150)
    t.over("microphone pair has width", wet.loudness(.4, .56, True), -52)
    t.over("room survives the key", wet.loudness(1.73, 1.81), -74)
    t.under("the reflected field dies away", wet.loudness(3.7, 3.85), -129)


def held_note(t, preset, events, stop):
    """Play a held A4 with controller events in tenths of a second."""
    # At 500 PPQ and 120 BPM there are 1000 ticks/s. Use a tempo event and
    # ordinary channel messages so this checks the live routes in a preset.
    track = bytearray([0, 0xff, 0x51, 3, 7, 0xa1, 0x20, 0, 0x90, 69, 90])
    tick = 0
    for step, data in [*events, (stop, [0x80, 69, 0])]:
        delta = (step - tick) * 100
        if delta > 127:
            track.append(128 + (delta >> 7))
        track.append(delta & 127)
        track.extend(data)
        tick = step
    track.extend([0, 0xff, 0x2f, 0])
    midi = t.sandbox.work / "wind.mid"
    midi.write_bytes(b"MThd" + struct.pack(">IHHH", 6, 0, 1, 500) +
                     b"MTrk" + struct.pack(">I", len(track)) + track)
    steps = [{"command": "plugin.load", "args": {"plugin": t.plugin}, "as": "wind"},
             {"command": "preset.load", "args": {"source": "factory",
                                                 "instance": "${wind.instance}", "name": preset}},
             {"command": "render", "args": {"midi_file": str(midi), "tail_s": 1.5}}]
    render = t.sandbox.exec({"batch": {"steps": steps}})["results"][-1]
    return Sound(render["path"])


def controller(t):
    sound = held_note(t, "Wind controller - CC2 breath",
                      [(4, [0xb0, 2, 50]), (10, [0xb0, 2, 118]), (18, [0xb0, 2, 0])], 21)
    t.under("the controller waits for air", sound.loudness(.06, .31), -130)
    quiet = sound.loudness(.7, .94)
    t.within("CC2 starts a held note", quiet, -46, -26)
    t.over("CC2 swells a single fingering", sound.loudness(1.26, 1.64) - quiet, 6)
    t.under("CC2 stops the air before key up", sound.loudness(1.99, 2.09), -43)

    swell = held_note(t, "Orchestral swell - CC11 expression",
                      [(8, [0xb0, 11, 52]), (16, [0xb0, 1, 127]), (24, [0xb0, 1, 0]),
                       (25, [0xa0, 69, 127]), (31, [0xa0, 69, 0]),
                       (32, [0xe0, 127, 127]), (39, [0xe0, 0, 0])], 46)

    def pitch(start):
        return [swell.pitch(440, start + .02 * i, .027, .006) for i in range(20)]

    t.over("CC11 raises pressure", swell.loudness(1.08, 1.51) - swell.loudness(.3, .70), 6)
    t.over("the wheel adds vibrato, RMS cents",
           statistics.pstdev(pitch(1.81)) - statistics.pstdev(pitch(1.07)), 3.5)
    t.over("key pressure adds to the breath",
           swell.loudness(2.7, 3.04) - swell.loudness(1.08, 1.51), 2)
    t.near("wheel bend up, cents", statistics.mean(pitch(3.39)), 200, 4)
    t.near("wheel bend down, cents", statistics.mean(pitch(4.06)), -200, 4)


def check(t):
    quiet = t.dsp(signals=["silence"], seconds=.2)
    t.silent("unplayed instrument", quiet.read("peak"))
    balance(t)
    breath(t)
    articulations(t)
    expression(t)
    controller(t)
    for rate in (22050, 96000):
        notes = [note(34 + i * 2, 1, 0, .42) for i in range(8)]
        r = t.dsp(signals=["notes"], notes=notes, seconds=.42, sample_rate=rate,
                  patch={"params": {"instrument": "bassoon", "air": 91, "pressure": 94,
                                     "focus": 95, "motion": 80, "vibrato": 87}})
        t.ok(f"full section at {rate} Hz", not r["problems"], r["problems"])
        t.within("section headroom, dBFS", r.read("peak"), -22, -.1)
        t.within("Airflow reads the strongest pipe", r.read("airflow"), 55, 100)
        t.over("both output meters register the section",
               min(r.read("peak_l"), r.read("peak_r")), -38)


def editor(t):
    edits = t.preview([{"action": "click", "x": 728, "y": 30},
                       {"action": "click", "x": 205, "y": 266},
                       {"action": "click", "x": 875, "y": 266},
                       {"action": "drag", "x": 80, "y": 360, "to_x": 80, "to_y": 329},
                       {"action": "wheel", "x": 593, "y": 361, "steps": 3},
                       {"action": "drag", "x": 495, "y": 150, "to_x": 615, "to_y": 136},
                       {"action": "drag", "x": 357, "y": 637, "to_x": 615, "to_y": 615}])
    t.ok("bassoon tab", edits.get("instrument") == "bassoon", edits)
    t.ok("legato tab", edits.get("playing") == "legato", edits)
    t.over("connection rail", edits.get("connection", 0), 40)
    t.near("pressure drag", edits.get("pressure", 0), 85, .1)
    t.over("rate wheel", edits.get("rate", 0), 5.1)
    edits = t.preview([{"action": "click", "x": 283, "y": 263},
                       {"action": "click", "x": 548, "y": 263},
                       {"action": "click", "x": 875, "y": 263},
                       {"action": "double_click", "x": 80, "y": 360},
                       {"action": "click", "x": 405, "y": 363},
                       {"action": "key", "key": "End"}], patch={"params": {"pressure": 5}})
    t.over("shorts substitute Length", edits.get("length", 0), 225)
    t.ok("shorts have no release or slur setting", not ({"release", "connection"} & edits.keys()))
    t.near("double-click restores Pressure", edits.get("pressure", 0), 65, .1)
    t.near("keyboard adjusts selected control", edits.get("focus", 0), 100, .1)
