# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Tuning, partial stretch, pitch display, independent reference and pass-through."""

import math

from sound import Sound, write_pcm


def tone(hz, seconds=.72, gain=.25):
    return [gain * math.sin(math.tau * hz * i / 48000) for i in range(round(48000 * seconds))]


def check(t):
    def sine(f, rate=48000, params=None, seconds=.74, **kwargs):
        return t.dsp(signals=["sine"], frequency_hz=f, seconds=seconds, sample_rate=rate,
                     patch={"params": params or {}}, **kwargs)

    for rate in (22050, 32000, 44100, 48000, 88200, 96000, 176400, 192000, 384000):
        for k in (12, 23, 40, 69, 108):
            f = 440 * 2 ** ((k - 69) / 12)
            r = sine(f, rate)
            t.near(f"Key {k} at {rate}", r.read("note_in"), k, 0)
            t.near(f"Cents at {f:.3f} Hz and {rate}", r.read("difference"), 0, .045)
            t.near(f"Unity at {f:.3f} Hz and {rate}", r.read("gain"), 0, .0001)
        t.near(f"Zero latency at {rate}", r["latency"], 0, 0)

    r = sine(222.6, seconds=.16)
    t.near("Signed beat rate", r.read("beat"), 2.6, .005)
    t.near("Signed cents", r.read("difference"), 1200 * math.log2(222.6 / 220), .025)
    t.near("Strong clean partial", r.read("confidence"), 100, .05)
    t.near("Tune a string while muted", sine(73.4162, params={"target": "drop_d",
           "monitor": "mute"}).read("note_in"), 38, 0)
    t.near("Select the lowest guitar string", sine(73.4162, params={"target": "guitar"}).read(
        "note_in"), 40, 0)
    t.near("Stretch a fixed octave", sine(880, params={"stretch": 7}).read("difference"), -7, .01)
    r = sine(220, params={"temperament": "custom", "a_offset": 18, "c_offset": -12,
                          "target": "fixed", "key": 60})
    t.near("Subtract the custom A offset", r.read("difference"), -270, .01)
    r = sine(415, params={"concert": 415, "temperament": "pure", "tonic": "a",
                          "target": "fixed", "key": 73})
    t.near("Pure major third", r.read("aim"), 415 * 5 / 4, .001)
    t.near("No false lock under the gate", sine(440, params={"gate": -40},
           level_db=-50).read("note_in"), 0, 0)
    for kind in ("silence", "noise"):
        t.near("No note from " + kind, t.dsp(signals=[kind], seconds=.75).read("note_in"), 0, 0)

    def file(a, b, **params):
        path = write_pcm(t.sandbox.work / f"tone-{t.sandbox.runs}.wav", 48000, a, b)
        return t.dsp(signals=["file"], audio_file=path, save=True, sample_rate=48000,
                     patch={"params": params})

    a, b = tone(110, gain=.16), tone(220, gain=.3)
    r = file(a, b)
    audio = Sound(r)
    t.near("Stronger input", r.read("frequency_in"), 220, .001)
    for index, source in enumerate((a, b)):
        t.ok(f"Exact pass-through on channel {index}", list(audio.channel(index=index)) ==
             [round(x * 32768) / 32768 for x in source])
    t.near("Explicit left", file(a, b, channel="left").read("frequency_in"), 110, .001)
    neg = [-x for x in a]
    t.near("No lock on Mid when opposite", file(a, neg, channel="mid").read("note_in"), 0, 0)
    t.near("Side reads a polarity reversal", file(a, neg, channel="side").read("note_in"), 45, 0)
    silence = [0.] * 9600
    t.near("Lock clears after silence", file(a + silence, b + silence).read("note_in"), 0, 0)

    # No fundamental. The loudest partial is the fourth. The tenth
    # and eleventh lie nearer the next harmonic than their own.
    for first in (27.5, 82.4069, 220):
        for stiffness in (0, 155, 1275):
            components = [tone(first * n * math.sqrt(1 + stiffness * 1e-6 * (n*n - 1)), gain=g)
                          for n, g in enumerate([.07, .19, .12, .09, .06, .04, .03, .02, .01], 3)]
            wire = [sum(frame) for frame in zip(*components)]
            r = file(wire, wire)
            t.near(f"Absent {first} Hz fundamental at {stiffness} ppm",
                   r.read("frequency_in"), first, first * .0001)
            t.near("Measure stiffness", r.read("stiffness"), stiffness, 2)
            t.near("Resolve the high partials", r.read("heard"), len(components), 0)

    r = file(a, b, monitor="mute")
    t.silent("No output when muted", r.read("peak"))
    t.near("Mute leaves input on the dial", r.read("note_in"), 57, 0)
    for mode in ("tone", "blend"):
        r = file(a, b, monitor=mode, level=-17, key=69, concert=442)
        audio = Sound(r)
        t.near("Analysis excludes reference", r.read("note_in"), 57, 0)
        t.near("Calibrated reference", audio.tone(442, .18, .70), -17, .002)
        if mode == "tone":
            t.under("Tone excludes the source", audio.tone(110, .18, .70), -100)
        else:
            t.near("Mix retains the source", audio.tone(110, .18, .70), 20 * math.log10(.16), .005)
    r = sine(330, save=True, automation=[{"at_s": .2, "param": "monitor", "value": "tone"},
                                         {"at_s": .203, "param": "monitor", "value": "mute"}])
    t.silent("Mute after retargeting a moving fader", Sound(r).level(.21, .5))


def editor(t):
    def click(x, y, **opts):
        return dict(action="click", x=x, y=y, **opts)

    def keys(*values):
        return [dict(action="key", key=v) for v in values]

    edits = t.preview([click(243, 33), click(249, 177), click(290, 536), *keys("Right", "m")])
    t.ok("Click an open string, then lock one key higher", edits["target"] == "fixed"
         and edits["key"] == 46)
    t.ok("Mute shortcut", edits["monitor"] == "mute")
    edits = t.preview([click(531, 565), *keys("Left"), click(825, 490),
                       *keys("4", "1", "5", ".", "5", "Enter")])
    t.near("Hit the black key then step down", edits["key"], 62, 0)
    t.near("Enter A4 by number", edits["concert"], 415.5, .001)
    edits = t.preview([click(525, 483), click(484, 412), click(884, 535), click(884, 286),
                       click(300, 414), *keys("-", "9", ".", "1", "Enter")])
    t.ok("Snapshot the temperament", edits["temperament"] == "custom")
    t.near("Copy C in quarter-comma meantone", edits["c_offset"], 10.26471, .0001)
    t.near("Then adjust Eb by hand", edits["eb_offset"], -9.1, .001)
    edits = t.preview([click(873, 35), click(347, 600, shift=True), click(914, 495),
                       *keys("-", "3", "2", "Enter")])
    t.ok("Shift-click retunes the oscillator only", edits["key"] == 45 and "target" not in edits)
    t.near("Reference level", edits["level"], -32, 0)
