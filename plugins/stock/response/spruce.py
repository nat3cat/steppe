# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Spruce, measured through the built plugin (dsp.test, and analyze on what
it saved): a harder strike is louder and brighter, an open lid and a harder
hammer sound brighter, Stretch lifts the treble's tuning, Unison's beating
grows with the setting, the dampers stop a released note sooner at Damper
40 % than at 200 % and the top register (from F6) has none, the concert
hall rings longest and the close room is narrowest, Width 0 % is mono,
Volume at its minimum is silent, and nothing is wrong with the sound or the
silence after it."""

import re

from harness import note

DRY = {"space": "dry"}
A3 = [note(57, 0.8, 0, 3.5)]
E5 = [note(76, 0.8, 0, 0.5)]


def c4(velocity=0.8):
    return [note(60, velocity, 0, 1.5)]


def check(t):
    # Nothing is wrong with the default signals (a note, then a chord; A4;
    # silence), and A4 is in tune.
    r = t.dsp(seconds=4, clean=True)
    t.within("the default signals' A4 (Hz)", r.read("pitch", signal=1), 437, 445)

    # A passage of notes with params, saved for analyze.
    def passage(params, notes, seconds=3):
        return t.dsp(seconds=seconds, signals=["notes"], save=True, notes=notes, patch={"params": params}, clean=True)

    def centroids(passages):
        return {k: r["spectral"]["centroid_hz"] for k, r in t.analyze(passages).items()}

    # The strike: the hardest is 20 dB or more louder than the softest, and
    # brighter by half or more (the felt's corner sweeps up with the strike).
    strike = {v: passage(DRY, c4(v)) for v in (0.06, 1.0)}
    bright = centroids(strike)
    t.least("C4 hardest over softest: peak (dB)", strike[1.0].read("peak") - strike[0.06].read("peak"), 20)
    t.least("C4 hardest: centroid (Hz), half again over the softest's", bright[1.0], bright[0.06] * 3 / 2)

    # The lid and the hammer: open and hard sound brighter than closed and
    # soft, by a fifth or more.
    bright = centroids({(p, v): passage({**DRY, p: v}, c4()) for p in ("lid", "hammer") for v in (0, 100)})
    for p in ("lid", "hammer"):
        t.least(f"C4 at {p.title()} 100 %: centroid (Hz), a fifth over 0 %'s", bright[p, 100], bright[p, 0] * 6 / 5)

    # Stretch: C7 sounds 15 cents or more higher at 150 % than at 0 % (the
    # Railsback stretch lifts the treble), its note read from the analysis.
    heard = {s: r["harmonic"]["note"] for s, r in t.analyze(
        {s: passage({**DRY, "stretch": s, "character": 0}, [note(96, 0.8, 0, 1.5)], 2) for s in (0, 150)}).items()}
    cents = {}
    for s, name in heard.items():
        match = re.fullmatch(r"(C7|B6|C#7)([+-][0-9]+)c", name)
        if t.ok(f"C7 at Stretch {s} % is heard near C7", match is not None, name):
            cents[s] = int(match[2]) + {"B6": -100, "C7": 0, "C#7": 100}[match[1]]
    if len(cents) == 2:
        t.least("C7 at Stretch 150 % over 0 % (cents)", cents[150] - cents[0], 15)

    # Unison: the strings' beating (the spectrum's change over a held A3)
    # grows from 0 % to 100 % and more again at 250 %.
    flux = {f"{u} %": r["spectral"]["flux"] for u, r in t.analyze(
        {u: passage({**DRY, "unison": u, "sympathetic": 0, "duplex": 0}, A3, 4) for u in (0, 100, 250)}).items()}
    t.rising("A3's spectral flux at Unison", flux)

    # The dampers: D3 rings on at least twice as long at Damper 200 % as at
    # 40 %; from F6 up there are none, so F#6 (undamped) rings on at least
    # twice as long as E6 (damped) at Damper 40 %.
    def after_key(key, damper):
        return t.dsp(seconds=6, notes=[note(key, 0.8, 0, 1)], patch={"params": {**DRY, "damper": damper}},
                     clean=True).read("release")

    t.least("D3 after its key at Damper 200 % (ms), twice 40 %'s", after_key(50, 200), 2 * after_key(50, 40))
    t.least("F#6 (undamped) after its key at Damper 40 % (ms), twice E6's", after_key(90, 40), 2 * after_key(88, 40))

    # The spaces: with quick dampers (Damper 40 %) and neither the duplex nor
    # the harp ringing on, the concert hall rings on longer after E5's key
    # than the studio, and the studio longer than the dry piano; the close
    # room is narrower (more correlated) than the hall.
    rooms = {s: passage({"space": s, "damper": 40, "duplex": 0, "sympathetic": 0}, E5, 5)
             for s in ("hall", "studio", "close", "dry")}
    corr = {s: r["stereo"]["correlation"] for s, r in t.analyze(rooms).items()}
    t.rising("after E5's key (ms): dry, the studio, the hall",
             {s: rooms[s].read("release") for s in ("dry", "studio", "hall")})
    t.over("E5's correlation, the close room against the hall", corr["close"], corr["hall"])

    # Width: 0 % is mono (correlation 0.99 or more); 100 % is stereo (under
    # 0.95) and 150 % wider still.
    width = {w: r["stereo"]["correlation"] for w, r in t.analyze(
        {w: passage({"width": w}, c4()) for w in (0, 100, 150)}).items()}
    t.least("C4's correlation at Width 0 %", width[0], 0.99)
    t.under("C4's correlation at Width 100 %", width[100], 0.95)
    t.under("C4's correlation at Width 150 % against 100 %", width[150], width[100])

    # Volume at its minimum is off.
    r = t.dsp(seconds=2, notes=[note(62, 1.0, 0, 1)], patch={"params": {"volume": -48}})
    t.silent("a note at Volume's minimum", r.read("peak"))
