# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Compare with the host over a whole piece. Check windows, routing and phase analytically."""

import math

from sound import Sound, db, write_pcm


def check(t):
    def read(rate=48000, seconds=3.2, params=None, **args):
        return t.dsp(signals=["sine"], frequency_hz=1000, level_db=-12, seconds=seconds,
                     sample_rate=rate, patch={"params": params or {}}, **args)

    for rate in (22050, 44100, 48000, 96000, 192000, 384000):
        r = read(rate)
        for key in ("integrated", "momentary", "short_term"):
            t.near(f"1 kHz stereo sine at {rate} Hz, {key}", r.read(key), -12, .04)
        t.near(f"Gate at {rate}", r.read("gate"), r.read("integrated") - 10, .001)
        t.near(f"No variation at {rate}", r.read("lra"), 0, .001)
        t.near(f"Sample peak at {rate}", r.read("sample_peak"), -12, .001)
        t.near(f"Project rate by default at {rate}", r.read("maximum"), r.read("sample_peak"), 0)
        t.near(f"Crest at {rate}", r.read("crest"), 3.0103, .001)
        t.near(f"Headroom at {rate}", r.read("headroom"), 14, .04)
        t.near(f"Time at {rate}", r.read("measured"), 3200, .001)
        t.near(f"Latency at {rate}", r["latency"], 0, 0)

    t.near("Gate still warming up", read(seconds=.39).read("integrated"), -120, 0)
    t.near("First complete block", read(seconds=.4).read("integrated"), -12, .01)
    t.near("Meter follows the transport", read(params={"measure": "play"}).read("measured"), 3200, 0)
    timing = [{"at_s": .825, "param": "measure", "value": "hold"}]
    t.near("Hold at exactly 825 ms", read(automation=timing).read("measured"), 825, .001)
    r = read(automation=timing + [{"at_s": 1.825, "param": "measure", "value": "always"}])
    t.near("Exclude one second", r.read("measured"), 2200, .001)
    r = read(automation=[{"at_s": 2, "param": "peak_mode", "value": "x4"}])
    t.near("A new pass after changing the detector", r.read("measured"), 1200, .001)

    for match in (True, False):
        side = {"signal": "sine", "frequency_hz": 1000, "level_db": -21, "start_s": 0, "length_s": 3.2}
        r = read(params={"target": -23, "match": match}, sidechain=side)
        t.near("Reference raw reading", r.read("reference"), -21, .01)
        t.near("Difference raw reading", r.read("difference"), 9, .001)
        t.near("Target affects the estimate", r.read("headroom"), 23, .01)
        t.near("Output level unchanged", r.read("peak"), -12, .001)

    def stereo(l, r, **params):
        path = write_pcm(t.sandbox.work / f"pair-{t.sandbox.runs}.wav", 48000, l, r)
        return t.dsp(signals=["file"], sample_rate=48000, audio_file=path, save=True,
                     patch={"params": params})

    sine = [.5 * math.sin(math.tau * i / 48) for i in range(48000)]
    for b, rho, bal, width, loss in ((1, 1, 0, 0, 0), (0, 0, -100, 50, -3.0103),
                                     (-1, -1, 0, 100, -120), (.5, 1, -60, 10, -.4576)):
        r = stereo(sine, [a * b for a in sine])
        t.near(f"Correlation at R/L = {b}", r.read("correlation"), rho, .001)
        t.near(f"Balance at R/L = {b}", r.read("balance"), bal, .001)
        t.near(f"Side energy at R/L = {b}", r.read("side_power"), width, .001)
        t.near(f"Mono change at R/L = {b}", r.read("mono_loss"), loss, .001)

    step = [.9 * math.sin(math.tau * (i + .5) / 4) * min(1, i / 300, (48000 - i) / 300)
            for i in range(48000)]
    for peak in ("sample", "x4"):
        r = stereo(step, sine, peak_mode=peak)
        t.near(peak + " raw peak", r.read("sample_peak"), db(.9) - 3.0103, .001)
        t.near(peak + " selected peak", r.read("maximum"),
               db(.9) if peak == "x4" else db(.9) - 3.0103, .01)
        audio = Sound(r)
        for i, channel in enumerate((step, sine)):
            t.ok(f"{peak} channel {i} exact",
                 list(audio.channel(index=i)) == [round(v * 32768) / 32768 for v in channel])

    # Absolute gate, entrance, plateau, two level changes, silent break
    # and a soft coda. The two gates include different parts of this piece.
    song = [v * g for g in (.0001, .001, .09, .09, .09, .09, .75, .75, .75, .75,
                             .4, .25, 0, 0, 0, 0, .04, .04, .04, .04) for v in sine]
    r = stereo(song, song, peak_mode="x4")
    report = t.analyze([r])[0]["loudness"]
    for key, label in (("integrated", "integrated_lufs"), ("lra", "lra_lu"),
                       ("maximum", "true_peak_dbtp")):
        t.near(key + " against audio analysis", r.read(key), report[label], .06)
    t.over("The coda contributes to range", r.read("lra"), 12)
    t.near("Coda in the momentary window", r.read("momentary"), db(.02), .01)
    t.near("Coda in the short window", r.read("short_term"), db(.02), .01)


def editor(t):
    def click(x, y):
        return {"action": "click", "x": x, "y": y}

    def keys(*values):
        return [{"action": "key", "key": v} for v in values]

    values = t.preview([click(345, 210), *keys("a", "g", "1", "5", ".", "8", "Enter", "2"),
                        click(733, 81), click(552, 603), *keys("m", "p")],
                       signal="sine", seconds=.5)
    t.ok("Open stereo view", values["view"] == "image")
    t.ok("Full resolution", not values["broad"])
    t.ok("Long power average", values["average"] == "s5")
    t.ok("Compare at actual level", not values["match"])
    t.ok("Hold", values["measure"] == "hold")
    t.near("Enter a target as a positive distance below zero", values["target"], -15.8, .001)
    values = t.preview([click(698, 605), click(928, 601), *keys("3", "Down", "r"),
                        click(205, 612), click(789, 29)])
    t.ok("Range", values["range"] == "db96")
    t.ok("Slope", values["slope"] == "db1_5")
    t.ok("History", values["view"] == "history")
    t.ok("Five minutes", values["time"] == "m5")
    t.ok("Reset", values["reset"])
    t.ok("Intersample peaks", values["peak_mode"] == "x4")
    t.ok("Measure in Play", values["measure"] == "play")
