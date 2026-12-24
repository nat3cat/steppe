# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Concert pitch, brass registers, mutes, wind, phrasing and independent players."""

import cmath
import math
import statistics

from harness import note
from sound import db, read_float, rms


def hz(key):
    return 440 * 2 ** ((key - 69) / 12)


class Take:
    def __init__(self, path):
        self.rate, channels, samples = read_float(path)
        if channels != 2:
            raise ValueError("Expected a stereo brass render")
        self.left, self.right = samples[::2], samples[1::2]

    def clip(self, start, end):
        return self.left[round(start * self.rate):round(end * self.rate)]

    def level(self, start, end):
        return db(rms(self.clip(start, end)))

    def edge(self, start, end):
        # Frequency of a sine with this ratio of first difference to level.
        samples = self.clip(start, end)
        dx = rms([x - y for x, y in zip(samples, samples[1:])])
        return self.rate * math.asin(min(1, 0.5 * dx / rms(samples))) / math.pi

    def partial(self, frequency, start, duration=0.08):
        # Demodulate in absolute time. A steady in-tune mode stands still.
        first = round(start * self.rate)
        n = round(duration * self.rate)
        step = cmath.exp(-2j * math.pi * frequency / self.rate)
        phase, value = step ** first, 0j
        for i, sample in enumerate(self.left[first:first + n]):
            u = i / (n - 1)
            value += sample * u * (1.0 - u) * phase
            phase *= step
        return value * 12 / n

    def band(self, key, start):
        return db(abs(self.partial(hz(key), start)))

    def tuning(self, key, start):
        # A low horn can have an almost absent fundamental. Follow the
        # strongest slot and divide its phase drift by harmonic number.
        f = hz(key)
        h = max(range(1, 9), key=lambda k: abs(self.partial(f * k, start)))
        z = [self.partial(f * h, start + j * 0.04) for j in range(7)]
        turns = [cmath.phase(b * a.conjugate()) / (2 * math.pi) for a, b in zip(z, z[1:])]
        return 1200 * math.log2(1 + statistics.median(turns) / (0.04 * f * h))

    def moving_pitch(self, key, start):
        # A shorter phase interval follows the lip catch or a falling
        # slide. Take the median of the three strongest modes.
        peaks = []
        for h in range(1, 9):
            f = hz(key) * h
            a = self.partial(f, start, 0.034)
            b = self.partial(f, start + 0.012, 0.034)
            change = cmath.phase(b * a.conjugate()) / (2 * math.pi * 0.012)
            peaks.append((min(abs(a), abs(b)), 1200 * math.log2(1 + change / f)))
        return statistics.median(value for _, value in sorted(peaks, reverse=True)[:3])

    def separation(self):
        side = rms([x - y for x, y in zip(self.left, self.right)])
        mid = rms([x + y for x, y in zip(self.left, self.right)])
        return db(side / mid)


def record(t, params, notes=None, rate=48000, **args):
    notes = notes or [note(60, 0.8, length=1.55)]
    end = max(n["start_s"] + n["length_s"] for n in notes)
    result = t.dsp(clean=True, notes=notes, signals=["notes"], seconds=end + 0.25,
                   patch={"params": {"hall": 0, **params}}, sample_rate=rate, save=True, **args)
    return Take(result.sig["path"])


def register(t):
    bright = {}
    for instrument in ("tuba", "horn", "trombone", "trumpet"):
        # Same concert C on all four, on each side of the pressure knee.
        seq = [note(60, 0.25, length=0.83), note(60, 0.9, 1.1, 0.85)]
        x = record(t, {"instrument": instrument}, seq)
        t.within(f"{instrument} soft C4 in cents", x.tuning(60, 0.4), -7, 7)
        t.within(f"{instrument} hard C4 in cents", x.tuning(60, 1.49), -7, 7)
        t.within(f"{instrument} dynamic range", x.level(1.46, 1.86) - x.level(0.36, 0.76), 12, 22)
        bright[instrument] = x.edge(1.46, 1.86)
    t.rising("Same pitch, progressively brighter bells", bright)
    t.within("Round tuba", bright["tuba"], 255, 415)
    t.within("Horn carries a strong second mode", bright["horn"], 425, 675)
    t.within("Trombone ring", bright["trombone"], 700, 1090)
    t.within("Trumpet edge", bright["trumpet"], 1120, 1730)
    for instrument, key, rate in (("tuba", 34, 22050), ("horn", 46, 44100),
                                  ("trombone", 46, 96000), ("trumpet", 77, 384000)):
        x = record(t, {"instrument": instrument}, [note(key, 0.79, length=0.93)], rate)
        t.within(f"{instrument} key {key} at {rate} Hz, cents", x.tuning(key, 0.47), -8, 8)

    # A hard, bright C6 at a low session rate. Modes 11 to 13 would
    # fold back between audible harmonics if the moving cutoff failed.
    pure = record(t, {"mute": "wah", "motion": 0, "vibrato": 0, "air": 0},
                  [note(84, 0.93, length=1.43)], 22050)
    frequency = hz(84) * 2 ** (pure.tuning(84, 0.72) / 1200)
    fold = max(abs(pure.partial(pure.rate - n * frequency, 0.76, 0.24)) for n in (11, 12, 13))
    t.under("Folded modes below the top C, dB relative to the note", db(fold) - pure.level(0.76, 1), -60)

    seq = [note(60, 0.81, length=0.93), note(60, 0.81, 1.17, 0.79)]
    original = record(t, {}, seq)
    switched = record(t, {}, seq, automation=[
        {"param": "instrument", "at_s": 0.31, "value": "tuba"},
        {"param": "players", "at_s": 0.49, "value": "section"}])
    t.ok("The trumpet already sounding keeps its exact tone",
         original.clip(0.6, 0.86) == switched.clip(0.6, 0.86))
    t.under("The next key has the tuba's round attack", switched.edge(1.6, 1.86), 410)
    t.over("The other chairs joined it", switched.separation(), -32)


def player(t):
    wind_only = record(t, {"touch": 0, "motion": 0},
                       [note(60, 0.14, length=0.84), note(60, 0.99, 1.1, 0.87)])
    t.near("At zero touch, pressure sets the level for both velocities",
           wind_only.level(0.43, 0.78), wind_only.level(1.53, 1.88), 0.4)
    soft = record(t, {"tongue": 0})
    hard = record(t, {"tongue": 100})
    t.over("Tongue gives a firmer entry", hard.level(0, 0.045) - soft.level(0, 0.045), 6)
    t.near("Both settle to the same level", hard.level(0.7, 1.2), soft.level(0.7, 1.2), 0.5)
    dark = record(t, {"buzz": 0})
    bright = record(t, {"buzz": 100})
    t.over("Buzz sharpens the pressure front", bright.edge(0.7, 1.2) / dark.edge(0.7, 1.2), 1.55)
    t.near("Buzz preserves power", bright.level(0.7, 1.2), dark.level(0.7, 1.2), 0.35)
    dry = record(t, {"air": 0})
    wet = record(t, {"air": 100})
    wind = [x - y for x, y in zip(wet.left, dry.left)]
    t.within("Air relative to the pitched note", db(rms(wind) / rms(dry.left)), -29, -14)
    t.over("Wind front at tongue release", db(rms(wind[:2400]) / rms(wind[24000:48000])), 7)
    # Start at the loud end. The click detector compares against that
    # initial pressure held throughout the same phrase.
    swell = record(t, {"breath": 92, "touch": 0},
                   automation=[{"param": "breath", "at_s": 0.49, "value": 18},
                               {"param": "breath", "at_s": 1.08, "value": 92}])
    t.over("Reduce the wind on a held key", swell.level(0.23, 0.45) - swell.level(0.73, 1.0), 14)
    t.over("Restore full breath without retonguing", swell.level(1.3, 1.49) - swell.level(0.73, 1.0), 14)
    t.over("Upper modes bloom again", swell.edge(1.3, 1.49) / swell.edge(0.73, 1.0), 1.8)

    for vib in (0, 30):
        x = record(t, {"vibrato": vib, "motion": 0}, [note(69, length=1.5)])
        z = [x.partial(440, 0.43 + 0.02 * i, 0.036) for i in range(41)]
        excursion = statistics.pstdev(cmath.phase(b * a.conjugate()) / (2 * math.pi * 0.02)
                                     for a, b in zip(z, z[1:]))
        if vib:
            t.within("Developed vibrato at A4, Hz rms", excursion, 3.5, 6.5)
        else:
            t.under("Steady lip with both controls down", excursion, 0.45)
    flutter = record(t, {"flutter": 100, "motion": 0})
    beats = [rms(flutter.clip(0.4 + i * 0.005, 0.412 + i * 0.005)) for i in range(200)]
    t.over("Flutter tongue breaks up the supply", statistics.pstdev(beats) / statistics.mean(beats), 0.085)
    bass = record(t, {"instrument": "tuba", "flutter": 100}, [note(34, length=1.6)])
    pulses = [rms(bass.clip(0.4 + i * 0.004, 0.417 + i * 0.004)) for i in range(250)]
    # Even a long pipe must follow the tongue's rapid interruptions.
    depth = max(2 * abs(sum(x * cmath.exp(-2j * math.pi * i * f / 250)
                            for i, x in enumerate(pulses))) / sum(pulses) for f in range(19, 27))
    t.over("Tuba tongue roll around 22 Hz", depth, 0.17)

    for velocity, low, high in ((0.66, 35, 42), (0.92, 41, 47)):
        x = record(t, {"instrument": "trombone", "buzz": 83, "flutter": 96, "hall": 18},
                   [note(53, velocity, length=1.48)])
        pulse = [rms(x.clip(0.3 + i * 0.002, 0.308 + i * 0.002)) for i in range(500)]
        energy = {f: 2 * abs(sum(v * cmath.exp(-2j * math.pi * i * f / 500)
                                 for i, v in enumerate(pulse))) / sum(pulse) for f in range(15, 51)}
        rate = max(energy, key=energy.get)
        t.within(f"Growl rate at velocity {velocity}", rate, low, high)
        t.over(f"The growl modulates the wind at {rate} Hz", energy[rate], 0.12)


def entrances(t):
    gentle = record(t, {}, [note(60, 0.25, length=0.66)])
    bold = record(t, {}, [note(60, 0.9, length=0.66)])
    t.within("A hard low trumpet catches below pitch", bold.moving_pitch(60, 0.02), -75, -25)
    t.over("Blow gently into the same note for a shallower dip",
           gentle.moving_pitch(60, 0.02) - bold.moving_pitch(60, 0.02), 23)
    t.within("The trumpet settles", bold.moving_pitch(60, 0.2), -13, 13)
    horn = record(t, {"instrument": "horn"}, [note(46, 0.9, length=0.66)])
    t.over("The horn bends after the first air reaches the bell",
           horn.moving_pitch(46, 0.005) - horn.moving_pitch(46, 0.07), 10)
    t.within("The horn comes back to pitch", horn.moving_pitch(46, 0.2), -14, 14)
    low = record(t, {"instrument": "trombone"}, [note(37, 0.9, length=0.66)])
    t.within("Lip catch at the foot of the slide", low.moving_pitch(37, 0.02), -80, -18)


def mutes(t):
    straight = record(t, {"mute": "straight"})
    wah = record(t, {"mute": "wah"})
    stopped = record(t, {"instrument": "horn", "mute": "stopped"})
    plain = record(t, {"instrument": "horn"})
    t.over("Straight mute's high ring", straight.edge(0.65, 1.2), 1950)
    t.over("Wah retains the low leak", wah.band(60, 0.6) - straight.band(60, 0.6), 17)
    t.over("Stopped horn carries more edge", stopped.edge(0.65, 1.2) / plain.edge(0.65, 1.2), 1.42)
    closed = record(t, {"mute": "wah", "opening": 0})
    opened = record(t, {"mute": "wah", "opening": 100})
    t.over("The hand shifts the resonant band", opened.edge(0.6, 1.2) / closed.edge(0.6, 1.2), 2.3)


def phrasing(t):
    short = record(t, {"articulation": "staccato"})
    t.over("Staccato speaks", short.level(0.05, 0.16), -30)
    t.silent("Staccato finishes with the key still down", short.level(0.6, 1.42))
    longer = record(t, {"articulation": "staccato", "length": 260})
    t.over("Length gives a broad detached stroke", longer.level(0.3, 0.36), -36)
    clipped = record(t, {"articulation": "staccato", "length": 260}, [note(60, 0.8, length=0.13)])
    t.under("Lift early to cut the longer stroke", clipped.level(0.3, 0.36), -72)
    sustained = record(t, {})
    accent = record(t, {"articulation": "marcato"})
    t.over("Marcato leans on the front", accent.level(0.02, 0.12) - sustained.level(0.02, 0.12), 2.4)
    t.near("Marcato still sustains", accent.level(1.0, 1.4), sustained.level(1.0, 1.4), 1)
    t.within("Marcato settles back to the open tone",
             accent.edge(1.0, 1.4) / sustained.edge(1.0, 1.4), 0.94, 1.06)
    swell = record(t, {"articulation": "swell", "swell": 960})
    t.over("Swell reaches full wind", swell.level(1.1, 1.4) - swell.level(0.12, 0.23), 12)
    second = record(t, {"instrument": "trombone", "articulation": "swell", "breath": 82, "touch": 0},
                    [note(53, 0.8, length=2.43)],
                    automation=[{"param": "breath", "at_s": 0.94, "value": 0},
                                {"param": "breath", "at_s": 1.53, "value": 82}])
    t.under("The held key can go quiet between breaths", second.level(1.32, 1.44), -115)
    t.near("A new breath starts a fresh swell", second.level(1.69, 1.765), second.level(0.16, 0.235), 3)
    t.over("The second breath fills the bell", second.level(2.20, 2.275) - second.level(1.69, 1.765), 11)

    seq = [note(60, 0.74, length=1.35), note(67, 0.75, 0.4, 0.57)]
    together = record(t, {"glide": 350}, seq)
    t.ok("A chord starts in tune even with a long slur set",
         together.left == record(t, {"glide": 0}, seq).left)
    separated = [note(60, length=.28), note(67, start=.51, length=.46)]
    isolated = record(t, {"articulation": "legato", "glide": 350}, separated)
    t.ok("A new breath in Legato starts at the played pitch",
         isolated.left == record(t, {"articulation": "legato", "glide": 0}, separated).left)
    slide = record(t, {"articulation": "legato", "glide": 139}, seq)
    quick = record(t, {"articulation": "legato", "glide": 7}, seq)
    t.over("A slow slur crosses Eb4", slide.band(63, 0.42) - quick.band(63, 0.42), 13)
    t.over("Only the newer key sings", slide.band(67, 0.75) - slide.band(60, 0.75), 22)
    t.over("Return to the held key", slide.band(60, 1.19) - slide.band(67, 1.19), 22)
    t.over("No hole at the valve change", slide.level(0.41, 0.46) - slide.level(0.25, 0.32), -6)
    fall = record(t, {"articulation": "fall", "release": 204}, [note(69, 0.73, length=0.83)])
    t.over("The released A falls to G", fall.band(67, 1.04) - fall.band(69, 1.04), 10)
    dip = record(t, {"instrument": "trombone", "articulation": "fall", "release": 176,
                     "buzz": 88, "hall": 12}, [note(46, 0.88, length=0.235)])
    t.within("Hold the air as the slide starts to move",
             dip.level(0.32, 0.36) - dip.level(0.16, 0.22), -5, 0)
    t.within("The slide has dropped roughly a semitone", dip.moving_pitch(46, 0.36), -150, -71)
    t.under("The air cuts off at the end of the fall",
            dip.level(0.52, 0.56) - dip.level(0.16, 0.22), -20)
    slow = record(t, {"instrument": "trombone", "articulation": "fall", "release": 176, "buzz": 88},
                  [note(53, 0.88, length=0.235)],
                  automation=[{"param": "release", "at_s": 0.356, "value": 590}])
    t.over("Slowing an ongoing fall keeps the slide moving down",
           slow.moving_pitch(53, 0.32) - slow.moving_pitch(53, 0.39), 22)
    linger = record(t, {"release": 535})
    t.over("A slow release lets wind through well after the lift",
           linger.level(1.7, 1.77) - sustained.level(1.7, 1.77), 18)


def slides(t):
    tune = {"instrument": "trombone", "articulation": "lyrical"}
    notes = [note(53, 0.54, length=2.1)]
    concert = record(t, tune, notes)
    close = record(t, {**tune, "tenor": "bandstand"}, notes)
    t.over("The concert line takes a breath to fill the bell",
           concert.level(1.12, 1.4) - concert.level(.18, .3), 10)
    t.over("The small tenor lets go after the accent",
           close.level(.32, .48) - close.level(1.74, 1.94), 3)
    faster = record(t, {**tune, "swell": 390}, notes)
    t.over("Swell Time can bring the crest forward",
           faster.level(.38, .5) - concert.level(.38, .5), 4)
    changed = record(t, tune, notes, automation=[{"param": "tenor", "at_s": .17, "value": "bandstand"}])
    t.ok("Changing the slide leaves the sounding player alone", changed.left == concert.left)
    notes = [note(48, .6, length=.85), note(48, .96, 1.0, .85)]
    close = record(t, {**tune, "tenor": "bandstand", "articulation": "staccato"}, notes)
    t.over("The middle layer carries a long, detached stroke", close.level(.32, .38), -46)
    t.under("The louder layer stops sooner", close.level(1.36, 1.42), -66)
    close = record(t, {"instrument": "trombone", "tenor": "bandstand",
                       "articulation": "staccato", "touch": 0, "breath": 98},
                   [note(48, .6, length=.85)],
                   automation=[{"param": "breath", "at_s": .30, "value": 60}])
    t.under("Easing off cannot reopen an ended stroke", close.level(.34, .42), -65)


def controller(t):
    # Open the lips and bend a held C up to D.
    events = [(0, 0xb0, 2, 0), (0, 0x90, 60, 96), (200, 0xb0, 2, 40), (400, 0xb0, 2, 90),
              (600, 0xb0, 2, 127), (800, 0xe0, 127, 127), (1000, 0x80, 60, 0)]
    x = Take(t.midi(events, preset="Breath Controller", seconds=1.3)["path"])
    t.silent("CC2 down closes the lip", x.level(0.02, 0.19))
    t.rising("Blow into a sounding note", {cc: x.level(0.29 + 0.2 * i, 0.39 + 0.2 * i)
                                           for i, cc in enumerate((40, 90, 127))})
    t.over("Pitch bend reaches D4", x.band(62, 0.905) - x.band(60, 0.905), 8)


def longest_fall(t):
    # The hall still gets fresh sound for nearly two seconds after key up.
    keys = range(29, 41)
    events = [(0, 0x90, k, 127) for k in keys] + [(1000, 0x80, k, 0) for k in keys]
    params = {"instrument": "tuba", "mute": "wah", "articulation": "fall", "players": "section",
              "breath": 100, "release": 620, "air": 100, "buzz": 100, "level": 6, "hall": 100}
    result = t.midi(events, params, seconds=1, tail_s=8)
    t.over("The last low modes can ring beyond four seconds", result["tail_s"], 4)
    t.under("The hall goes quiet within the declared tail", result["tail_s"], 4.5)


def editor(t):
    # Select a slurred, muted pair and edit the control the phrase reveals.
    edits = t.preview([{"action": "click", "x": 78, "y": 163},
                       {"action": "click", "x": 553, "y": 26},
                       {"action": "click", "x": 341, "y": 349},
                       {"action": "click", "x": 535, "y": 346},
                       {"action": "click", "x": 379, "y": 527},
                       {"action": "drag", "x": 858, "y": 176, "to_x": 858, "to_y": 125},
                       {"action": "drag", "x": 131, "y": 446, "to_x": 131, "to_y": 480},
                       {"action": "drag", "x": 285, "y": 633, "to_x": 335, "to_y": 611}])
    for key, value in (("instrument", "horn"), ("players", "pair"),
                       ("mute", "stopped"), ("articulation", "legato")):
        t.ok(f"Choose {value}", edits.get(key) == value, edits.get(key))
    t.within("Slur time from the strip", edits["glide"], 100, 110)
    t.within("Turn up the wind", edits["breath"], 89, 92)
    t.within("Soften the buzz", edits["buzz"], 28, 31)
    edits = t.preview([{"action": "click", "x": 674, "y": 346},
                       {"action": "click", "x": 157, "y": 526}])
    t.within("Staccato reveals Length in place of Release", edits["length"], 223, 227)
    edits = t.preview([{"action": "click", "x": 78, "y": 202},
                       {"action": "click", "x": 294, "y": 289},
                       {"action": "click", "x": 905, "y": 346},
                       {"action": "click", "x": 397, "y": 526}])
    t.ok("Choose the smaller bell on the slide", edits.get("tenor") == "bandstand", edits)
    t.ok("Play the lyrical breath", edits.get("articulation") == "lyrical", edits)
    t.over("Lyrical reveals the time strip", edits["swell"], 1800)
    for kind, x, y in (("trumpet", 675, 161), ("horn", 622, 165),
                       ("trombone", 565, 154), ("tuba", 416, 109)):
        edits = t.preview([{"action": "drag", "x": x, "y": y, "to_x": x + 57, "to_y": y}],
                          patch={"params": {"instrument": kind, "mute": "wah"}})
        t.within(f"Drag the {kind} bell to open the hand", edits["opening"], 85, 88)


def check(t):
    basic = t.dsp(signals=["notes", "silence", "note"], clean=True)
    t.near("No latency", basic["latency"], 0, 0)
    t.silent("Quiet before a note", basic.read("peak", 1))
    t.pitch("Concert A with the natural attack", basic.read("pitch", 2), 440)
    t.within("Tail clears after the phrase", basic.read("release"), 400, 1800)
    register(t)
    entrances(t)
    player(t)
    mutes(t)
    phrasing(t)
    slides(t)
    controller(t)
    longest_fall(t)
    solo = record(t, {})
    t.silent("Solo at the centre of the dry stage", solo.separation())
    for setting in ("pair", "section"):
        desk = record(t, {"players": setting})
        t.within(f"{setting} has independent players", desk.separation(), -24, -6)
    room = record(t, {"hall": 75})
    t.over("A chamber hangs after the dry release", room.level(2.0, 2.2) - solo.level(2.0, 2.2), 25)
    scale = [note(k, 0.8, i * 0.4, 0.31) for i, k in enumerate((55, 57, 60, 62, 65))]
    front = record(t, {"hall": 33}, scale)
    back = record(t, {"instrument": "horn", "hall": 33}, scale)
    t.over("A backward bell throws more sound to the sides", back.separation() - front.separation(), 1.3)
    t.within("The horn still projects to the centre", back.separation(), -10, -4)
    attacks = record(t, {"articulation": "staccato"},
                     [note(65, 0.8, length=0.4), note(65, 0.8, 0.6, 0.4)])
    a, b = attacks.clip(0, 0.3), attacks.clip(0.6, 0.9)
    t.over("New attack on the same key", rms([v - w for v, w in zip(a, b)]) / rms(a), 0.4)
    cluster = [note(34 + 2 * i, 0.88, i * 0.03, 0.65) for i in range(19)]
    result = t.dsp(clean=True, signals=["notes"], seconds=1.5, notes=cluster,
                   patch={"params": {"players": "section", "articulation": "marcato"}})
    t.under("Dense, stolen section notes keep headroom", result.read("peak"), 0)
