# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Gain, measured through the built plugin (dsp.test): a sine's level
changes by exactly the gain, across the whole range, and a jump of the
whole range glides instead of stepping. (Block-size invariance under
automation is plugin.gain.blocks'.)"""

# Quiet enough that +32 dB stays under full scale.
QUIET = {"signals": ["sine"], "level_db": -36}


def check(t):
    # 6 dB is twice the amplitude near enough; 6.02 dB exactly.
    for db in (0, 6, 6.02, -12.5, 32, -32):
        r = t.dsp(**QUIET, patch={"params": {"gain": db}})
        t.near(f"gain {db}: a sine's gain (dB)", r.read("gain"), db, 0.00001)

    # The whole range at once, -32 to +32 dB, on a 50 Hz sine at its peak
    # (0.505 s): sent straight through, that is a step of about 0.6 between
    # two samples. Glided, the largest step is the sine's own at +32 dB, 0.0041.
    r = t.dsp(**QUIET, frequency_hz=50, patch={"params": {"gain": -32}},
              automation=[{"param": "gain", "at_s": 0.505, "value": 32}])
    t.most("a jump of 64 dB: the largest step (it should glide)", r.sig["automation"]["max_step"], 0.005)
    # And it lands: the peak is the sine's at +32 dB.
    t.near("after the jump a -36 dBFS sine peaks at (dBFS)", r.read("peak"), -4, 0.00001)
