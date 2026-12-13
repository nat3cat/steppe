# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Withy, measured through the built plugin (dsp.test), whose sine peaks at
-12 dBFS on both channels. Dry (mix 0) it passes unchanged; output trims
what leaves; one voice held still (vibrato at no depth) is the sine at its
own level; low keep returns the lows whole, however the voices sway. The
readouts agree with the depth, the shape and the rate as set."""

SINE = {"seconds": 2, "frequency_hz": 1000, "level_db": -12, "signals": ["sine"]}
SINE_12CT = {"depth": 12, "rate": 1, "shape": "sine"}
CASES = [
    ({"mix": 0}, "gain", 0, 0.01),
    ({"mix": 0, "output": -6}, "gain", -6, 0.01),
    ({"style": "vibrato", "depth": 0}, "gain", 0, 0.01),
    # A full vibrato on everything above 1 kHz, and a 60 Hz tone untouched.
    (({"style": "vibrato", "depth": 100, "rate": 6, "low_keep": 1000}, {"frequency_hz": 60}), "gain", 0, 0.01),
    # The depth is the pitch each voice swings, so the sweep follows from it:
    # 12 ct at 1 Hz is 2^(12/1200) - 1 = 0.6956% of a second over 2 pi for a
    # sine, 1.107 ms; the rounded triangle's gentler slope (4.25 a cycle)
    # makes it 1.636 ms.
    (SINE_12CT, "detune", 12, 0.005),
    (SINE_12CT, "sweep", 1.107, 0.002),
    ({**SINE_12CT, "shape": "triangle"}, "sweep", 1.636, 0.002),
    # A quarter note at 120 BPM (the tempo when the host sends none).
    ({"sync": "n4"}, "rate_now", 2, 0.001),
]


def check(t):
    t.readings(SINE, CASES)
