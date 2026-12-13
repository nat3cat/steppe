# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Sundew, measured through the built plugin (dsp.test): a steady sine
settles at the gain its law gives. Clean with a hard knee takes 18 dB off a
sine 24 dB over a 4:1 threshold at 44.1, 48 and 96 kHz, and 12 dB at 2:1;
Range stops the cut; Opto, a feedback cell, gives the ratio set; Bloom
lifts a quiet sine; below the threshold nothing changes. Lookahead reports
its latency."""

HARD_4_1 = {"threshold": -30, "ratio": 4, "knee": 0}
# What, params, the sine's level (dBFS), rate, and the gain it settles at.
LAWS = [
    *((f"Clean 4:1, 24 dB over, {rate} Hz", HARD_4_1, -6, rate, -18) for rate in (44100, 48000, 96000)),
    ("Clean 2:1, 24 dB over", {"threshold": -30, "ratio": 2, "knee": 0}, -6, 48000, -12),
    ("Clean held to a 6 dB range", {"threshold": -40, "ratio": 20, "range": 6}, -6, 48000, -6),
    ("Clean below the threshold", {"threshold": -6, "ratio": 4}, -24, 48000, 0),
    ("Opto 4:1, 24 dB over", {"character": "opto", **HARD_4_1}, -6, 48000, -18),
    ("Bloom 2:1, 20 dB under", {"character": "bloom", "threshold": -20, "ratio": 2, "knee": 0}, -40, 48000, 10),
]
# Lookahead delays the audio and says so: the choice, the rate and the samples.
LOOKAHEAD = [("ms1", 48000, 48), ("ms2", 48000, 96), ("ms5", 48000, 240), ("ms5", 96000, 480)]


def check(t):
    def measure(params, level, rate):
        return t.dsp(seconds=2, sample_rate=rate, level_db=level, signals=["sine"], patch={"params": params})

    # The gain a sine settles at, within 0.2 dB of the law, as pure as it came.
    for what, params, level, rate, want in LAWS:
        r = measure(params, level, rate)
        t.near(f"{what}: gain (dB)", r.read("gain"), want, 0.2)
        t.under(f"{what}: THD (%)", r.read("thd"), 0.002)
    for choice, rate, samples in LOOKAHEAD:
        r = measure({"lookahead": choice}, -24, rate)
        t.near(f"lookahead {choice} at {rate} Hz: latency (samples)", r["latency"], samples, 0)
