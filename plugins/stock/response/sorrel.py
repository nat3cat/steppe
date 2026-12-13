# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Sorrel, measured through the built plugin (dsp.test), whose sine peaks at
-12 dBFS on both channels. Above the threshold it passes unchanged (with or
without lookahead, which the test compensates); under it, the range holds
it down, and -80 dB is silence; Expand at 2:1 turns a sine 6 dB under the
threshold down 6 dB more; a key high-pass keeps a low sine from opening it.
One impulse holds the gate open for its detector and its hold."""

SINE = {"seconds": 2, "frequency_hz": 1000, "signals": ["sine"]}
LOW = {"frequency_hz": 100}
CASES = [
    ({}, "gain", 0, 0.01),
    ({"lookahead": "off"}, "gain", 0, 0.01),
    ({"threshold": -6}, "gain", -40, 0.01),
    ({"threshold": -6, "range": -80}, "peak", "silence", None),
    ({"mode": "expand", "threshold": -6, "ratio": 2}, "gain", -6, 0.01),
    (({"threshold": -20, "key_hpf": 2000}, LOW), "gain", -40, 0.01),
]


def check(t):
    t.readings(SINE, CASES)
    # One impulse keeps the detector high for 10 ms, then the default hold
    # keeps the gate open for 20 ms more. Digital silence still counts
    # toward elapsed time, and toward open time while the hold keeps the
    # gate open.
    r = t.dsp(seconds=1, signals=["impulse"])
    t.within("one impulse: open time (%, 30 ms of 1 s is 3)", r.read("open_time"), 2.9, 3.1)
