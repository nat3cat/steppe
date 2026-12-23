# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Measure the positions, colour, motion and returns of the pattern against the rendered samples."""

import array
import cmath
import math
from pathlib import Path
import struct
import sys
import wave

SR = 48000
DB = -18
PEAK = 10 ** (DB / 20)
ONE = {"steps": 1, "tap1.level": 100, "sync": False, "time": 100, "feedback": 0,
       "low_cut": 20, "high_cut": 22000, "blur": 0, "cross": 0, "duck": 0, "mix": 100}


def channels(result):
    """The sandbox saves stereo IEEE float WAV. Keep the samples through the tail."""
    raw = Path(result.sig["path"]).read_bytes()
    pos = 12
    while pos + 8 <= len(raw):
        kind, size = struct.unpack_from("<4sI", raw, pos)
        pos += 8
        if kind == b"data":
            values = array.array("f")
            values.frombytes(raw[pos:pos + size])
            if sys.byteorder == "big":
                values.byteswap()
            return values[::2], values[1::2]
        pos += size + size % 2
    raise ValueError("render has no WAV data chunk")


def render(t, params, signal="impulse", seconds=0.85, **args):
    return t.dsp(clean=True, patch={"params": {**ONE, **params}}, signals=[signal],
                 seconds=seconds, level_db=DB, save=True, **args)


def db(amplitude):
    return 20 * math.log10(max(1e-15, abs(amplitude)))


def band(x, hz, centre=4800):
    # Keep phase as well as magnitude, with zero phase at the expected arrival.
    return sum(x[i] * cmath.exp(-1j * math.tau * hz * (i - centre) / SR)
               for i in range(4700, 9000)) / PEAK


def test_time(t):
    for rate in (22050, 44100, 48000, 96000, 192000, 384000):
        r = render(t, {"time": 20}, seconds=0.12, sample_rate=rate)
        left, right = channels(r)
        tick = rate // 50
        t.near(f"{rate} Hz latency", r["latency"], 0, 0)
        t.near(f"{rate} Hz impulse at 20 ms", left[tick], PEAK, 1e-7)
        t.ok(f"{rate} Hz one sample on each side", left == right and sum(x != 0 for x in left) == 1)

    half = render(t, {"time": 100 + 500 / SR})
    x, _ = channels(half)
    t.near("half-sample read shares the two centre samples", x[4800], x[4801], 1e-7)
    for hz in (1000, 8000, 16000, 19000):
        response = band(x, hz, 4800.5)
        t.near(f"half-sample read at {hz} Hz in dB", db(response), 0, 0.003)
        t.near(f"phase at {hz} Hz in radians", cmath.phase(response), 0, 1e-5)

    # Choose a length between the interpolator's phases. Rounding even the
    # return alone would pull the rhythm away from the source on every pass.
    period = 1321.313184
    x, _ = channels(render(t, {"time": 1000 * period / SR, "feedback": 75}, seconds=0.5))
    level_error = time_error = 0.0
    for lap in range(1, 13):
        centre = period * lap
        span = range(round(centre) - 210, round(centre) + 211)
        total = sum(x[i] for i in span)
        offset = sum((i - centre) * x[i] for i in span) / total
        time_error = max(time_error, abs(offset))
        level_error = max(level_error, abs(total / PEAK - 0.75 ** (lap - 1)))
    t.most("twelve fractional repeats, worst timing error in samples", time_error, 1e-5)
    t.most("twelve fractional repeats, worst linear gain error", level_error, 1e-6)

    for choice, ms in (("d8", 375), ("t8", 500 / 3), ("t4", 1000 / 3), ("n4", 500)):
        r = render(t, {"sync": True, "division": choice})
        x, _ = channels(r)
        t.near(f"{choice} at 120 BPM", r.read("span"), ms, 0.001)
        t.near(f"{choice} arrives on the grid", x[round(ms * 0.001 * SR)], PEAK, 1e-7)


def test_pattern(t):
    # Four positions around a quarter note. The third reaches the end of its travel.
    params = {"sync": True, "division": "n4", "steps": 4, "swing": 20, "feedback": 50, "cross": 100}
    levels = (1, 0.74, 0.50, 0.28)
    pans = (-1, 0, 1, 0.33)
    for k, nudge in enumerate((-4, -12, 35, 10)):
        key = f"tap{k + 1}."
        params.update({key + "level": levels[k] * 100, key + "pan": pans[k] * 100,
                       key + "nudge": nudge, key + "colour": 0, key + "motion": 0})
    result = render(t, params, seconds=2.8)
    left, right = channels(result)
    norm = math.sqrt(sum(g * g for g in levels))
    want = {}
    for k, at in enumerate((6960, 11280, 20700, 24600)):
        angle = math.pi * 0.25 * (1 + pans[k])
        gain = PEAK * math.sqrt(2) * levels[k] / norm
        l, r = gain * math.cos(angle), gain * math.sin(angle)
        for turn in range(5):
            want[at + turn * 24000] = (l, r)
            l, r = r * 0.5, l * 0.5
    for name, ch, side in (("left", left, 0), ("right", right, 1)):
        error = max(abs(ch[at] - expected[side]) for at, expected in want.items())
        t.most(f"{name} levels, nudges, swing and alternating whole patterns", error, 1e-7)
        extra = max(abs(ch[i]) for i in range(max(want) + 1) if i not in want)
        t.near(f"{name} has no other paths around the loop", extra, 0, 0)
    t.near("feedback decay in ms", result.read("decay"), 500 * math.log(0.001) / math.log(0.5), 0.001)


def test_colour(t):
    dark, _ = channels(render(t, {"tap1.colour": -100}))
    thin, _ = channels(render(t, {"tap1.colour": 100}))
    t.most("soft echo loses highs", db(band(dark, 8000)), -26)
    t.least("soft echo keeps lows", db(band(dark, 125)), -0.6)
    t.most("thin echo loses lows", db(band(thin, 125)), -28)
    t.least("thin echo keeps highs", db(band(thin, 8000)), -1)

    # The global filters are inside the return. Each pass must lose as much again.
    for name, hz in (("high_cut", 1600), ("low_cut", 630)):
        x, _ = channels(render(t, {name: hz, "feedback": 50}))
        for lap in (1, 2, 3):
            at = lap * 4800
            amplitude = abs(sum(x[i] * cmath.exp(-1j * math.tau * hz * (i - at) / SR)
                                for i in range(at, at + 2400))) / PEAK
            expected_db = (lap - 1) * db(0.5) + lap * db(math.sqrt(0.5))
            t.near(f"{name} at the corner on pass {lap}", db(amplitude), expected_db, 0.005)


def test_motion(t):
    # A 997 Hz tone reveals both the speed and the absolute phase of a sweep.
    for spread, rate, depth, amount in ((0, 1, 2, 100), (180, 1, 2, -100), (90, 3, 19, 100)):
        r = render(t, {"time": 50, "drift": 0, "rate": rate, "depth": depth, "spread": spread,
                       "tap1.motion": amount}, "sine", seconds=1.2, frequency_hz=997)
        reach = min(depth * 0.001, 0.16 / (math.tau * rate)) * amount / 100
        for c, values in enumerate(channels(r)):
            largest = 0
            for i in range(3100, SR, 7):
                offset = math.sin(math.tau * rate * i / SR + math.radians(c * spread)) * reach
                expected = math.sin(math.tau * 997 * (i / SR - 0.05 - offset))
                largest = max(largest, abs(values[i] / PEAK - expected))
            t.most(f"{rate} Hz motion at {spread} degrees, channel {c + 1}, peak error in dB",
                   db(largest), -100)


def test_splice(t):
    # The intermediate request has to disappear without pulling either audible head.
    moves = [{"at_s": at, "param": "time", "value": ms}
             for at, ms in ((0.2, 51), (0.206, 86), (0.213, 29))]
    for rate in (44100, 48000):
        r = render(t, {"time": 10}, "sine", seconds=0.45, frequency_hz=127,
                   sample_rate=rate, automation=moves)
        x, _ = channels(r)
        start, length = round(0.2 * rate), round(0.024 * rate)

        def blend(tick):
            u = min(1, max(0, (tick + 1) / length))
            return u * u * (3 - 2 * u)

        largest = 0
        for i in range(start - 200, start + 2 * length + 400):
            a, b, c = (math.sin(math.tau * 127 * (i / rate - ms / 1000)) for ms in (10, 51, 29))
            want = a + (b - a) * blend(i - start) + (c - b) * blend(i - start - length)
            largest = max(largest, abs(x[i] / PEAK - want))
        t.most(f"{rate} Hz two consecutive 24 ms splices with no pitch sweep", largest, 1e-6)
        t.near("newest time wins", r.read("span"), 29, 0.001)


def test_return(t):
    left, right = channels(render(t, {"feedback": 50, "blur": 100}))
    for side, x in enumerate((left, right)):
        t.near(f"channel {side + 1} first echo stays sharp", x[4800], PEAK, 1e-7)
        t.ok("no smear ahead of the first return", not any(x[4801:9600]))
        cloud = x[9600:14400]
        t.least("one repeat becomes a field of arrivals", sum(abs(a) > 1e-6 for a in cloud), 800)
        t.near("the field retains the energy of the echo", sum(a * a for a in cloud) / PEAK**2,
               0.25, 0.005)
    t.ok("the two fields differ", left[9600:14400] != right[9600:14400])
    stress = render(t, {"time": 6.25, "feedback": 94, "output": -6}, "sine",
                    seconds=0.45, frequency_hz=160)
    t.within("resonant train reaches a bounded peak in dBFS", stress.read("peak"), -7, -4)
    x, _ = channels(stress)
    t.most("maximum return dies away", max(map(abs, x[-1200:])), 1e-6)
    quiet = render(t, {"time": 2.25, "feedback": 94, "blur": 100, "tap1.motion": 100}, "silence")
    t.silent("no self-excitation", quiet.read("peak"))


def phrase(path):
    # A plucked chord on the left and a moving top voice on the right, with rests.
    data = bytearray()
    for i in range(SR * 2):
        n = i % SR
        t = n / SR
        envelope = max(0, min(1, t / 0.003, (0.42 - t) / 0.015))
        a = 0.18 * math.sin(math.tau * 220 * t) + 0.15 * math.sin(math.tau * 330 * t)
        b = 0.19 * math.sin(math.tau * (494 if i < SR else 523) * t)
        data.extend(struct.pack("<hh", round(a * envelope * 32767), round(b * envelope * 32767)))
    with wave.open(str(path), "wb") as sink:
        sink.setparams((2, 2, SR, 0, "NONE", ""))
        sink.writeframes(data)


def rms(x, start, end):
    values = x[round(start * SR):round(end * SR)]
    return math.sqrt(sum(z * z for z in values) / len(values))


def test_music(t):
    path = t.sandbox.work / "phrase.wav"
    phrase(path)
    plain, ducked = [channels(render(t, {"time": 255, "duck": amount}, "file",
                                      audio_file=str(path))) for amount in (0, 18)]
    for dry, wet in zip(plain, ducked):
        loss = db(rms(wet, 0.29, 0.4) / rms(dry, 0.29, 0.4))
        recovery = db(rms(wet, 0.62, 0.65) / rms(dry, 0.62, 0.65))
        t.most("echo leaves room for the player in dB", loss, -14)
        t.least("echo comes forward in the gap in dB", recovery, -5)
    t.ok("one detector follows the louder side",
         abs(rms(ducked[0], 0.34, 0.36) / rms(plain[0], 0.34, 0.36)
             - rms(ducked[1], 0.34, 0.36) / rms(plain[1], 0.34, 0.36)) < 0.01)

    # Exercise real factory settings on the same performance, including the wet-only patches.
    for name in ("Two Takes", "Glass Chorus", "Flutter Vibrato", "Swing Bridge",
                 "Crystal Rattle", "Watercolour Send"):
        steps = [{"command": "plugin.load", "args": {"plugin": t.plugin}, "as": "fx"},
                 {"command": "preset.load", "args": {"instance": "${fx.instance}", "name": name,
                                                     "source": "factory"}},
                 {"command": "render", "args": {"audio_file": str(path), "tempo": 135, "tail_s": 2}}]
        result = t.sandbox.exec({"batch": {"steps": steps}})["results"][-1]
        t.within(f"{name} on a stereo phrase, peak in dBFS", result["peak_dbfs"], -24, -1)
        t.near(f"{name} stays aligned", result["latency_samples"], 0, 0)


def test_brush(t):
    def point(x, y, action="click", **flags):
        return {"action": action, "x": x, "y": y, **flags}

    # Two events a whole board apart still draw a continuous descending line.
    blank = {"steps": 16, **{f"tap{k}.level": 0 for k in range(1, 17)}}
    stroke = [point(154, 131, "press"), point(930, 251, "move"), point(930, 251, "release"),
              point(361, 160, alt=True)]
    values = t.preview(stroke, patch={"params": blank})
    error = max(abs(values.get(f"tap{k}.level", 0) - (0 if k == 5 else (16 - k) * 100 / 15))
                for k in range(1, 17))
    t.most("one fast stroke and one erased tap, largest error in percent", error, 1e-7)

    # Paint a whole tap, wrap it to the end, clear and recall.
    move = [point(180, 191), point(180.625, 272, "drag", to_x=206.4375, to_y=272),
            point(180, 306), point(180, 350), point(180, 426),
            point(827, 450), point(920, 450), point(920, 450)]
    values = t.preview(move, patch={"params": {"steps": 8, "tap8.level": 0}})
    for lane, value in (("level", 50), ("nudge", 25), ("pan", 100), ("colour", 100), ("motion", -100)):
        t.near(f"rotated echo keeps {lane}", values.get(f"tap8.{lane}", 0), value, 1e-7)

    gestures = [point(321, 45), point(490, 45), point(715.5, 55), point(842, 545, "wheel", steps=-2)]
    values = t.preview(gestures, patch={"params": {"steps": 16, "time": 1, "mix": 20}})
    t.ok("switch to Free", values.get("sync") is False)
    t.near("step out of the minimum cycle in one click", values.get("time", 0), 17, 1e-7)
    t.near("swing track follows the click", values.get("swing", 0), 16.5, 1e-7)
    t.near("wheel trims the mix", values.get("mix", 0), 14, 1e-7)


def check(t):
    test_time(t)
    test_pattern(t)
    test_colour(t)
    test_motion(t)
    test_splice(t)
    test_return(t)
    test_music(t)
    test_brush(t)
