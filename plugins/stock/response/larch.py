# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Larch, measured through the built plugin (dsp.test, and analyze on what
it saved): the old tuning (Age 100) sounds sharper than the modern one (Age
0), Honky-Tonk's beating grows with the setting, the saloon rings longer
and wider than the dry piano and the parlor, a harder hammer and more Tone
sound brighter, the dampers hold a released note longer at Damper 100 % and
the top register (above F#6) has none, Width 0 % is mono, soft playing
stays clean of Knock, Volume at its minimum is silent, and nothing is wrong
with the sound or the silence after it."""

from harness import note

A3 = [note(57, 0.8, 0, 3.5)]
C4 = [note(60, 0.8, 0, 1.5)]
E5 = [note(76, 0.8, 0, 0.5)]


def check(t):
    # Nothing is wrong with the default signals (a note, then a chord; A4; silence).
    t.dsp(seconds=4, clean=True)

    # The tuning: the modern stretch (Age 0) puts A4's pitch heard within a
    # quarter-tone-and-less of 440 Hz (its partials' stretch lifts it a
    # little above the fundamental's 440); the old tuning's measured stretch
    # and drift (Age 100) lift it at least 2 Hz more.
    pitch = {age: t.dsp(seconds=2, signals=["note", "silence"], patch={"params": {"age": age, "honky_tonk": 0}},
                        clean=True).read("pitch") for age in (0, 100)}
    t.within("A4 at Age 0 (Hz)", pitch[0], 437, 445)
    t.least("A4 at Age 100 above Age 0 (Hz)", pitch[100] - pitch[0], 2)

    # A passage of notes with params, saved for analyze.
    def passage(params, notes, seconds):
        return t.dsp(seconds=seconds, signals=["notes"], save=True, notes=notes, patch={"params": params}, clean=True)

    # Honky-Tonk: the unison strings' beating (the spectrum's change over a
    # held A3) grows from none at 0 % to more at 100 % and more again at 200 %.
    flux = {f"{a} %": r["spectral"]["flux"] for a, r in t.analyze(
        {a: passage({"space": "dry", "honky_tonk": a}, A3, 4) for a in (0, 100, 200)}).items()}
    t.rising("A3's spectral flux at Honky-Tonk", flux)
    t.most("A3's spectral flux at Honky-Tonk 0 % (steady)", flux["0 %"], 0.010)

    # Brightness: a harder hammer and more Tone raise a dry C4's centroid by
    # a third or more.
    settings = [("hammer", 0), ("hammer", 100), ("tone", -6), ("tone", 6)]
    centroid = {s: r["spectral"]["centroid_hz"] for s, r in t.analyze(
        {(p, v): passage({"space": "dry", p: v}, C4, 3) for p, v in settings}).items()}
    t.least("C4's centroid at Hammer 100 % (Hz), a third over 0 %'s", centroid["hammer", 100],
            centroid["hammer", 0] * 4 / 3)
    t.least("C4's centroid at Tone +6 dB (Hz), a third over -6 dB's", centroid["tone", 6], centroid["tone", -6] * 4 / 3)

    # The spaces: the saloon rings on longer after E5's key than the dry
    # piano, and longer and wider (less correlated) than the parlor.
    rooms = {s: passage({"space": s}, E5, 4) for s in ("saloon", "parlor", "dry")}
    after = {s: r.read("release") for s, r in rooms.items()}
    corr = {s: r["stereo"]["correlation"] for s, r in t.analyze(rooms).items()}
    t.over("after E5's key, the saloon against dry (ms)", after["saloon"], after["dry"])
    t.over("after E5's key, the saloon against the parlor (ms)", after["saloon"], after["parlor"])
    t.over("E5's correlation, the parlor against the saloon", corr["parlor"], corr["saloon"])

    # The dampers: D3 rings on at least twice as long at Damper 100 % as at
    # 0 %; above F#6 there are none, so G6 (undamped) rings on at least three
    # times as long as F6 (damped) at Damper 0 %.
    def after_key(key, damper):
        return t.dsp(seconds=6, notes=[note(key, 0.8, 0, 1)], patch={"params": {"space": "dry", "damper": damper}},
                     clean=True).read("release")

    t.least("D3 after its key at Damper 100 % (ms), twice 0 %'s", after_key(50, 100), 2 * after_key(50, 0))
    t.least("G6 (undamped) after its key at Damper 0 % (ms), three times F6's", after_key(91, 0),
            3 * after_key(89, 0))

    # Width: 0 % is mono (correlation 0.99 or more); 100 % is stereo (under
    # 0.95) and 150 % wider still.
    width = {w: r["stereo"]["correlation"] for w, r in t.analyze({w: passage({"width": w}, C4, 3)
                                                                  for w in (0, 100, 150)}).items()}
    t.least("C4's correlation at Width 0 %", width[0], 0.99)
    t.under("C4's correlation at Width 100 %", width[100], 0.95)
    t.under("C4's correlation at Width 150 % against 100 %", width[150], width[100])

    # Knock follows velocity steeper than the strings so soft playing stays
    # clean: at velocity 0.08, Knock 100 % adds under 1 dB to a dry C4's
    # peak over Knock 0 %.
    soft = {k: t.dsp(seconds=1, signals=["notes"], notes=[note(60, 0.08, 0, 0.5)],
                     patch={"params": {"space": "dry", "knock": k}}, clean=True).read("peak") for k in (0, 100)}
    t.most("a soft C4 (velocity 0.08): Knock 100 % over 0 % (dB)", soft[100] - soft[0], 1)

    # Volume at its minimum is off.
    r = t.dsp(seconds=2, notes=[note(62, 1.0, 0, 1)], patch={"params": {"volume": -48}})
    t.silent("a note at Volume's minimum", r.read("peak"))
