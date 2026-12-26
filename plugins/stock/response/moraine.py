# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Sample identity, wrap timing, pitch purity, cloud playback and destructive edits avoided."""

import math

from harness import note
from sound import Sound, db, rms, write_pcm


def check(t):
    sr = 48000

    def play(path, *, rate=sr, key=60, seconds=.8, notes=None, quiet=False, **params):
        settings = dict(attack=0, release=12, velocity=0, output=0)
        settings.update(params)
        patch = {"properties": {"source": path}, "params": settings}
        events = notes or [note(key, length=seconds - .02)]
        return Sound(t.dsp(signals=["notes"], seconds=seconds, notes=events, sample_rate=rate,
                           patch=patch, save=True, clean=True,
                           allow=("no sound with the notes",) if quiet else ()))

    def sine(n, freq, rate=sr):
        return [round(.32 * 32768 * math.sin(2 * math.pi * i * freq / rate)) / 32768 for i in range(n)]

    def source(name, *data, rate=sr):
        return write_pcm(t.sandbox.work / (name + ".wav"), rate, *data)

    x = sine(sr, 640)
    y = sine(sr, 823)
    clip = source("separate", x, y)
    for kind in ("tape", "stretch"):
        dry = play(clip, engine=kind, begin=5, end=95)
        rev = play(clip, engine=kind, begin=5, end=95, backwards=True)
        for c, signal in enumerate((x, y)):
            t.ok("trim is exact at the root " + kind,
                 list(dry.channel(0, .75, c)) == signal[2400:38400])
            t.ok("the last frame before Out is the first in reverse " + kind,
                 list(rev.channel(0, .75, c)) == signal[45599:9599:-1])

    # Compare every sample in a round trip, including a change of direction.
    # The two endpoints each play once.
    for reverse in (False, True):
        looping = play(clip, loop="return", loop_in=5, loop_out=10, begin=5, end=10, backwards=reverse)
        samples = x[2400:4800]
        if reverse:
            samples.reverse()
        expected = samples + samples[-2:0:-1]
        t.ok("no dwell at either end of a return", all(v == expected[i % len(expected)]
                                                       for i, v in enumerate(looping.channel(0, .68))))

    # A 15 kHz tone pitched up an octave must not be audible at 18 kHz.
    test = source("fold", sine(sr, 15000), sine(sr, 6500))
    high = play(test, key=72)
    t.near("in-band note", high.tone(13000, .02, .42, 1), db(.32), .005)
    t.under("above Nyquist", high.tone(18000, .02, .42), -98)
    t.silent("sample ends before its key is lifted", high.level(.55, .73))

    for rate in (22050, 44100, 48000, 96000):
        for freq in (65.41, 440):
            tone = sine(rate * 2, freq, rate)
            path = source("held-%d-%d" % (freq, rate), tone, [-v for v in tone], rate=rate)
            moved = play(path, rate=rate, engine="stretch", grain=62, speed=61, pitch=7)
            transposed = freq * 2 ** (7 / 12)
            t.near("pitch and amplitude survive changing the clock", moved.tone(transposed, .12, .72),
                   db(.32), .015)
            t.under("stereo stays phase locked", max(abs(a + b) for a, b in
                                                      zip(moved.channel(), moved.channel(index=1))), 1e-8)
            t.under("no imprint of the hop frequency", moved.tone(transposed + 1 / .031, .12, .72), -75)

    # The first attack can fall inside two windows, even across a loop.
    train = [0.] * 48000
    for pos in [0, 12000, 24000, 36000]:
        train[pos] = .5
        train[pos + 1] = -.5
    path = source("hits", train)
    for speed, grain in [(50, 74), (80, 35), (125, 55), (160, 82)]:
        stretched = play(path, seconds=2.5, engine="stretch", speed=speed, grain=grain,
                         loop="repeat", loop_in=0, loop_out=100)
        impulses = [i for i, v in enumerate(stretched.channel(0, 2.35)) if v > .15]
        interval = 1200000 // speed
        t.ok("single hits at the requested times, including downbeats", impulses ==
             list(range(0, round(2.35 * sr), interval)), str(impulses))

    # A held grain lies beyond the normal duration of the file.
    mono = source("mono", x[:sr // 4])
    held = dict(engine="cloud", freeze=True, scan=50, width=0, drift=0, spray=0, grain=50)
    static = play(mono, **held)
    t.over("frozen point keeps playing", static.level(.62, .76), -20)
    t.ok("no width means a centre image", static.channel() == static.channel(index=1))
    cloud = play(mono, **{**held, "width": 98, "harmony": "octaves", "grain": 115})
    t.over("octave grains arrive", cloud.tone(1280, .15, .72), -42)
    t.over("cloud spreads across stereo", rms([a - b for a, b in
                                               zip(cloud.channel(), cloud.channel(index=1))]), .04)

    # Free one-shots survive note-off, respond to a new hit in the
    # choke group, and leave the rest of the mapping silent.
    pieces = source("pieces", x[:24000] + y[:24000])
    for kind in ("stretch", "cloud"):
        for reverse in (True, False):
            position = 25 if reverse else 75
            locked = dict(held, engine=kind, scan=position, backwards=reverse)
            reference = play(pieces, **locked)
            sustained = play(pieces, loop="repeat", loop_in=41, loop_out=57, **locked)
            t.ok(f"{kind} holds the selected point beyond the loop (reverse {reverse})",
                 reference.channel() == sustained.channel())
            t.over("hold has not gone silent", sustained.level(.32, .65), -25)

    pads = dict(map="slices", parts=2, once=True, root=36)
    pair = [note(36, length=.04), note(37, start=.19, length=.02)]
    joined = play(pieces, notes=pair, **pads)
    free = play(pieces, notes=pair, choke=False, **pads)
    t.near("shot continues after note-off", joined.tone(640, .06, .16), db(.32), .005)
    t.under("next pad silences the first", joined.tone(640, .24, .44), -92)
    t.near("slices stay at original pitch", joined.tone(823, .24, .44), db(.32), .005)
    t.near("independent pads", free.tone(640, .24, .44), db(.32), .005)
    t.silent("above the last key", play(pieces, key=38, quiet=True, **pads).level(0, .4))
    t.silent("below the first key", play(pieces, key=35, quiet=True, **pads).level(0, .4))


def editor(t):
    def click(x, y, **flags):
        return dict(action="click", x=x, y=y, **flags)

    def key(name):
        return dict(action="key", key=name)

    def drag(x, y, u, v, **flags):
        return dict(action="drag", x=x, y=y, to_x=u, to_y=v, **flags)

    def load(name):
        return {"properties": {"source": "factory:" + name + ".flac"}}

    # Fill both the peak and energy traces for the luminance check.
    tone = write_pcm(t.sandbox.work / "sustain.wav", 48000,
                     [0.6 * math.sin(math.tau * 440 * i / 48000) for i in range(96000)])
    t.preview([], patch={"properties": {"source": tone}})
    # The individual-sample path can also cover the display at one sample per pixel.
    edge = write_pcm(t.sandbox.work / "edge.wav", 48000, [.5, -.5] * 512)
    t.preview([], patch={"properties": {"source": edge}})
    name_reads = [
        {"command": "plugin.load", "args": {"plugin": t.plugin}, "as": "voice"},
        {"command": "plugin.describe", "args": {"instance": "${voice.instance}"}},
        {"command": "patch.merge", "args": {"instance": "${voice.instance}", "patch": {
            "params": {"map": "slices", "root": 126, "parts": 6}}}},
        {"command": "plugin.describe", "args": {"instance": "${voice.instance}"}},
    ]
    reads = t.sandbox.exec({"batch": {"steps": name_reads}})["results"]
    names = [{n["key"]: n["name"] for n in d["note_names"]} for d in reads[1::2]]
    t.ok("track the root and keep the last slice on the keyboard",
         names == [{60: "Root"}, {126: "Slice 1", 127: "Slice 2"}], str(names))

    result = t.preview([click(950, 27), click(244, 333)], patch=load("night-train"))
    t.ok("detected strong and ghost strokes", result.get("parts") == 24)
    t.near("second cut just before the snare", result.get("cuts_2", 0), 12.48, .025)
    split = t.preview([click(950, 27), dict(action="double_click", x=187, y=211, shift=True)])
    t.ok("insert an editable cut", split.get("parts") == 17 and
         abs(split.get("cuts_3", 0) - 100 * 165 / 1060) < .001)
    joined = t.preview([click(950, 27), click(154.5, 178, alt=True)])
    t.ok("remove the selected cut", joined.get("parts") == 15)
    trims = t.preview([drag(128, 128, 870, 151, shift=True), key("Right"), key("z"),
                       dict(action="wheel", steps=20, x=300, y=150), key("Up")])
    t.near("trim to the chosen frame", trims.get("begin", 0), 10, .00001)
    t.near("nudge a single sample", trims.get("end", 0), 80 + 100 / 216000, .000005)
    at = t.preview([dict(action="wheel", steps=20, x=370, y=130),
                    dict(action="wheel", steps=6, x=370, y=130), click(433, 332),
                    *[key(c) for c in "48123"], key("Enter")])
    t.near("frame entry at high zoom", at.get("begin", 0), 100 * 48123 / 216000, .000005)
    loop = t.preview([drag(234, 120, 764, 176, shift=True, alt=True)])
    t.ok("draw a loop", loop == {"loop": "repeat", "loop_in": 20, "loop_out": 70}, str(loop))
    fit = t.preview([click(255, 328), click(349, 331)], patch=load("lakebed"))
    t.ok("detect C3 and choose a new seam", fit.get("root") == 48 and
         abs(fit.get("fine", 100)) < 5 and fit.get("loop") == "repeat" and
         82 < fit.get("loop_out", 0) < 88)
    entry = t.preview([click(678, 376), key("-"), key("1"), key("2"), key("Enter"),
                       click(762, 30), click(190, 460), drag(499, 179, 711, 179)])
    t.ok("negative transpose and frozen cloud", entry.get("pitch") == -12 and
         entry.get("engine") == "cloud" and entry.get("freeze") is True and
         abs(entry.get("scan", 0) - 65) < .003, str(entry))
