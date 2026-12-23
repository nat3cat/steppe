# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Supple Audio
"""One-shot synthesis for the factory scorer. All time arguments are seconds."""

from math import exp, sin, sqrt, tanh, tau
from random import Random


def partial(x, rate, hz, level, life, *, t=0, phase=0, sweep=0, relax=.01, rise=.00025):
    """Integrate an exponentially relaxing frequency, including its phase at impact."""
    if hz + max(0., sweep) > .475 * rate:
        return
    start = int(rate * t)
    count = min(len(x) - start, int(10 * life * rate))
    w = tau * hz / rate
    bend = tau * sweep * relax
    decay = exp(-1 / (rate * life))
    up = exp(-1 / (rate * rise))
    glide = exp(-1 / (rate * relax))
    motion, envelope, attack = 1., level, 1.
    for j in range(count):
        x[start + j] += envelope * (1. - attack) * sin(phase + w * j + bend * (1. - motion))
        motion *= glide
        attack *= up
        envelope *= decay


def noise(x, r, rate, low, high, db, life, *, t=0, rise=.0003, rasp=0.):
    """Parallel short and long memories of the same stream of air."""
    start = int(t * rate)
    slow, quick = exp(-tau * low / rate), exp(-tau * high / rate)
    a = b = 0.
    value = 10 ** (db / 20.)
    down, up = exp(-1 / (rate * life)), exp(-1 / (rate * rise))
    fade = 1.
    for j in range(start, min(len(x), start + int(10 * life * rate))):
        p = r.random() * 2. - 1.
        a += (p - a) * (1 - slow)
        b += (p - b) * (1 - quick)
        texture = (b - a) * (1. + rasp * sin(1170 * j / rate + .37 * sin(2750 * j / rate)))
        x[j] += texture * value * (1 - fade)
        fade *= up
        value *= down


def membrane(x, r, rate, hz, life, touch, kind):
    """A pair of flexing heads with a short-lived rim and a beater."""
    punch = (1 + touch * 1.41) * hz
    deep = kind == "kick"
    drum = kind == "snare"
    partial(x, rate, hz, .92, life, sweep=punch if deep else .19 * punch,
            relax=.015 if deep else .0068, phase=.31)
    partial(x, rate, hz * 1.61, .31 if deep else .49, life * .51, sweep=.24 * punch,
            relax=.014, phase=.64)
    partial(x, rate, hz * 2.31, .11 + .22 * touch, life * .24, sweep=.8 * punch,
            relax=.0074, phase=1.85)
    partial(x, rate, hz * 3.77, .17, life * .32, sweep=.17 * punch, relax=.002)
    partial(x, rate, 780, .22 * touch, .0025, sweep=8100, relax=.00063, rise=.000056)
    noise(x, r, rate, 810, 12300, -2.8, .0023, rise=.00012)
    if drum:
        noise(x, r, rate, 360, 9800, 1.4, life * .43, t=.0016, rasp=.47)
        noise(x, r, rate, 2610, 14100, -.5, life * .91, t=.0017, rise=.004, rasp=.64)
        partial(x, rate, 1.07 * hz, .53, life * .71, phase=1.154)
    if deep and touch < .6:
        partial(x, rate, 2.0 * hz, .36, life * .78, sweep=1.6 * hz, relax=.073)
    for i, v in enumerate(x):
        x[i] = tanh(v * (.97 + .31 * touch if drum else 1.18 + 1.04 * touch))


def bronze(x, r, rate, hz, life, touch):
    # Opposite curvature gives a cluster of near-degenerate modes short
    # enough to leave a sharp point on an open or a closed stroke.
    for k in range(15):
        f = hz * (k + .9 + .31 * r.random()) ** 1.154
        for sign in (-1, 1):
            width = .005 + .009 * r.random()
            partial(x, rate, f * (1. + sign * width), .077 + .009 * k,
                    life * (.2 + r.random()) / (1. + .15 * k),
                    sweep=f * .055, relax=.016, phase=r.random() * tau)
    noise(x, r, rate, 2460, 15600, -2.1 + 5 * touch, life, rise=.0006, rasp=.41)
    noise(x, r, rate, 6500, 20600, 1.7 + 5.1 * touch, life * .5, rise=.00017, rasp=.15)
    noise(x, r, rate, 1240, 9200, 2.5, .004, rise=.0001)
    if touch < .26:
        for n in (11, 13, 15, 17, 21, 26, 29, 31):
            partial(x, rate, hz * (n + r.random() * .7), .22, life * .81,
                    sweep=500, relax=.023)
    # A pair of shallow high-pass stages keeps the metal above the body.
    a = b = 0.
    f = 1. - exp(-tau * (1900 + touch * 3100) / rate)
    for i, v in enumerate(x):
        a += f * (v - a)
        b += f * (v - a - b)
        x[i] = v - a - b


def shell(x, r, rate, hz, life, touch, kind):
    if kind == "claves":
        ratios = (1., 2.66, 3.92, 5.23, 7.49)
    elif kind == "bell":
        ratios = (1., 1.475, 2.06, 2.813, 4.23, 5.94, 6.15, 7.89)
    else:
        # A shallow pan. Edge loading breaks symmetry. The split is
        # greatest for low circumferential modes.
        ratios = (1., 2.007, 3.017, 3.815, 5.252, 6.084, 7.98, 9.155, 10.94, 13.75)
    for i, f in enumerate(ratios):
        volume = (.27 + .73 * touch ** .72) ** min(i, 4) / (1. + .33 * i)
        if kind == "shell" and i == 3:
            volume *= .16
        d = life / (1 + i * .43 + .045 * i * i)
        phase = r.uniform(.35, 1.37)
        for sign in (-1., 1.):
            split = sign * (.71 + .16 * i) * (1 + r.uniform(-.06, .06))
            partial(x, rate, hz * f + split, volume * r.uniform(.46, .74), d,
                    sweep=(.0007 + .045 * touch) * f * hz, relax=.0031,
                    phase=phase + r.uniform(-.42, .42), rise=.0008 + (.0017 if touch < .45 else .0))
    noise(x, r, rate, 590, 1900 + 7200 * touch, -6., .0036, rise=.00014)
    if kind == "shell":
        # Two loose fittings on the rim, struck only by a hard mallet.
        for base in (2305, 5410, 7111):
            partial(x, rate, base * r.uniform(.96, 1.03), .139 * touch, .021,
                    phase=r.uniform(0, tau), rise=.0001)
        for i, v in enumerate(x):
            x[i] = tanh(v * (.63 + .38 * touch))


def clap(x, r, rate, hz, life, touch):
    for i, level in enumerate((1., 0., -.3, .4)):
        t = i * (.0073 + .0091 * touch) + r.random() * .0019
        noise(x, r, rate, 710, 2600 + touch * 2800, level, .0048 if i < 3 else life * .59,
              t=t, rise=.0001)
        partial(x, rate, hz + r.uniform(-90, 60), .048, .008, t=t, sweep=540, relax=.00083)
    noise(x, r, rate, 1430, 11400, -6.4, life, t=.021, rise=.013)


def drops(x, r, rate, hz, life, touch, kind):
    # A pocket of air contracts as it pulls away from the surface.
    # Its radial breathing frequency is inversely proportional to radius.
    # A big drop leaves smaller cavities in its wake.
    for i in range(8 if kind == "drop" else 95):
        if kind == "drop":
            t = 0. if not i else life * r.uniform(.108, 1.21)
            size = 1. if not i else r.uniform(.25, .91)
            amount = 1. if not i else .102 * touch * size
        else:
            t = life * (r.random() ** 1.9) * 3.1
            size = r.uniform(.18, 1.32)
            amount = min(1., .15 + .8 * size) * exp(-t / life)
        f = hz / size
        sustain = life * size ** .76 * (.25 if kind == "foam" else .79)
        partial(x, rate, f, amount, sustain, t=t, sweep=-f * r.uniform(.17, .35),
                relax=sustain * .26, rise=.0006)
        partial(x, rate, f * 2.04, amount * .115, sustain * .41, t=t,
                sweep=-f * .17, relax=sustain * .17)
    noise(x, r, rate, 420, 5300, -2., life * .58, rasp=.23)


def beads(x, r, rate, hz, life, touch):
    # Each bead has its own travel time to the rim. Short, partly
    # elastic bounces crowd together as energy passes into the shell.
    for i in range(30):
        t = life * (.002 + 1.68 * r.random() ** 1.6) if i else 0.
        interval, strength = life * r.uniform(.14, .8), r.uniform(.16, 1.)
        restitution = r.uniform(.45, .76)
        for _ in range(5):
            pitch = hz * r.uniform(.81, 1.25)
            for factor in (1., 1.59, 2.214):
                partial(x, rate, factor * pitch, strength / factor, .00065 + touch * .00053,
                        t=t, phase=r.random() * tau, rise=.000043)
            t += interval
            strength *= restitution
            interval *= restitution


def render(spec, seconds, rate):
    kind, hz, life, touch, seed = spec
    r = Random(seed)
    x = [0.] * round(seconds * rate)
    if kind in ("kick", "tom", "snare"):
        membrane(x, r, rate, hz, life, touch, kind)
    elif kind == "bronze":
        bronze(x, r, rate, hz, life, touch)
    elif kind in ("bell", "claves", "shell"):
        shell(x, r, rate, hz, life, touch, kind)
    elif kind == "clap":
        clap(x, r, rate, hz, life, touch)
    elif kind in ("drop", "foam"):
        drops(x, r, rate, hz, life, touch, kind)
    elif kind == "beads":
        beads(x, r, rate, hz, life, touch)
    else:
        raise ValueError(kind)
    return [x]
