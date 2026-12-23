# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Cavern's travelling fronts, stereo density, decay in three bands and response to a phrase."""

import array
import cmath
import math
import sys
import wave

from sound import read_float


RATE = 48000


def saved(result):
    _, channels, values = read_float(result.sig["path"])
    if channels != 2:
        raise ValueError("Expected stereo audio")
    return values[::2], values[1::2]


def impulse(t, rate=RATE, **patch):
    params = {"mix": 100, "pre_delay": 0, **patch}
    result = t.dsp(signals=["impulse"], save=True, clean=True, seconds=1.2, level_db=-3,
                   sample_rate=rate, patch={"params": params})
    return saved(result), result


def energy(x):
    return sum(v * v for v in x)


def energy_time(pair, fraction):
    """Seconds to receive this fraction of the reflected energy."""
    l, r = pair
    remaining = fraction * (energy(l) + energy(r))
    for i, (a, b) in enumerate(zip(l, r)):
        remaining -= a * a + b * b
        if remaining <= 0:
            return i / RATE
    raise ValueError("no energy")


def bandpass(channel, hz):
    """One octave around hz. Repeat to keep other bands' longer tails out."""
    w = 2 * math.pi * hz / RATE
    alpha = math.sin(w) / (2 * math.sqrt(2))
    c = alpha / (1 + alpha)
    a = 2 * math.cos(w) / (1 + alpha)
    b = (1 - alpha) / (1 + alpha)
    out = []
    x1 = x2 = y1 = y2 = 0.0
    for x in channel:
        y = c * (x - x2) + a * y1 - b * y2
        x2, x1, y2, y1 = x1, x, y1, y
        out.append(y)
    return out


def decay_time(pair, hz=None):
    """Fit the slope of Schroeder's backward energy integral from -5 to -35 dB."""
    if hz is not None:
        pair = [bandpass(bandpass(x, hz), hz) for x in pair]
    l, r = pair
    step = RATE // 200
    levels = []
    total = 0
    for i in range((len(l) - 1) // step * step, -1, -step):
        total += energy(l[i:i + step]) + energy(r[i:i + step])
        levels.append((i / RATE, 10 * math.log10(max(total, 1e-40))))
    start = levels[-1][1]
    fit = [(x, y) for x, y in levels if start - 35 <= y <= start - 5]
    mean = sum(x for x, y in fit) / len(fit)
    slope = sum((x - mean) * y for x, y in fit) / sum((x - mean)**2 for x, y in fit)
    return -60 / slope


def fft(x):
    """Radix two. The response suite runs on a stock Python installation."""
    if len(x) == 1:
        return x
    even = fft(x[::2])
    odd = fft(x[1::2])
    step = cmath.exp(-2j * math.pi / len(x))
    phase = 1
    for k, v in enumerate(odd):
        x[k] = even[k] + phase * v
        x[k + len(odd)] = even[k] - phase * v
        phase *= step
    return x


def strongest_echo(x, first, last):
    """Autocorrelation at *every* lag in the range, including thin, single-sample peaks."""
    n = 1 << (len(x) + last - 1).bit_length()
    spectrum = fft(x + [0.0] * (n - len(x)))
    # Power is even, so either transform direction gives the same ratios.
    ac = fft([abs(v)**2 for v in spectrum])
    return max(abs(v.real) for v in ac[first:last + 1]) / ac[0].real


def geometry(t):
    for rate in (22050, 44100, 48000, 96000, 384000):
        pair, result = impulse(t, rate, late=0, size=22, pre_delay=31)
        first = min(next(i for i, v in enumerate(x) if v != 0) for x in pair)
        t.near(f"first arrival at {rate} Hz in frames", first,
               rate * (31 + 0.43 + 0.077 * 22 / 0.343) / 1000, 0.5)
        t.near("arrival meter in ms", result.read("arrival"), 1000 * first / rate, 0.001)
        t.near("the dry path has no delay", result["latency"], 0, 0)

    # At full span the first ray has four clear milliseconds in both ears
    # before even the shortest scattered route can arrive.
    wall, _ = impulse(t, late=0, size=56, diffusion=0, low_cut=20)
    starts = [next(i for i, v in enumerate(c) if v != 0) for c in wall]
    t.near("the nearer ear leads by 0.42 ms", starts[1] - starts[0], 20, 1)

    def shadow(hz):
        weights = [cmath.exp(-2j * math.pi * hz * i / RATE) for i in range(RATE // 250)]
        left, right = [abs(sum(w * x for w, x in zip(weights, c[k:k + len(weights)])))
                       for c, k in zip(wall, starts)]
        return 20 * math.log10(right / left)

    t.within("bass wraps around the head at 250 Hz, dB", shadow(250), -1.25, -0.55)
    t.within("the far ear is in shadow at 8 kHz, dB", shadow(8000), -5.5, -4.6)

    tight, _ = impulse(t, late=0, size=4, rise=0)
    broad, _ = impulse(t, late=0, size=36, rise=0)
    shifted, _ = impulse(t, late=0, size=4, pre_delay=40, rise=320)
    t.over("a wider chamber spreads the early energy", energy_time(broad, 0.5) / energy_time(tight, 0.5), 5)
    offset = int(0.040 * RATE)
    t.ok("Pre-delay translates the whole front exactly, and Rise leaves it alone",
         all(x[:RATE // 4] == y[offset:offset + RATE // 4] for x, y in zip(tight, shifted)))

    bare, _ = impulse(t, late=0, diffusion=0)
    soft, _ = impulse(t, late=0, diffusion=100)

    def crest(pair):
        power = sum(energy(x) for x in pair)
        return 20 * math.log10(max(max(map(abs, x)) for x in pair) / math.sqrt(power))

    t.over("diffusion softens the first returns, dB", crest(bare) - crest(soft), 5)

    quick, _ = impulse(t, late=100, rise=0)
    bloom, _ = impulse(t, late=100, rise=260)
    t.over("swell moves the first tenth of the tail in time, s",
           energy_time(bloom, 0.1) - energy_time(quick, 0.1), 0.065)
    t.near("the broader onset keeps the tail's energy, dB",
           10 * math.log10(sum(map(energy, bloom)) / sum(map(energy, quick))), 0, 0.6)


def diffuse(t):
    # With motion stopped and neutral absorption, ringing cannot hide behind
    # pitch changes or a progressive loss of treble.
    pair, _ = impulse(t, late=100, motion=0, decay=1800, air_time=100, bass_time=100)
    t.near("uncoloured T60, seconds", decay_time(pair), 1.8, 0.05)
    short, _ = impulse(t, late=100, motion=0, decay=360, air_time=100, bass_time=100)
    t.near("short room T60, seconds", decay_time(short), 0.36, 0.035)
    t.near("five times the sustain at the same return level, dB",
           10 * math.log10(sum(map(energy, pair)) / sum(map(energy, short))), 0, 0.45)
    l, r = pair
    t.near("left and right energy, dB", 10 * math.log10(energy(l) / energy(r)), 0, 0.55)
    corr = sum(a * b for a, b in zip(l, r)) / math.sqrt(energy(l) * energy(r))
    t.near("wet correlation from a centred source", corr, 0, 0.055)

    # For Gaussian noise 31.73% of samples exceed one standard deviation.
    # Divide out the known decay before measuring density and periodicity.
    for channel, side in zip(pair, ("left", "right")):
        x = [v * math.exp(math.log(1000) * i / (RATE * 1.8))
             for i, v in enumerate(channel[RATE // 12:RATE // 2])]
        power = energy(x)
        rms = math.sqrt(power / len(x))
        density = sum(abs(v) > rms for v in x) / (len(x) * 0.31731)
        t.near(f"{side} normalized echo density", density, 1, 0.055)
        shape = len(x) * sum(v**4 for v in x) / power**2
        t.near(f"{side} kurtosis", shape, 3, 0.22)
        t.under(f"{side} strongest periodic echo relative to zero lag",
                strongest_echo(x, 45, 3900), 0.05)

    coloured, _ = impulse(t, late=100, decay=1800, bass_time=160, bass_corner=400,
                           air_time=33, air_corner=2400, low_cut=30)
    t.within("bass T60 around 125 Hz", decay_time(coloured, 125), 2.35, 2.95)
    t.within("body T60 around 1 kHz", decay_time(coloured, 1000), 1.35, 1.90)
    t.within("air T60 around 8 kHz", decay_time(coloured, 8000), 0.52, 0.82)

    # An interpolating tap sits inside the loop. Even a small loss there
    # can take all the brilliance out of a long, moving tail.
    bright, _ = impulse(t, late=100, motion=70, decay=3200, air_time=100, bass_time=100)
    t.within("motion preserves the presence band at 8 kHz", decay_time(bright, 8000), 3.05, 3.3)
    t.within("the moving paths soften the top at 15 kHz", decay_time(bright, 15000), 2.45, 2.8)


def capture(t):
    # At maximum motion, leaving fractional taps in the loop would slowly
    # turn a held cymbal into a much darker sound, even with loss bypassed.
    params = dict(mix=100, late=100, decay=1000, motion=100, speed=1.7,
                  bass_time=100, air_time=100, high_cut=20000)
    notes = t.dsp(signals=["impulse"], seconds=8, save=True, clean=True, level_db=-3,
                  patch={"params": params},
                  automation=[{"param": "hold", "at_s": 0.25, "value": True},
                              {"param": "hold", "at_s": 6.1, "value": False}])
    pair = saved(notes)

    def power(second, top=False):
        segment = [x[second * RATE:(second + 1) * RATE] for x in pair]
        if top:
            segment = [bandpass(x, 15000) for x in segment]
        return 10 * math.log10(sum(map(energy, segment)))

    t.near("a moving hold keeps the captured energy, dB", power(5) - power(1), 0, 0.4)
    t.near("a moving hold keeps the top octave, dB", power(5, True) - power(1, True), 0, 0.55)
    t.under("the captured sound dies after release, dB", power(7) - power(5), -45)


def phrase(path):
    """A short G minor ninth with staggered entries, then space to breathe."""
    audio = array.array("h")
    for i in range(2 * RATE):
        now = i / RATE
        sample = 0.0
        for key, start in ((43, 0.0), (58, 0.034), (65, 0.084), (69, 0.17), (74, 0.34)):
            age = now - start
            if age < 0 or now > 0.85:
                continue
            phase = 2 * math.pi * 440 * 2**((key - 69) / 12) * age
            env = min(1, age * 450, (0.85 - now) * 95) * math.exp(-1.7 * age)
            sample += env * (math.sin(phase) + 0.24 * math.sin(phase * 2.001))
        audio.append(round(sample * 4350))
    if sys.byteorder != "little":
        audio.byteswap()
    with wave.open(str(path), "wb") as writer:
        writer.setparams((1, 2, RATE, 0, "NONE", "not compressed"))
        writer.writeframes(audio.tobytes())


def music(t):
    source = t.sandbox.work / "chord.wav"
    phrase(source)

    def chord(automation=None, **params):
        extra = {"automation": automation} if automation else {}
        return saved(t.dsp(signals=["file"], seconds=2, save=True, audio_file=str(source), clean=True,
                           patch={"params": {"mix": 100, "decay": 3200, **params}}, **extra))

    plain = chord()
    ducked = chord(duck=12, recovery=85)
    slow = chord(duck=12, recovery=900)

    def level(pair, begin, end):
        return 10 * math.log10(sum(energy(c[round(begin * RATE):round(end * RATE)]) for c in pair))

    t.over("duck leaves the leading notes in front, dB",
           level(plain, 0.3, 0.7) - level(ducked, 0.3, 0.7), 8)
    t.near("fast recovery lets the harmony bloom in the gap, dB",
           level(ducked, 1.45, 1.75) - level(plain, 1.45, 1.75), 0, 0.4)
    t.over("a slow recovery still holds it down there, dB",
           level(ducked, 1.45, 1.75) - level(slow, 1.45, 1.75), 5)

    thin = chord(low_cut=1000)
    t.over("filtering the send removes the body of this chord, dB",
           level(plain, 0.2, 0.8) - level(thin, 0.2, 0.8), 11)
    changed = chord(automation=[{"param": "low_cut", "at_s": 1.2, "value": 1000},
                                {"param": "high_cut", "at_s": 1.3, "value": 1100}])
    t.ok("moving either cut after the chord leaves the existing tail alone",
         all(a[RATE:2 * RATE] == b[RATE:2 * RATE] for a, b in zip(plain, changed)))

    def tone(motion):
        result = t.dsp(signals=["sine"], save=True, clean=True, frequency_hz=400, seconds=2.0, level_db=-20,
                       patch={"params": {"mix": 100, "decay": 560, "motion": motion, "speed": 0.7}})
        # A held 400 Hz note repeats every 120 frames in a still chamber.
        x = saved(result)[0][RATE:2 * RATE]
        return math.sqrt(sum((a - b)**2 for a, b in zip(x, x[120:])) / energy(x))

    t.under("the still tail adds no measurable vibrato", tone(0), 0.00002)
    t.within("motion moves the sustained note smoothly", tone(86), 0.003, 0.18)

    changes = [("size", 45), ("pre_delay", 110), ("size", 3), ("rise", 301),
               ("decay", 250), ("air_time", 12), ("motion", 82), ("trim", -19),
               ("hold", True), ("hold", False), ("mix", 0)]
    sequence = [{"param": key, "at_s": 0.37 + 0.019 * i, "value": value}
                for i, (key, value) in enumerate(changes)]
    moving = t.dsp(signals=["sine"], frequency_hz=70, seconds=1.1, level_db=-15, clean=True,
                   patch={"params": {"mix": 65}}, automation=sequence)
    t.under("no large sample step through repeated changes",
            moving.sig["automation"]["excess_step"], 0.008)


def editor(t):
    def click(x, y):
        return {"action": "click", "x": x, "y": y}

    def keys(*names):
        return [{"action": "key", "key": name} for name in names]

    # Start on the light, then drag it one octave right and up. Move the
    # bass point to a new corner and time without moving the air point.
    places = t.preview([
        {"action": "drag", "x": 342, "y": 176,
         "to_x": 342 + 517 / math.log2(24 / 0.18), "to_y": 176 - 211 / math.log2(56 / 2)},
        click(76 + 520 * math.log(350 / 20, 1000), 442 + 91 * (1 - 1.65 / 2)),
        click(745, 208), click(881, 28)])
    t.near("the light sets decay in ms", places["decay"], 4500, 0.01)
    t.near("the light sets span in m", places["size"], 28, 0.0001)
    t.near("the bass point sets corner in Hz", places["bass_corner"], 350, 0.01)
    t.near("the bass point sets time in percent", places["bass_time"], 165, 0.01)
    t.ok("the air point stayed put", "air_corner" not in places and "air_time" not in places)
    t.ok("Wet and Hold each take one press", places["mix"] == 100 and places["hold"])

    edits = t.preview([click(158, 359), *keys("3", ".", "8", "7", "Enter"),
                       click(897, 354), *keys("-", "4", ".", "7", "5", "Enter"),
                       click(867, 487), *keys("0", ".", "4", "Escape")])
    t.near("Decay entry takes seconds", edits["decay"], 3870, 0.001)
    t.near("signed Trim entry", edits["trim"], -4.75, 0.0001)
    t.ok("cancelled typing made no edits", "speed" not in edits)

    aligned = t.preview([click(315, 363), *keys("2", "1", "Enter"),
                         click(563, 363), *keys("3", "1", ".", "2", "5", "Enter")])
    t.near("placing the first echo keeps the chosen size", aligned["size"], 21, 0.001)
    t.near("timing the first echo subtracts the distance to the wall",
           aligned["pre_delay"], 31.25 - 0.43 - 0.077 * 21 / 0.343, 0.001)
    nudged = t.preview([click(158, 359), *keys("Tab", "Tab", "Right"),
                        {"action": "key", "key": "Down", "shift": True}], seconds=0.1)
    t.near("the first echo moves a millisecond then backs up one frame",
           nudged["pre_delay"], 15 - 1000 / RATE, 0.00001)


def check(t):
    empty = t.dsp(signals=["silence"], clean=True, patch={"params": {"mix": 100, "decay": 24000}})
    t.silent("an empty chamber stays silent", empty.read("peak"))
    geometry(t)
    diffuse(t)
    capture(t)
    music(t)
    editor(t)
