# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Lichen, measured through the built plugin (dsp.test): a 1 kHz sine
peaking at -12 dBFS on both channels for 2 s passes unchanged, and the
readings are what the standards and the definitions give for it.
(host-smoke checks that every sample passes exactly, as a transparent
product.)"""

# Meter: (want, tolerance). BS.1770: a 1 kHz sine at -12 dBFS in both
# channels reads -12 LUFS, less K-weighting's 0.007 dB at 1 kHz.
METERS = {
    "integrated": (-11.993, 0.020),
    "momentary": (-11.993, 0.020),
    "true_peak": (-12, 0.005),
    "sample_peak": (-12, 0.005),
    "crest": (3.010, 0.005),
    "correlation": (1, 0.001),
    "width": (0, 0.001),
    "mono_loss": (0, 0.005),
    "mid": (0, 0.050),
    "measured": (2000, 0.001),
}


def check(t):
    r = t.dsp(seconds=2, frequency_hz=1000, level_db=-12, signals=["sine"])
    t.near("gain_db", r.read("gain"), 0, 0)
    for meter, (want, tolerance) in METERS.items():
        t.near(meter, r.read(meter), want, tolerance)
    key = r.read("key")
    t.ok("a lone sine reads as no key", key == "none", key)
