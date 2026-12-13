# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Gorse, measured through the built plugin (dsp.test). A sine that starts
from silence is a hit with an onset and no tail: with Attack +6 dB its
onset peaks 6 dB higher, from its first sample, at any level and at 44.1,
48 and 96 kHz, while the steady tone after it passes unchanged and as pure
as it came. With Clip on, driven 24 dB over, nothing passes 0 dBFS."""

SIGNALS = ["sine", "sweep", "noise", "impulse"]


def check(t):
    def measure(params, signals, level, rate):
        return t.dsp(seconds=2, sample_rate=rate, level_db=level, signals=signals, patch={"params": params})

    # The onset raised 6 dB, the steady tone untouched: at -12 dBFS at three
    # rates, and 20 dB quieter at 48 kHz.
    for level, rate in ((-12, 44100), (-12, 48000), (-12, 96000), (-32, 48000)):
        r = measure({"attack": 6}, ["sine"], level, rate)
        what = f"a sine at {level} dBFS, {rate} Hz, Attack +6 dB"
        t.near(f"{what}: onset peak (dBFS)", r.read("peak"), level + 6, 0.05)
        t.near(f"{what}: steady gain (dB)", r.read("gain"), 0, 0.01)
        t.under(f"{what}: THD (%)", r.read("thd"), 0.002)

    # Clip: driven 24 dB over full scale, every signal stops at 0 dBFS.
    r = measure({"attack": 12, "output": 12, "clip": True}, SIGNALS, 0, 48000)
    for i in range(len(SIGNALS)):
        s = r["signals"][i]
        t.most(f"{s['signal']} driven 24 dB into the clip: peak (dBFS)", s["peak_dbfs"], 0)
