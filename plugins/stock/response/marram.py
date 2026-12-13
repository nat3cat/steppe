# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Marram, measured through the built plugin (dsp.test's A4 note and
silence): every pitched oscillator type, a unison stack and every
oversampling play the note in tune (a sub an octave down), routes from a
global source (a macro) and a voice's own (velocity) move it as far as
their amounts say, and nothing is wrong with the sound or with the silence
after it (no clipping, DC, sound that never ends). Its reported tail keeps
the whole release."""

# Params, routes, and the A4 note's pitch (whole Hz, see hz_window). Where
# that is not 440 Hz, dsp.test's report of it is expected.
CASES = [
    ({}, None, 440),
    ({"osc1.wave": "sine", "filter1.type": "off"}, None, 440),
    ({"osc1.type": "wavetable", "osc1.table": "pwm", "osc1.position": 40}, None, 440),
    ({"osc1.type": "fm", "osc1.fm": 1.5, "osc2.type": "fm", "osc2.ratio": 2, "osc2.level": -60}, None, 440),
    ({"osc1.type": "sub", "osc1.wave": "sine", "filter1.type": "off"}, None, 220),
    ({"voice.unison": 3, "voice.unison_detune": 10}, None, 440),
    ({"voice.oversampling": "x1"}, None, 440),
    ({"voice.oversampling": "x4", "filter1.drive": 24}, None, 440),
    # A semitone up by Macro 1 at full; 80 cents up by dsp.test's velocity, 0.8.
    ({"macro1": 100}, {"macro1>voice.tune": {"amount": "1 st"}}, 466),
    ({}, {"velocity>voice.tune": {"amount": 100}}, 460),
]


def check(t):
    for params, routes, hz in CASES:
        patch = {"params": params, **({"routes": routes} if routes else {})}
        off_pitch = ("A4 (key 69) sounded at ",) if hz != 440 else ()
        r = t.dsp(seconds=2, signals=["note", "silence"], patch=patch, clean=True, allow=off_pitch)
        t.pitch(f"{t.show(patch)}: the A4 note", r.read("pitch"), hz)

    # The tail it reports is its release, so a host that ends a render on it
    # keeps the whole release: a 1 s release renders past its key's release
    # (a half note, ending at 1 s) for 1 s and its 20 ms margin.
    r = t.chain({"amp.release": 1000}, {"notation": "1: A4:h r:h", "seconds": 1, "tail_s": 5})
    t.near("a 1 s release: the rendered tail (s)", r["tail_s"], 1.02, 0)
