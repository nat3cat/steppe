# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Map edits and their audible consequences, with a separate tone for each layer."""
import math

from harness import note
from sound import Sound, db, write_pcm


def check(t):
    rate = 48000
    # Orthogonal bins free of each other's odd harmonics after PCM16 quantisation.
    tones = (400, 800, 1000)
    sources = [write_pcm(t.sandbox.work / ("layer-%d.wav" % f), rate,
                         [.24 * math.sin(2 * math.pi * i * f / rate) for i in range(rate // 2)])
               for f in tones]

    def play(zones, hits, order="cycle", files=sources, quiet=False, rate=rate):
        params = dict(output=0, scatter=0, order=order)
        properties = {}
        for i, settings in enumerate(zones):
            common = dict(mode="gate", release=1, root=60, low=60, high=72, track=0, level=0,
                          velocity=0, pan=0)
            common.update(settings)
            params.update({"zone%d.%s" % (i + 1, k): v for k, v in common.items()})
            properties["sound%d" % (i + 1)] = files[i]
        return Sound(t.dsp(signals=["notes"], notes=[note(k, v / 127, .1 * j, .08)
                                                      for j, (k, v) in enumerate(hits)],
                           sample_rate=rate, patch=dict(params=params, properties=properties),
                           seconds=len(hits) * .1 + .02, save=True, clean=True,
                           allow=("no sound with the notes",) if quiet else ()))

    def levels(data, j):
        return [data.tone(f, .1 * j + .02, .1 * j + .07) for f in tones]

    def loudest(data, n):
        return [max(range(3), key=levels(data, j).__getitem__) for j in range(n)]

    # At a boundary, fades meet between two discrete MIDI positions.
    for dimension in ("key", "velocity"):
        key = dimension == "key"
        layers = ([dict(low=54, high=65, feather=3), dict(low=66, high=78, feather=3)] if key else
                  [dict(loud=65, blend=3), dict(soft=66, blend=3)])
        data = play(layers, [(v, 75) if key else (66, v) for v in range(62, 70)])
        rows = [levels(data, j) for j in range(8)]
        t.rising("rising " + dimension, {i: row[1] for i, row in enumerate(rows)})
        for lo, hi, _ in rows:
            t.near("constant power at each " + dimension, 10 ** (lo / 10) + 10 ** (hi / 10),
                   .24 ** 2, .000012)
        t.silent("past the lower edge", rows[0][1])
        t.silent("past the upper edge", rows[-1][0])

    hits = [(k, 92) for k in (60, 61, 60, 60, 61, 60, 60, 60)]
    group = [dict(take=1)] * 3
    cycle = play(group, hits)
    t.ok("takes advance separately for each key", loudest(cycle, 8) == [0, 0, 1, 2, 1, 0, 1, 2])
    group[1] = dict(take=1, soft=93)
    t.ok("skip an ineligible take", loudest(play(group, hits), 8) == [0, 0, 2, 0, 2, 2, 0, 2])
    group[1] = dict(take=1)
    seq = loudest(play(group, [(60, 100)] * 20, order="shuffle"), 20)
    t.ok("shuffle visits all recordings without adjacent repeats",
         len(set(seq)) == 3 and all(a != b for a, b in zip(seq, seq[1:])), str(seq))

    single = [(60, 100)]
    for settings, expected in [([dict(), dict(monitor="solo")], 1),
                               ([dict(), dict(monitor="mute")], 0)]:
        energy = levels(play(settings, single), 0)
        t.near("audible pad", energy[expected], db(.24), .001)
        t.silent("excluded pad", energy[1 - expected])
    muted = play([{}, dict(invert=True)], single, files=sources[:1] * 2, quiet=True)
    t.silent("opposite polarities cancel exactly", muted.level(0, .1))
    late = play([dict(offset=20)], single)
    t.silent("alignment delay before the hit", late.level(0, .02))
    t.near("alignment delay retains level", late.tone(400, .02, .07), db(.24), .001)

    for rate in (32000, 44100, 48000, 96000):
        shifted = play([dict(track=50, pitch=6)], [(72, 100)], rate=rate)
        t.near("half tracking and six semitones", shifted.tone(800, .02, .07), db(.24), .004)
        pitched = play([dict(mode="repeat", loop_in=2, loop_out=7, splice=0)],
                       [(72, 100)], rate=rate)
        t.near("short loop through the last key", pitched.tone(400, .02, .07), db(.24), .1)


def editor(t):
    def click(x, y, **flags):
        return dict(action="click", x=x, y=y, **flags)

    def key(name, **flags):
        return dict(action="key", key=name, **flags)

    def drag(x, y, u, v, **flags):
        return dict(action="drag", x=x, y=y, to_x=u, to_y=v, **flags)

    # A dense mono source fills the entire trim display in the pad colour.
    tone = write_pcm(t.sandbox.work / "sustain.wav", 48000,
                     [0.6 * math.sin(math.tau * 440 * i / 48000) for i in range(48000)])
    t.preview([click(80, 303)], patch={"properties": {"sound5": tone}})
    trim = t.preview([drag(933, 47, 947, 47)])
    t.near("Output strip catches at unity from any starting position", trim["output"], 0, .0001)
    trim = t.preview([drag(933, 47, 985, 47, shift=True)])
    t.near("Shift trims a tenth of a throw", trim["output"], -6.4, .0001)
    layers = t.preview([click(82, 410), click(411, 409, shift=True), click(881, 340),
                        *[key(c) for c in "-7.5"], key("Enter"), click(507, 534)])
    t.ok("link three pads and distribute all velocities", layers.get("zone1.loud") == 42 and
         layers.get("zone2.soft") == 43 and layers.get("zone2.loud") == 84 and
         layers.get("zone3.soft") == 85 and all(layers.get("zone%d.pitch" % i) == -7.5
                                                for i in range(1, 4)) and
         "zone4.pitch" not in layers, str(layers))
    takes = t.preview([click(90, 412), click(390, 412, ctrl=True), click(611, 531)])
    t.ok("link nonadjacent takes into a free cycle",
         takes.get("zone1.take") == 1 and takes.get("zone3.take") == 1 and
         "zone2.take" not in takes and takes.get("zone1.root") == 38, str(takes))
    keys = t.preview([click(82, 411), key("Right", shift=True), key("Right", shift=True),
                      click(386, 534)])
    t.ok("consecutive keyboard selection covers from the first to the last key",
         keys == {"zone1.low": 0, "zone3.high": 127}, str(keys))
    sides = t.preview([click(1067, 535), drag(562, 642, 710, 573, alt=True)])
    t.ok("draw a rectangle of keys and velocities", sides.get("zone1.low") == 60 and
         sides.get("zone1.high") == 78 and sides.get("zone1.soft") == 18 and
         sides.get("zone1.loud") == 106, str(sides))
    label = t.preview([click(680, 91), key("Right"), key("Down"), key("Enter"), key("r")])
    t.ok("keyboard label and reverse", label == {"zone1.role": "wood", "zone1.reverse": True},
         str(label))
    frame = t.preview([drag(683.2, 154, 1034.6, 154, shift=True), key("Left")])
    t.near("trim in", frame.get("zone1.begin", 0), 10, .00001)
    t.near("one frame inward", frame.get("zone1.end", 0), 80 - 100 / 45120, .00001)
    loop = t.preview([drag(733.4, 155, 984.4, 173, shift=True, alt=True)])
    t.ok("draw a repeat", loop == {"zone1.mode": "repeat", "zone1.loop_in": 20,
                                   "zone1.loop_out": 70}, str(loop))
    all_pads = t.preview([click(504, 534)])
    t.ok("a single edit can distribute sixteen layers",
         all_pads.get("zone1.loud") == 7 and all_pads.get("zone16.soft") == 120 and
         all_pads.get("zone16.root") == 36, str(all_pads))
