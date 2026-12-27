# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Bracken, measured through the built plugin (dsp.test), whose sine peaks
at -12 dBFS on both channels. Dry (mix 0) it passes unchanged; a single
echo a millisecond late, alone, is the sine at its own level; ducking takes
12 dB off the echoes while the sine plays; output trims what leaves. The
echo time and decay readouts agree with the time and feedback as set, and
a render keeps the longer side's echoes until they are under -120 dBFS."""

SINE = {"seconds": 2, "sample_rate": 48000, "frequency_hz": 1000, "level_db": -12, "signals": ["sine"]}
ONE_ECHO = {"sync": "free", "time": 1, "feedback": 0, "mix": 100}
CASES = [
    ({"mix": 0, "output": -6}, "gain", -6, 0.01),
    (ONE_ECHO, "gain", 0, 0.01),
    ({**ONE_ECHO, "duck": 12}, "gain", -12, 0.01),
    # A dotted eighth at 120 BPM (the tempo when the host sends none).
    ({"sync": "n8d"}, "echo_time", 375, 0.001),
    # Each echo 6.02 dB below the last, every 250 ms: 60 dB in 2.491 s.
    ({"sync": "free", "time": 250, "feedback": 50, "low_cut": 20, "high_cut": 20000, "age": 0}, "decay", 2491.4, 1.0),
]

# The nominal 1 s echo decays in 24.012 s, but offset +50% makes the
# right-hand loop last 36.018 s. Both the decay and the host's tail must
# follow the loop, not the nominal time.
OFFSET = {"sync": "free", "time": 1000, "feedback": 75, "offset": 50, "low_cut": 20, "high_cut": 20000,
          "age": 0, "mix": 100}
PING_PONG = {**OFFSET, "routing": "ping_pong"}
DECAYS = [
    (OFFSET, 36017.65, 0.01),
    # A shorter right side cannot shorten stereo's left side. Ping-pong
    # offsets only B, while mono ignores offset. Reverse changes the tail,
    # not loop loss.
    ({**OFFSET, "offset": -50}, 24011.77, 0.01),
    (PING_PONG, 30014.71, 0.01),
    ({**PING_PONG, "groove": 50}, 27013.24, 0.01),
    ({**OFFSET, "routing": "mono"}, 24011.77, 0.01),
    ({**OFFSET, "reverse": True}, 36017.65, 0.01),
    # Clamp each half before applying and clamping its offset: A=5 s, B=2.5
    # s, then right A=5 s, B=3.75 s. Its mean interval is 4.375 s, not 7.5 s.
    ({**OFFSET, "time": 5000, "groove": 50}, 105051.49, 0.01),
    ({**OFFSET, "time": 5000, "groove": 50, "routing": "mono"}, 90044.13, 0.01),
    # The minimum clamp also matters: A=1.5 ms, B=1 ms on the left; offset
    # -50% clamps the right back to 1 ms each, so the left's 1.25 ms mean wins.
    ({**OFFSET, "time": 1, "groove": 50, "offset": -50}, 30.0147, 0.002),
    # Each analog half has its own clock and loss. Here the longer right
    # side loses more at 1 kHz (9.184 s decay), so the left side's 11.708 s wins.
    ({**OFFSET, "medium": "analog", "age": 30, "groove": 50}, 11708.45, 0.01),
]
# At half the feedback each echo of the right side is 6.02 dB below the last,
# 1.5 s later: the 18th of a two-second sine at -12 dBFS is the last above
# -120 dBFS, and ends 27 s after the sine. One echo more or less is for what
# the loop's filters take, a slice that is reversed and the 0.2 s that the
# render waits for another; the shorter side's echoes are over after 19 s.
HALF = {**OFFSET, "feedback": 50}
TAILS = [HALF, {**HALF, "reverse": True}]


def check(t):
    # Dry, saved: a continuous two-second source, so gaps between the 1.5 s
    # repeats cannot trigger the renderer's silence detection.
    source = t.dsp(**SINE, patch={"params": {"mix": 0}}, save=True)
    t.near('{"mix":0}: gain', source.read("gain"), 0, 0.01)
    t.readings(SINE, CASES)
    t.readings(SINE, [(params, "decay", want, tolerance) for params, want, tolerance in DECAYS])
    # The renderer stops at the tail the plug-in reports, if it is not silent
    # before: a tail that is too short, or one of the nominal time, cuts echoes.
    for params in TAILS:
        r = t.chain(params, {"audio_file": source.sig["path"], "tail_s": 60}, workdir="tail")
        t.ok(f"{t.show(params)}: the render's tail is not capped", r["tail_capped"] is False, r["tail_capped"])
        t.within(f"{t.show(params)}: the render's tail (s)", r["tail_s"], 25.5, 28.7)
