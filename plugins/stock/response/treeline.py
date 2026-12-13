# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Treeline's ceiling, measured through the built plugin (dsp.test): driven
12 dB into a -3 dB ceiling at 44.1, 48 and 96 kHz, a sine, a sweep, noise
and an impulse each peak at the ceiling and not above it; below the ceiling
it changes nothing."""

SIGNALS = ["sine", "sweep", "noise", "impulse"]


def check(t):
    def measure(params, level, rate):
        return t.dsp(seconds=2, sample_rate=rate, level_db=level, signals=SIGNALS, patch={"params": params})

    # Driven into the ceiling: every signal reaches it (within 0.3 dB) and none passes it.
    for rate in (44100, 48000, 96000):
        r = measure({"gain": 12, "ceiling": -3}, -1, rate)
        for i in range(len(SIGNALS)):
            s = r["signals"][i]
            t.within(f"{s['signal']} at {rate} Hz driven 12 dB into a -3 dB ceiling: peak (dBFS)",
                     s["peak_dbfs"], -3.3, -3.0)

    # Below the ceiling: a sine passes at its own level and as pure as it came.
    r = measure({"gain": 0, "ceiling": -1}, -12, 48000)
    t.near("a sine under the ceiling: gain (dB)", r.read("gain"), 0, 0.01)
    t.under("a sine under the ceiling: THD (%)", r.read("thd"), 0.002)
