# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Hickory, measured through the built plugin (dsp.test), whose test signals
are the same on both channels. At rest a sine passes unchanged; Gain sets
its level exactly, and its minimum is silence; the side of identical
channels is silence; the DC block takes 0.02 dB at 20 Hz; a delay keeps
its tail."""

import os

SINE = {"seconds": 2, "frequency_hz": 1000, "signals": ["sine"]}
CASES = [
    ({}, "gain", 0, 0.01),
    ({"gain": -6}, "gain", -6, 0.01),
    ({"gain": 12.5}, "gain", 12.5, 0.01),
    ({"gain": -60}, "peak", "silence", None),
    ({"mute": True}, "peak", "silence", None),
    ({"channels": "side"}, "peak", "silence", None),
    ({"channels": "mono", "width": 0, "bass_mono": True}, "gain", 0, 0.01),
    ({"invert_left": True, "invert_right": True}, "gain", 0, 0.01),
    # The DC block's 12 dB/oct at 5 Hz: 0.02 dB down at 20 Hz.
    (({"dc_block": True}, {"frequency_hz": 20}), "gain", -0.02, 0.01),
]


def check(t):
    t.readings(SINE, CASES)
    # The 50 ms delay must retain the second half of a 100 ms input, rather
    # than letting the host stop at its musical end on a reported zero tail.
    r = t.dsp(seconds=0.1, sample_rate=48000, signals=["sine"], patch={"params": {"delay": 50}}, save=True)
    # Stereo float32 WAV: 7200 frames need 57600 bytes of audio, before any
    # header. The old truncated render has only 38400 bytes plus its header.
    t.within("a 50 ms delay keeps its tail: WAV bytes (7200 frames)", os.path.getsize(r.sig["path"]), 57600, 58000)
