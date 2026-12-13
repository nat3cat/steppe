# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Sedge, measured through the built plugin (dsp.test): a sine passes
unchanged and reads as its note, octave, cents and frequency, in equal
temperament and in Werckmeister III. (host-smoke checks that every sample
passes exactly, as a transparent product.)"""

# A second of a sine at a frequency with the patch's params, and what it reads.
CASES = [
    # A4 at 445 Hz is 19.56 cents sharp of 440.
    (445, {}, ("a", 4, 19.56, 445)),
    # Werckmeister III on C puts E 1.96 cents above equal, A kept at 440: an
    # equal-tempered E4 reads that much flat.
    (329.6276, {"temperament": "werckmeister3", "key": "c"}, ("e", 4, -1.955, 329.6276)),
]


def check(t):
    for hz, params, (name, octave, cents, frequency) in CASES:
        r = t.dsp(seconds=1, frequency_hz=hz, level_db=-12, signals=["sine"], patch={"params": params})
        what = f"a {hz} Hz sine, {t.show(params)}"
        t.near(f"{what}: gain_db", r.read("gain"), 0, 0)
        t.ok(f"{what}: note", r.read("note") == name, f"{r.read('note')} (want {name})")
        t.near(f"{what}: octave", r.read("octave"), octave, 0)
        t.near(f"{what}: cents", r.read("cents"), cents, 0.050)
        t.near(f"{what}: frequency", r.read("frequency"), frequency, 0.020)
