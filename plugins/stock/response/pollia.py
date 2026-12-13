# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Pollia, measured through the built plugin (dsp.test), whose 1 kHz sine
peaks at -12 dBFS on both channels. Dry (mix 0) it passes unchanged; two
stages held at 1 kHz cancel it (a notch exactly at their corner), and with
feedback leave what the loop's analytic response says; keep below at the
notch passes half; the wet alone is an all-pass, swept or turning (the
90-degree pair keeps the level as the phase turns)."""

SINE = {"seconds": 2, "frequency_hz": 1000, "level_db": -12, "signals": ["sine"]}
NOTCH = {"stages": 2, "range": 0, "centre": 1000}
CASES = [
    ({"mix": 0}, "gain", 0, 0.01),
    ({"mix": 0, "output": -6}, "gain", -6, 0.01),
    # Feedback 50%: 0.25 / |1 + 0.5 e^-jw| at w = 2 pi 1000 / 48000, less the
    # level the loop adds on noise taken back ((0.5 / 0.583)^0.4): -16.08 dB.
    ({**NOTCH, "feedback": 50}, "gain", -16.08, 0.03),
    # Keep below at the notch: the split's low part, half the sine, passes.
    ({**NOTCH, "keep_below": 1000}, "gain", -6.02, 0.03),
    # The wet alone, held still: an all-pass.
    ({"range": 0, "mix": 100}, "gain", 0, 0.01),
    # The wet alone, turning (shifted 1 Hz): the sine's level is kept.
    ({"motion": "rise", "rate": 1, "mix": 100}, "output_level", -12.0, 0.1),
    ({"range": 0, "centre": 1000}, "centre_now", 1000, 0.001),
]


def check(t):
    t.readings(SINE, CASES)
    # Two stages at 1 kHz: their phase there is exactly -180 degrees.
    r = t.dsp(**SINE, patch={"params": NOTCH})
    t.most(f"{t.show(NOTCH)}: a 1 kHz sine's gain (dB)", r.read("gain"), -60)
