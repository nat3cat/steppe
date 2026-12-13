# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Alder, measured through the built plugin (dsp.test): the A4 note plays in
tune in every stereo treatment and at the pickup's extremes, every register
of the 73 keys sounds, the felt dampers hold a bass note longer than a
treble one and longer again at Damper 200 %, a hard strike is much louder
than a soft one, Volume at its minimum is silent, the room lengthens the
tail, and nothing is wrong with the sound or the silence after it, with
Oversampling Off (the default) and at 2x, which sounds the same a sample
later."""

from harness import note

IN_TUNE = [
    {},
    {"stereo_width": 0, "room": 0},
    {"stereo_width": 150, "detune": 12},
    {"vibrato_mode": "per_note"},
    {"vibrato_mode": "suitcase", "drive": 60, "bass": 6, "treble": -6},
    {"bark": 0, "age": 0},
    {"bark": 100, "age": 100},
    {"oversampling": "x2"},
    {"oversampling": "x2", "bark": 100, "drive": 60},
]
DRY = {"room": 0}


def check(t):
    for params in IN_TUNE:
        r = t.dsp(seconds=2, signals=["note", "silence"], patch={"params": params}, clean=True)
        t.pitch(f"{t.show(params)}: the A4 note", r.read("pitch"), 440)

    # Oversampling: no latency Off, one sample at 2x (the down filter's).
    for setting, samples in (("off", 0), ("x2", 1)):
        r = t.dsp(seconds=1, signals=["note"], patch={"params": {"oversampling": setting}}, clean=True)
        t.near(f"Oversampling {setting}: latency (samples)", r["latency"], samples, 0)

    # One note of a key at a velocity, held some seconds, with params.
    def play(key, velocity, length, params):
        return t.dsp(seconds=6, notes=[note(key, velocity, 0, length)], patch={"params": params}, clean=True)

    # Every register sounds, E1 to E7, at about the same level (the pickup's
    # gain evens out the keys): every key's peak within 15 dB of A4's.
    a4 = play(69, 0.6, 1, DRY).read("peak")
    for key in (28, 40, 52, 64, 76, 88, 100):
        t.near(f"key {key}: peak against A4's (dBFS)", play(key, 0.6, 1, DRY).read("peak"), a4, 15)

    # At 2x the voice is the same: A4 and a hard E2 with full Bark peak
    # within a dB of Off's.
    t.near("A4 at 2x: peak against Off's (dBFS)", play(69, 0.6, 1, {**DRY, "oversampling": "x2"}).read("peak"), a4, 1)
    bark = {**DRY, "bark": 100}
    t.near("a hard E2 with full Bark at 2x: peak against Off's (dBFS)",
           play(40, 1.0, 1, {**bark, "oversampling": "x2"}).read("peak"), play(40, 1.0, 1, bark).read("peak"), 1)

    # The dampers: a released bass note (E2) rings on longer than a treble
    # one (E6), and Damper 200 % holds it longer than 100 %.
    t.rising("after the key (ms): E6, E2, E2 at Damper 200 %", {
        "E6": play(88, 0.6, 1, DRY).read("release"),
        "E2": play(40, 0.6, 1, DRY).read("release"),
        "E2 at 200 %": play(40, 0.6, 1, {**DRY, "release": 200}).read("release")})

    # The strike: the hardest is far louder than the softest, from the
    # pickup alone (Dynamics 0 %) and more with Dynamics.
    span = {}
    for dynamics in (0, 100):
        params = {**DRY, "dynamics": dynamics}
        span[dynamics] = play(62, 1.0, 1, params).read("peak") - play(62, 0.12, 1, params).read("peak")
    t.least("D4 hard over soft at Dynamics 0 % (dB)", span[0], 12)
    t.over("D4 hard over soft at Dynamics 100 % against 0 %'s (dB)", span[100], span[0])

    # Volume at its minimum is off.
    r = t.dsp(seconds=2, notes=[note(62, 1.0, 0, 1)], patch={"params": {"volume": -48}})
    t.silent("a note at Volume's minimum", r.read("peak"))

    # The room lengthens what sounds after the key.
    t.rising("after E5's key (ms): dry, Space 80 %", {
        "dry": play(76, 0.6, 0.5, DRY).read("release"),
        "Space 80 %": play(76, 0.6, 0.5, {"room": 80}).read("release")})
