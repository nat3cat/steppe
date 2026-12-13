# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Umber, measured through the built plugin (dsp.test), wow and flutter
off. Quiet sines come back at their own level at any frequency (playback
undoes the record equalisation) but for the head bump; the drive's gain
shows without auto gain; and the tape's third harmonic follows the
datasheet it was fitted to: about 0.1% at reference level (a sine at -18
dBFS RMS, which the VU meter reads as 0) and 3% at 12.5 dB above it. The
highs saturate on their own: a 10 kHz sine 12 dB over reference loses
about 3 dB."""

STILL = {"wow": 0, "flutter": 0}
# Frequency, level (dBFS peak), params, reading, want, tolerance.
CASES = [
    (1000, -35, {}, "gain", 0, 0.020),
    (10000, -35, {}, "gain", 0, 0.050),
    (1000, -35, {"output": -6}, "gain", -6, 0.020),
    (1000, -35, {"drive": 6, "auto_gain": False}, "gain", 6, 0.030),
    # The head bump at 15 ips (57 Hz), and none.
    (60, -35, {}, "gain", 1.93, 0.100),
    (60, -35, {"head_bump": 0}, "gain", 0, 0.050),
    (1000, -15, {}, "vu", 0, 0.100),
    (1000, -15, {}, "thd", 0.1, 0.050),
    (1000, -2.5, {}, "thd", 3, 1.000),
    (10000, -3, {}, "gain", -2.9, 0.500),
]


def check(t):
    base = {"seconds": 1.5, "signals": ["sine"]}
    t.readings(base, [(({**params, **STILL}, {"frequency_hz": hz, "level_db": level}), reading, want, tol)
                      for hz, level, params, reading, want, tol in CASES])
