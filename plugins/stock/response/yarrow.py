# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Yarrow's filters, measured through the built plugin (dsp.test's impulse
response at octave centres): a bell lands on its gain, a bell near the top
octave is not cramped, and a cut is -3 dB at its corner and falls at its
slope."""

# A patch's params, and the dB wanted at each frequency, within 0.1 dB.
CASES = [
    ({"band3.enabled": True, "band3.freq": 1000, "band3.gain": 6, "band3.q": 1}, {1000: 6.0, 500: 1.89}),
    ({"band3.enabled": True, "band3.freq": 16000, "band3.gain": -12, "band3.q": 2}, {16000: -12.0}),
    ({"band1.enabled": True, "band1.freq": 125}, {125: -3.0, 62.5: -24.2, 250: 0.0}),
    ({"band7.enabled": True, "band7.freq": 4000, "band7.gain": -6}, {4000: -3.0, 16000: -6.0}),
]


def check(t):
    for params, wanted in CASES:
        r = t.dsp(signals=["impulse"], patch={"params": params})
        response = {point["hz"]: point["db"] for point in r.sig["response_db"]}
        for hz, want in wanted.items():
            if t.ok(f"{t.show(params)}: a response at {hz} Hz", hz in response, sorted(response)):
                t.near(f"{t.show(params)}: {hz} Hz (dB)", response[hz], want, 0.1)
