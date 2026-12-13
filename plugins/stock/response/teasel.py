# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Teasel, measured through the built plugin (dsp.test), whose sine peaks at
-12 dBFS on both channels. Dry (mix 0) it passes unchanged through the
oversampling; a curve driven only gently, with auto gain, keeps the level;
without auto gain the clip curve below its ceiling is the drive's gain
alone; driving only the side leaves a centred sine clean, as does a band
above it; output trims what leaves. The thd readout (a probe of its own)
agrees with dsp.test's measurement of a 100 Hz sine at -18 dBFS RMS."""

SINE = {"seconds": 2, "frequency_hz": 1000, "level_db": -12, "signals": ["sine"]}
CASES = [
    ({"mix": 0}, "gain", 0, 0.01),
    ({"mix": 0, "output": -6}, "gain", -6, 0.01),
    ({"style": "soft", "drive": -12}, "gain", 0, 0.01),
    ({"style": "clip", "character": 0, "drive": 6, "auto_gain": False}, "gain", 6, 0.01),
    ({"style": "clip", "drive": 24, "auto_gain": False, "channels": "side"}, "gain", 0, 0.01),
    (({"style": "clip", "drive": 24, "auto_gain": False, "band_low": 2000}, {"frequency_hz": 100}), "gain", 0, 0.01),
    (({"mix": 0, "phase": "linear", "quality": "x8"}, {"frequency_hz": 10000}), "gain", 0, 0.01),
]
THD_PATCHES = [{"style": "tape", "drive": 6}, {"style": "tube", "drive": 12, "bias": 30}]


def check(t):
    t.readings(SINE, CASES)
    # The probe's THD against the sine's, within a tenth of a percent.
    for params in THD_PATCHES:
        r = t.dsp(**{**SINE, "frequency_hz": 100, "level_db": -14.99}, patch={"params": params})
        t.near(f"{t.show(params)}: the thd readout against dsp.test's THD (%)", r.sig["meters"]["thd"],
               r.read("thd"), 0.1)
