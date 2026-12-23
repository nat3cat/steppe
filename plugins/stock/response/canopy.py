# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Test the pitches, players and strokes a keyboardist hears, including transitions."""

import cmath
import math
import statistics

from harness import note
from sound import read_float


def power(samples):
    return sum(s * s for s in samples) / len(samples)


def db(ratio):
    return 10 * math.log10(max(1e-22, ratio))


def level(samples):
    return db(power(samples))


def brilliance(samples):
    """First-difference energy relative to the note's own energy, in dB."""
    return level([x - y for x, y in zip(samples, samples[1:])]) - level(samples)


def wave(path, seconds, side=False):
    rate, channels, samples = read_float(path)
    if channels != 2:
        raise ValueError("Expected a stereo string render")
    samples = samples[:2 * round(seconds * rate)]
    sign = -1 if side else 1
    return [(l + sign * r) * .5 for l, r in zip(samples[::2], samples[1::2])]


def pick(samples, rate, hz):
    """Complex amplitude at one frequency. Window to reject nearby harmonics."""
    angle = math.tau * hz / rate
    scale = math.tau / len(samples)
    return sum(s * (1 - math.cos(scale * i)) * cmath.exp(-1j * angle * i)
               for i, s in enumerate(samples)) / len(samples)


def pitch(samples, rate, hz):
    """Measure the phase advance relative to the nominal fundamental."""
    size = len(samples) // 2
    first = pick(samples[:size], rate, hz)
    last = pick(samples[size:size * 2], rate, hz)
    advance = last * first.conjugate() * cmath.exp(-1j * math.tau * hz * size / rate)
    cents = 1200 * math.log2(1 + cmath.phase(advance) * rate / (math.tau * size * hz))
    # Add powers separately so a decaying pluck retains its fundamental
    # even when the second window is much quieter than the first.
    return cents, db(abs(first) ** 2 + abs(last) ** 2) - level(samples)


def main_rate(curve, rate, start, end):
    mean = statistics.mean(curve)
    centered = [x - mean for x in curve]
    return max((i * .2 for i in range(5 * start, 5 * end)),
               key=lambda hz: abs(pick(centered, rate, hz)))


def check(t):
    baseline = dict(room=0, players="solo", vibrato=0, scatter=0, attack=48)

    def play(notes, seconds, rate=44100, automation=None, **params):
        r = t.dsp(clean=True, signals=["notes"], notes=notes, sample_rate=rate, seconds=seconds,
                  patch={"params": {**baseline, **params}}, save=True,
                  **({"automation": automation} if automation else {}))
        return wave(r.sig["path"], seconds), r

    rate = 44100

    def window(x, a, b):
        return x[round(rate * a):round(rate * b)]

    quiet = t.dsp(clean=True, signals=["silence"], seconds=.5)
    t.silent("a quiet hall without notes", quiet.read("peak"))

    # Follow a full-strings line through every body, including the notes on
    # both sides of each split. These measurements require actual low modes.
    keys = (31, 40, 41, 53, 54, 64, 65, 83)
    steps = [note(key, .81, i * .92, .72) for i, key in enumerate(keys)]
    line, music = play(steps, 7.4, release=76)
    side_line = wave(music.sig["path"], 7.4, True)
    for i, key in enumerate(keys):
        hz = 440 * 2 ** ((key - 69) / 12)
        clip = window(line, i * .92 + .27, i * .92 + .68)
        cents, share = pitch(clip, rate, hz)
        t.near(f"full strings {key} in cents", cents, 0, 3.5)
        t.over(f"full strings {key} has a fundamental", share, -33)
    t.under("bass line is darker than the high violins",
            brilliance(window(line, .3, .65)), brilliance(window(line, 6.76, 7.1)) - 9)
    left = [a + b for a, b in zip(line, side_line)]
    right = [a - b for a, b in zip(line, side_line)]
    t.over("low strings sit to the right",
           level(window(right, 0, 1.76)) - level(window(left, 0, 1.76)), .5)
    t.over("violins sit to the left",
           level(window(left, 5.53, 7.25)) - level(window(right, 5.53, 7.25)), .5)

    for sr in (22050, 96000):
        high, _ = play([note(96, .85, length=.53)], .64, sr, stroke="pizzicato")
        cents, share = pitch(high[round(.028 * sr):round(.109 * sr)], sr,
                             440 * 2 ** (27 / 12))
        t.near(f"free C7 stays in tune at {sr} Hz", cents, 0, 5)
        t.over(f"free C7 rings at {sr} Hz", share, -7)

    # Start with the brightest stroke so the click detector compares the
    # largest sample step against a forte note at the bridge.
    touch, _ = play([note(69, .70, length=2.62)], 2.8, dynamics=80, contact=87,
                    automation=[dict(param="contact", at_s=.7, value=21),
                                dict(param="dynamics", at_s=1.24, value=49),
                                dict(param="dynamics", at_s=1.94, value=80)])
    edge, loud = window(touch, .31, .62), window(touch, .92, 1.17)
    soft, raised = window(touch, 1.52, 1.89), window(touch, 2.19, 2.55)
    t.over("swell without reattacking, dB", level(raised) - level(soft), 4)
    t.over("moving towards the bridge brightens the same note, dB",
           brilliance(edge) - brilliance(loud), 1.5)
    strokes = [note(67, .35, 0, 1.36), note(67, .89, 1.65, 1.26)]
    accents, _ = play(strokes, 3, instrument="violin")
    t.over("a harder stroke carries further, dB",
           level(window(accents, 2.18, 2.83)) - level(window(accents, .54, 1.22)), 10)

    section, _ = play([note(69, .35, length=2.4)], 2.5, instrument="violin", players="section",
                      scatter=66, attack=118)
    t.over("the soft violin section gathers weight beyond the first catch, dB",
           level(window(section, 1.45, 2.12)) - level(window(section, .19, .46)), 6)

    def irregularity(amount):
        # At A4 one trip is 100 and a fraction of a sample. Compare the
        # returning wave with the last one, allowing for that fraction.
        x, _ = play([note(69, .61, length=.9)], 1, instrument="violin", rosin=amount)
        tone = window(x, .36, .82)
        u = rate / 440 - 100
        error = [tone[i] - (1 - u) * tone[i - 100] - u * tone[i - 101]
                 for i in range(101, len(tone))]
        return level(error) - level(tone)

    t.over("rosin changes the grain of a steady bow, dB", irregularity(95) - irregularity(0), 6)

    # Count the brief falls of energy where the hand runs out of bow.
    def turns(duration):
        sound, _ = play([note(69, .82, length=4.25)], 4.3, instrument="violin",
                        bow_time=duration, rosin=0)
        env = [level(window(sound, t * .01, (t + 2) * .01)) for t in range(26, 408)]
        threshold = statistics.median(env) - 3.3
        return sum(a >= threshold > b for a, b in zip(env, env[1:]))

    t.within("short bows reverse during a long sustain", turns(1100), 3, 5)
    t.near("one long stroke spans the phrase", turns(8450), 0, 0)

    solo = [note(69, .82, length=2.68)]
    sustained, dry = play(solo, 3.1, instrument="violin", width=0, release=86)
    t.silent("coincident microphones have no side signal", level(wave(dry.sig["path"], 2.6, True)))
    t.over("bow sustains a held key, dBFS", level(window(sustained, 2.25, 2.6)), -43)
    t.under("bow lifts and damped strings come to rest, dBFS",
            level(window(sustained, 3.0, 3.1)), -79)
    stage, wet = play(solo, 3.3, instrument="violin", players="section", room=51, scatter=75,
                      width=115, release=86)
    side = wave(wet.sig["path"], 2.6, True)
    t.over("section spreads across the stage", level(side) - level(window(stage, 0, 2.6)), -12)
    t.over("reflections outlast the dry string, dBFS", level(window(stage, 3.0, 3.1)), -74)
    t.over("each player's movement survives a long note",
           level([a - b for a, b in zip(window(stage, .4, 1), window(stage, 1.4, 2))])
           - level(window(stage, .4, 1)), -8)

    # One player's two rays move together. A pair beating against each
    # other varies the image more than a row of independently moving bows.
    def image_motion(players):
        mid, pair = play([note(55, .72, length=4.07)], 4.2, instrument="viola",
                         players=players, scatter=66)
        side = wave(pair.sig["path"], 4.2, True)
        intervals = [(i * .045, (i + 1) * .045) for i in range(14, 87)]
        return statistics.pstdev(level(window(side, a, b)) - level(window(mid, a, b))
                                 for a, b in intervals)

    single, desk, row = (image_motion(size) for size in ("solo", "desk", "section"))
    t.under("a dry solo stays in its seat, dB", single, .75)
    t.over("the width of a section changes within the note, dB", row, single + 1.25)
    t.over("one pair beats more distinctly than a section, dB", desk, row + .6)

    wrist, _ = play(solo, 2.8, instrument="violin", vibrato=33, speed=5.6)
    movement = [pitch(window(wrist, i / 50, (i + 2) / 50), rate, 440)[0] for i in range(20, 128)]
    t.within("solo wrist excursion, cents RMS", statistics.pstdev(movement), 8, 37)
    t.within("vibrato pulse in Hz", main_rate(movement, 50, 2, 10), 4, 7.4)
    # Track the finger with the third partial. Near G4 the fundamental
    # approaches a radiation cancellation as the finger raises the pitch.
    g, _ = play([note(67, .87, length=2.6)], 2.8, instrument="violin", vibrato=24, speed=5.4)
    positions, levels = [], []
    for i in range(25, 117):
        clip = window(g, i / 50, (i + 2) / 50)
        c, _ = pitch(clip, rate, 3 * 392)
        positions.append(c)
        levels.append(db(abs(pick(clip, rate, 392 * 2 ** (c / 1200))) ** 2))
    high = statistics.mean(y for c, y in zip(positions, levels) if c > 6)
    low = statistics.mean(y for c, y in zip(positions, levels) if c < -6)
    t.over("the lower half of the wrist motion carries more G4, dB", low - high, 3.0)
    t.over("G4 changes colour within each vibrato cycle, dB", statistics.pstdev(levels), 2.0)
    rates = []
    for speed in (6, 14):
        strokes, _ = play(solo, 2.8, instrument="violin", stroke="tremolo", tremolo=speed)
        envelope = [level(window(strokes, i * .01, (i + 2) * .01)) for i in range(26, 257)]
        t.over(f"tremolo {speed} Hz articulates the bow, dB", statistics.pstdev(envelope), 1.1)
        rates.append(main_rate(envelope, 100, 3, 19))
    t.within("slow repeated strokes, Hz", rates[0], 4, 8.2)
    t.within("fast repeated strokes, Hz", rates[1], 11, 17)

    # The first key lifts *after* the second is down. A slur carries the
    # existing string through the interval without paying a second attack.
    phrase = [note(69, .82, 0, 1.03), note(76, .82, .90, .86)]
    linked, _ = play(phrase, 1.9, attack=535, legato=True, shift=90, instrument="violin")
    detached, _ = play(phrase, 1.9, attack=535, legato=False, instrument="violin")
    landed = 440 * 2 ** (7 / 12)
    strength = [db(abs(pick(window(x, 1.02, 1.10), rate, landed)) ** 2)
                for x in (linked, detached)]
    t.over("the new pitch speaks sooner under one bow, dB", strength[0] - strength[1], 4)
    cents, share = pitch(window(linked, 1.22, 1.65), rate, landed)
    t.near("fingers land in tune after a slur, cents", cents, 0, 3)
    t.over("second note survives the first note-off", share, -20)

    pluck = dict(instrument="cello", stroke="pizzicato", damping=14, release=60)
    ringing, _ = play([note(50, .8, length=1.45)], 1.6, **pluck)
    mute, _ = play([note(50, .8, length=.13)], 1.6, **pluck)
    damped, _ = play([note(50, .8, length=1.45)], 1.6, **{**pluck, "damping": 85})
    tail = level(window(ringing, .40, .54))
    t.over("lifting the key damps the cello pizzicato, dB", tail - level(window(mute, .40, .54)), 26)
    t.over("finger damping shortens the free ring, dB", tail - level(window(damped, .40, .54)), 14)
    t.over("a pluck loses energy even on a held key, dB",
           level(window(ringing, .04, .1)) - level(window(ringing, 1.24, 1.38)), 16)
    fingertips = []
    for snap in (0, 100):
        sound, _ = play([note(67, .8, length=.44)], .5, stroke="pizzicato",
                        instrument="violin", snap=snap)
        fingertips.append(brilliance(window(sound, .002, .037)))
    t.over("a sharper fingertip excites more high modes, dB", fingertips[1] - fingertips[0], 2)
    # Two finite differences isolate the brief scrape from the first
    # few transverse modes on a stopped cello string.
    def rasp(s):
        return brilliance([a - b for a, b in zip(s, s[1:])]) + brilliance(s)
    plucked, _ = play([note(60, .86, length=.47)], .55, **pluck, snap=88)
    click = rasp(window(plucked, .001, .019))
    sustain = rasp(window(plucked, .043, .126))
    t.over("cello finger noise sits at the front of the note, dB", click - sustain, 20)
    # With zero scatter all five fingers move at the same instant. Equal
    # power panning alone would let this chord clip at the first attack.
    plucks = [note(key, 1, length=.91) for key in (55, 60, 64, 67, 71, 76)]
    together, _ = play(plucks, 1.15, 96000, instrument="violin", players="section",
                       stroke="pizzicato", room=25, width=95, snap=100, contact=100, damping=0)
    t.over("the simultaneous pizzicato chord still has weight", level(together[:19200]), -25)
    t.under("the simultaneous pizzicato chord leaves headroom", max(map(abs, together)), .98)

    def bounced(length, duration):
        return play([note(69, .81, length=length)], .99, instrument="violin",
                    stroke="spiccato", bounce=duration)[0]

    short, long = bounced(.9, 77), bounced(.9, 238)
    t.over("a longer bounce keeps the hair in contact, dB",
           level(window(long, .135, .174)) - level(window(short, .135, .174)), 5)
    t.ok("a tap triggers the same complete bounce as a held key", short == bounced(.021, 77))
    t.under("the bow never reattacks a held spiccato key, dBFS", level(window(long, .8, .88)), -74)

    # Compare decay relative to each attack so a gain change cannot pass.
    falls = []
    for velocity in (.35, .87):
        low, _ = play([note(50, velocity, length=1.22)], 1.35, instrument="cello",
                      players="section", scatter=66, stroke="spiccato")
        falls.append(level(window(low, .04, .15)) - level(window(low, .55, .72)))
    t.over("a forte bounce leaves the low cello ringing longer, dB", falls[0] - falls[1], 4)


def editor(t):
    def click(x, y):
        return dict(action="click", x=x, y=y)

    def drag(x, y, x2, y2):
        return dict(action="drag", x=x, y=y, to_x=x2, to_y=y2)

    both = t.preview([drag(220, 148, 174, 171)])
    t.near("dragging the bow left softens the stroke", both["dynamics"], 45, .1)
    t.near("dragging down moves towards the bridge", both["contact"], 71, .1)
    slur = t.preview([click(355, 32), click(174, 370), click(547, 374),
                      dict(action="key", key="Tab"), dict(action="key", key="Up")])
    t.ok("choose a solo violin and turn on legato", slur["instrument"] == "violin"
         and slur["players"] == "solo" and slur["legato"], str(slur))
    t.over("Tab reaches the newly enabled shift time", slur["shift"], 35)
    bouncing = t.preview([click(761, 111), drag(517, 293, 517, 240), drag(131, 473, 183, 473)])
    t.over("attack becomes bounce on a short stroke", bouncing["bounce"], 135)
    t.under("drag the decay plot right to reduce damping", bouncing["damping"], 40)
    stuck = t.preview([click(639, 105), drag(518, 302, 518, 334),
                       drag(48, 596, 843, 566), click(544, 373)])
    t.ok("pizzicato has a snap control, a playable keyboard and no legato switch",
         stuck["snap"] < 45 and "legato" not in stuck, str(stuck))
    entered = t.preview([click(251, 459)] + [dict(action="key", key=key)
                        for key in ("2", ".", "7", "5", "Enter")])
    t.near("bow time accepts seconds as displayed", entered["bow_time"], 2750, .01)
    edits = t.preview([click(922, 25)] + [dict(action="key", key=key)
                      for key in ("-", "3", ".", "2", "Enter", "1", "Escape")])
    t.near("cancelling a new entry keeps the signed output level", edits["output"], -3.2, .01)
