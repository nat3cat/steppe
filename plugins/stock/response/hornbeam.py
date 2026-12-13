# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Hornbeam, measured through the built plugin (dsp.test). The cabinet alone
is linear at low level and its response is the model's (the values its
editor draws: a closed 4x12 of vintage speakers, a dynamic mic 2.5 cm off
the cone at 30%); the mix's dry side is the input exactly; the gain pot
drives the preamp from clean to distorted."""

CAB = {"chain": "cab", "cabinet": "closed4x12", "speaker": "vintage", "mic": "dynamic", "position": 30,
       "distance": 0.025, "room": 0}
DRY = {"mix": 0}


def crunch(gain):
    return {"voice": "crunch", "gain": gain, "chain": "amp", "master": 30}


def check(t):
    def sine(hz, level, params):
        return t.dsp(seconds=1.5, frequency_hz=hz, level_db=level, signals=["sine"], patch={"params": params})

    for hz, want, tolerance in ((100, 0.64, 0.05), (1000, -1.19, 0.05), (3000, -6.78, 0.05), (8000, -23.21, 0.1)):
        t.near(f"the cabinet: a {hz} Hz sine at -30 dBFS: gain (dB)", sine(hz, -30, CAB).read("gain"), want, tolerance)
    t.under("the cabinet: a 1 kHz sine at -30 dBFS: THD (%)", sine(1000, -30, CAB).read("thd"), 0.01)
    # The dry side of the mix is the input, delayed by the latency only.
    t.near("mix 0: a 1 kHz sine at -12 dBFS: gain (dB)", sine(1000, -12, DRY).read("gain"), 0, 0.005)
    t.under("mix 0: a 1 kHz sine at -12 dBFS: THD (%)", sine(1000, -12, DRY).read("thd"), 0.001)
    # The gain pot: crunch nearly clean at a quarter, distorted at three quarters.
    t.under("crunch at gain 25: a 200 Hz sine's distortion", sine(200, -15, crunch(25)).read("distortion"), 5)
    t.over("crunch at gain 75: a 200 Hz sine's distortion", sine(200, -15, crunch(75)).read("distortion"), 15)
