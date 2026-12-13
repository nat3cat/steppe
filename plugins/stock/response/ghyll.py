# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Ghyll, measured through the built plugin (dsp.test), whose sine peaks at
-12 dBFS on both channels. Dry (mix 0) it passes unchanged and output trims
what leaves. The readouts follow the room as set: the distance between two
places, and a concrete cube's reverberation time by Eyring's formula."""

SINE = {"seconds": 2, "frequency_hz": 1000, "level_db": -12, "signals": ["sine"]}
ROOM_20 = {"room_width": 20, "room_depth": 20, "room_height": 10}
PLACES = {"source_x": 50, "source_y": 25, "listener_x": 50, "listener_y": 75}
CASES = [
    ({"mix": 0}, "gain", 0, 0.01),
    ({"mix": 0, "output": -6}, "gain", -6, 0.01),
    # Only the stone floor reflects: a single path from a source facing the
    # listener. The 10 m horizontal path has a 3.2 m image height
    # difference; its source gain is 0.7 + 0.3 * 10 / sqrt(110.24), not the
    # backwards lobe. Including distance, absorption, air and the three-band
    # split gives -0.704 dB at 1 kHz (the backwards source gives -8.233 dB).
    ({**ROOM_20, "walls": "open", "floor": "stone", "ceiling": "open", **PLACES, "mic": "mono",
      "scatter": 0, "mix": 100, "late": -30}, "gain", -0.704, 0.01),
    # 10 m apart on the plan, the listener's ear 0.2 m above the source.
    ({**ROOM_20, **PLACES}, "distance", 10.002, 0.002),
    # Coincident places still use their actual separation, floored at 0.5 m;
    # choosing a fallback facing must not invent one metre of horizontal distance.
    ({"source_x": 50, "source_y": 50, "listener_x": 50, "listener_y": 50}, "distance", 0.5, 0.001),
    # A 10 m concrete cube: V 1000 m3, S 600 m2, absorbing 4% at 500 Hz and
    # 5% at 1 kHz, the air 2.73 and 4.66 dB/km; the mean of the two octaves' RT60s.
    ({"room_width": 10, "room_depth": 10, "room_height": 10, "walls": "concrete", "floor": "concrete",
      "ceiling": "concrete"}, "rt60", 5276.2, 1.0),
]


def check(t):
    t.readings(SINE, CASES)
