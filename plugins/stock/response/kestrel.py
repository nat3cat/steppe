# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Ceiling, timing, density, reconstruction, nulling and direct entry."""

from sound import Sound, db


def check(t):
    def run(rate=48000, signal="sine", hz=1000, level=-6, seconds=.48, **params):
        return t.dsp(signals=[signal], sample_rate=rate, frequency_hz=hz, save=True,
                     seconds=seconds, level_db=level, patch={"params": params})

    for level in (-36, -24, -12, -6, 0):
        r = run(level=level, ceiling=-12, gain=6)
        want = min(level + 6, -12)
        t.near(f"Peak at {level} dB", r.read("peak"), want, .001)
        t.near(f"Output meter at {level} dB", r.read("peak_meter"), want, .001)
        t.near(f"Gain reduction at {level} dB", r.read("reduction"), level + 6 - want, .001)
        t.near(f"Stereo momentary LUFS at {level} dB", r.read("momentary"), want, .08)
    t.near("Bend at the ceiling", run(knee=8, ceiling=-6).read("reduction"), .75, .001)
    t.near("Below the bend", run(knee=8, ceiling=-2).read("reduction"), 0.0, .001)
    t.near("No overshoot at the end of the bend", run(knee=8, ceiling=-10).read("peak"), -10, .001)

    for rate in (22050, 44100, 48000, 96000, 192000, 384000):
        for key, ms in (("live", 0), ("ms05", .5), ("ms15", 1.5), ("ms4", 4),
                        ("ms9", 9), ("ms18", 18)):
            r = run(rate, "impulse", seconds=.1, gain=23.5, ceiling=-13.6, lookahead=key)
            n = int(ms * .001 * rate + .5)
            label = f"At {rate} Hz and {ms} ms"
            t.near(label + ", latency", r["latency"], n, 0)
            t.near(label + ", first frame", db(Sound(r).audio[0]), -13.6, .001)
        guard = run(rate, "impulse", seconds=.1, gain=10, detector="x4", lookahead="live")
        t.near(f"Reconstruction margin at {rate} Hz", guard["latency"], 144, 0)
        t.within(f"Protected first frame at {rate} Hz", db(Sound(guard).audio[0]), -1.15, -1)

    for hz in (25, 31, 50, 81):
        unsteady = run(hz=hz, ceiling=-12, release=10, weight=0, seconds=1.5)
        steady = run(hz=hz, ceiling=-12, release=10, seconds=1.5)
        t.over(f"A bare 10 ms return moves at {hz} Hz", unsteady.read("thd"), .15)
        t.under(f"Weight smooths the bass at {hz} Hz, THD percent", steady.read("thd"), .003)
        t.near(f"Bass gain at {hz} Hz", steady.read("peak"), -12, .003)

    for look in ("live", "ms4"):
        # Compare the monitor taps as actual audio, including their first
        # frame. Undoing drive and adding Removed must restore the input.
        def samples(mode, **settings):
            result = run(signal="noise", listen=mode, lookahead=look, **settings)
            return Sound(result).audio

        dry = samples("dry", gain=10)
        equal = samples("equal", gain=10)
        removed = samples("removed", gain=10)
        t.under(look + " subtractive null", max(abs(a - b - c) for a, b, c in zip(dry, equal, removed)),
                5e-8)
        for detector in ("sample", "x4"):
            t.ok(look + " exact below the ceiling " + detector, dry == samples("limit", detector=detector))
            r = run(signal="noise", seconds=.6, gain=20, level=-2, ceiling=-12, release=1,
                    detector=detector, lookahead=look)
            t.most(look + " sample ceiling " + detector, r.read("peak"), -12)
            if detector == "x4":
                t.within(look + " reconstructed peak", r.read("peak_meter"), -13, -12)

    dry = run(hz=1000, level=-12, seconds=1.0, lookahead="live")
    switched = t.dsp(signals=["sine"], seconds=1.0, frequency_hz=1000, save=True, level_db=-12,
                     patch={"params": {"lookahead": "live"}},
                     automation=[{"param": "listen", "at_s": .142, "value": "dry"},
                                 {"param": "listen", "at_s": .143, "value": "equal"},
                                 {"param": "listen", "at_s": .144, "value": "limit"}])
    t.under("Fast successive listen changes keep a unity sum",
            max(abs(a - b) for a, b in zip(Sound(dry).audio, Sound(switched).audio)), 1e-7)


def editor(t):
    def keys(*values):
        return [{"action": "key", "key": k} for k in values]

    def click(x, y):
        return {"action": "click", "x": x, "y": y}

    # A sustained tone fills the output history all the way to both rails.
    t.preview([], signal="sine", frequency_hz=438, level_db=0, seconds=4.1)
    values = t.preview([click(69, 383), *keys("8", ".", "5", "Tab", "1", ".", "3", "Tab",
                                            "2", "Tab", "1", ".", "2", "k", "Tab",
                                            "7", "1", "Enter", "e")])
    for key, want in (("gain", 8.5), ("ceiling", -1.3), ("knee", 2), ("release", 1200),
                      ("weight", 71)):
        t.near("Entry " + key, values[key], want, 1e-5)
    t.ok("Restore the input level", values["listen"] == "equal")
    values = t.preview([{"action": "drag", "x": 311, "y": 184, "to_x": 311, "to_y": 162},
                        {"action": "drag", "x": 600, "y": 230, "to_x": 600, "to_y": 285,
                         "alt": True},
                        click(902, 34), click(676, 472), click(532, 31)])
    t.near("Graph raises Gain", values["gain"], 6, .01)
    t.near("Alt-drag lowers Ceiling", values["ceiling"], -10, .01)
    t.ok("Intersample button", values["detector"] == "x4")
    t.ok("Live button", values["lookahead"] == "live")
    t.ok("Solo the difference", values["listen"] == "removed")
    values = t.preview([click(69, 237), click(904, 237),
                        {"action": "wheel", "x": 433, "y": 478, "steps": -1, "shift": True},
                        *keys("p", "d", "Escape")])
    t.near("Gain rail", values["gain"], 6, .001)
    t.near("Ceiling rail", values["ceiling"], -18, .001)
    t.near("Fine change to Impact", values["impact"], 99.9, .01)
    t.ok("Back to limiting", values.get("listen", "limit") == "limit")
