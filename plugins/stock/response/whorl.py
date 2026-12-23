# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Where the air path arrives, what each belt moves and how a second horn sounds."""

import math

from sound import Sound, db, write_pcm


def check(t):
    def run(rate=48000, path=None, seconds=.32, freq=2000, params=None, **args):
        return t.dsp(signals=["file" if path else "sine"], frequency_hz=freq, level_db=-18,
                     sample_rate=rate, seconds=seconds, patch={"params": params or {}},
                     save=True, clean=True, **({"audio_file": path} if path else {}), **args)

    centre = dict(speed="park", beam=0, reflection=0, twin=0, port=0, output=0,
                  horn_arm=0, drum_arm=0, drive=0)
    for rate in (22050, 32000, 44100, 48000, 88200, 96000, 192000, 384000):
        at = round(.03 * rate)
        click = [.0] * (at*2)
        click[at] = .5
        path = write_pcm(t.sandbox.work / f"dry-{rate}.wav", rate, click, [-x for x in click])
        for params in (dict(mix=0, output=0), centre):
            r = run(rate, path, params=params)
            latency = 2 * (math.ceil(.59 * rate / 320) + 2) + math.ceil(.325 * rate / 343) + 4
            t.near(f"Fixed latency at {rate}", r["latency"], latency, 0)
            data = Sound(r)
            for channel, sign in enumerate([1, -1]):
                null = max(abs(x - sign*y) for x, y in zip(data.channel(index=channel), click))
                t.under(f"Stereo null at the axle, {params}, {rate}, {channel}", null, 1e-7)

    # With both mouths facing a single receiver the two halves arrive
    # together, a distance of exactly 24 samples ahead of the centre.
    arm = .1715
    stationary = dict(centre, horn_arm=arm, drum_arm=arm, angle=0, distance=1.,
                      horn_mark=0, drum_mark=0)
    click = [0.] * 9600
    click[2400] = .5
    path = write_pcm(t.sandbox.work / "travel.wav", 48000, click, click)
    for mark, shift in ((0, -24), (180, 24)):
        options = dict(stationary, horn_mark=mark, drum_mark=mark)
        data = Sound(run(path=path, params=options)).channel()
        target = .5 / math.sqrt((1. + math.copysign(arm, shift)) ** 2 + .31 * arm ** 2)
        t.near("Near-field pressure", data[2400+shift], target, .000002)
        t.near("Moving source path length", data.index(max(data)), 2400+shift, 0)
        mixed = Sound(run(path=path, params=dict(options, mix=50))).channel()
        t.near("Centre of the moving path", mixed[2400], .25, .000002)
        t.near("Dry blend", mixed[2400+shift], target * .5, .000002)

    for a in (0, 45, 90, 180):
        params = dict(stationary, angle=a, horn_mark=90, drum_mark=270)
        r = run(params=params)
        projection = 2 * math.sin(a * math.pi / 360) * arm
        gap = (math.sqrt(1 + arm*arm - projection) - math.sqrt(1 + arm*arm + projection))
        t.near("Right microphone hears the horn first", r.read("horn_gap"), 1000*gap/343, .0001)
        t.near("Left microphone hears the drum first", r.read("drum_gap"), -1000*gap/343, .0001)

    for name in ("horn", "drum"):
        audio = Sound(run(freq=917., params=dict(centre, listen=name, split=917.)))
        t.near(name + " at the crossover", audio.tone(917., .1, .31), -18 + db(.5), .001)

    moving = dict(horn_fast=4, drum_fast=7, speed="fast", wear=0, drive=0, reflection=0,
                  horn_arm=.08, distance=.8, angle=75, output=0, listen="horn")
    for twin in (0, 100):
        r = run(params=dict(moving, twin=twin), seconds=1.36)
        data = Sound(r)
        t.near("Clockwise horn", r.read("horn_hz"), 4, 1e-5)
        t.near("Opposite drum", r.read("drum_hz"), -7, 1e-5)
        pulse = data.tone(2004, .18, 1.18)
        if twin:
            t.under("Two mouths cancel the first sideband", pulse, -98)
            t.over("Two pulses per turn", data.tone(2008, .18, 1.18), -48)
        else:
            t.over("One open mouth", pulse, -48)
    for key, h, d in (("counter", 4, -7), ("together", 4, 7), ("reverse", -4, 7),
                      ("both_back", -4, -7)):
        r = run(params=dict(moving, direction=key))
        t.near("Horn direction", r.read("horn_hz"), h, 0)
        t.near("Drum direction", r.read("drum_hz"), d, 0)
    r = run(params=dict(moving, drum_gear="park", horn_gear="slow", horn_slow=.75))
    t.near("Park just the drum", r.read("drum_hz"), 0, 0)
    t.near("Force just the horn into low gear", r.read("horn_hz"), .75, 0)
    ramp = [{"at_s": .45, "param": "speed", "value": "fast"}]
    r = run(params=dict(moving, speed="slow", horn_ramp=300, drum_ramp=5000),
            seconds=1., automation=ramp)
    t.over("Horn has accelerated", r.read("horn_hz"), 3.9)
    t.under("Drum is still catching up", abs(r.read("drum_hz")), 3.8)


def editor(t):
    def click(x, y, **args):
        return dict(action="click", x=x, y=y, **args)

    def drag(x, y, x2, y2, **args):
        return dict(action="drag", x=x, y=y, to_x=x2, to_y=y2, **args)

    def keys(*names):
        return [dict(action="key", key=k) for k in names]

    edits = t.preview([click(337, 28), *keys("Space", "d", "r"), click(253, 455)])
    t.ok("Run both belts forward", edits["speed"] == "fast" and edits["direction"] == "together")
    t.ok("Local clutch holds", edits["horn_gear"] == "park")
    t.ok("Hear drum", edits["listen"] == "drum")
    edits = t.preview([drag(469, 188, 377, 155), drag(713, 242, 827, 279, alt=True)])
    t.near("Spread the microphones from either view", edits["angle"], 0, .001)
    t.near("Move the pair in depth", edits["distance"], .36*(3/.36)**(19/37), .0001)
    t.ok("Alt parks only the selected motor", edits["drum_gear"] == "park" and
         "drum_arm" not in edits and "horn_gear" not in edits)
    t.near("Aim at the right side", edits["drum_mark"], 90, .001)
    edits = t.preview([click(153, 297), *keys("2", "7", ".", "5", "Enter"),
                       click(237, 600), *keys("1", ".", "2", "k", "Enter"),
                       click(1067, 607), *keys("-", "9", ".", "3", "Enter")])
    t.near("Read arm length in centimetres", edits["horn_arm"], .275, 1.e-5)
    t.near("Type a frequency", edits["split"], 1200, 1.e-5)
    t.near("Trim by tenths", edits["output"], -9.3, 1.e-5)
    edits = t.preview([click(1093, 33), *keys("p", "Escape", "p", "b")])
    t.ok("Help leaves the controls untouched until closed", edits["speed"] == "park")
