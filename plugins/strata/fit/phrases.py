# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Original scores shared by the source and model. Times are in sixteenth notes."""

from measure import RATE, VELOCITY, audio, fall_pitch
import numpy as np


# Each event gives the start, sounding key, strength and time under the finger.
SCORES = {
    "pocket": (104, [
        (0, 28, "D", 1.75), (2, 28, "B", .75), (3, 31, "C", .7), (4, 33, "C", 2.62),
        (7, 31, "A", .75), (8, 28, "F", 2.85), (11, 28, "B", .55), (12, 40, "D", 1.92),
        (14, 38, "C", 1.55), (16, 35, "D", 1.6), (18, 33, "B", .95), (19, 31, "C", .9),
        (20, 28, "E", 2.70), (23, 28, "B", .82), (24, 33, "C", 1.86), (26, 38, "B", 1.0),
        (27, 40, "D", .9), (28, 35, "A", .80), (29, 31, "C", .88), (30, 28, "D", 1.7)]),
    "thumb": (88, [
        (0, 33, "TB", 2.8), (3, 40, "TA", .6), (4, 45, "TC", 2.2), (7, 43, "TB", .8),
        (8, 38, "TB", 1.85), (10, 35, "TA", 1.82), (12, 33, "TC", 3.2), (16, 28, "TB", 2.6),
        (19, 40, "TA", .9), (20, 43, "TB", 1.9), (22, 45, "TC", .95), (23, 47, "TA", .85),
        (24, 40, "TC", 2.6), (27, 35, "TA", .9), (28, 31, "TB", 1.82), (30, 33, "TC", 2.4)]),
    "drive": (141, [
        (0, 28, "F", 1.85), (2, 40, "E", 1.55), (4, 28, "E", .86), (5, 31, "D", .9),
        (6, 33, "F", 1.82), (8, 35, "F", 3.72), (12, 38, "E", 1.95), (14, 33, "C", 1.79),
        (16, 28, "F", 1.66), (18, 28, "C", .85), (19, 31, "E", .87), (20, 33, "E", 1.54),
        (22, 35, "D", 1.83), (24, 38, "F", .8), (25, 40, "F", .86), (26, 43, "E", 1.72),
        (28, 47, "D", 1.76), (30, 45, "E", 1.66), (32, 40, "F", 3.6)]),
    "run": (110, [(i, k, "E" if i % 4 == 0 or k == 33 else "D", .91)
                  for i, k in enumerate((28, 31, 33, 35, 38, 40, 43, 45, 47, 50, 52, 55,
                                         57, 59, 62, 59, 57, 52, 50, 47, 45, 40, 38, 35))]),
    "fifths": (120, [
        (0, 28, "Xtras", 3.5), (4, 31, "Xtras", 2.8), (7, 33, "Xtras", .85),
        (8, 35, "Xtras", 4.2), (13, 33, "Xtras", 2.5), (16, 28, "Xtras", 3.42),
        (20, 40, "Xtras", 3.46), (24, 38, "Xtras", 2.5), (27, 33, "Xtras", .88),
        (28, 28, "Xtras", 5.0)]),
}


def phrase(name, bank, render):
    """Gate the original takes for the same lengths as the generated notes."""
    bpm, events = SCORES[name]
    step = 15 / bpm
    params = {}
    notes = []
    if name == "thumb":
        params["stroke"] = "thumb"
    if name == "fifths":
        params.update(fingering="chords", home=5)
    for start, key, layer, length in events:
        if layer == "Xtras":
            # The open E chord has an independent octave. Its second
            # partial sounds strongly at the neck where E's fourth vanishes.
            for i, offset in enumerate((0, 7, 12)):
                delay = i * .007
                notes.append((key + offset, .90 - .05 * i, start * step + delay, length * step - delay))
        else:
            notes.append((key, VELOCITY[layer], start * step, length * step))
    duration = max(t + d for _, _, t, d in notes) + .42
    y = render(notes, params, duration)
    x = np.zeros_like(y)
    for start, key, layer, length in events:
        take = next(t for t in bank if t.layer == layer and t.key == key)
        sound = audio(take.path, length * step + .13)
        age = np.arange(len(sound)) / RATE
        gate = np.minimum(1, age * 2500) * np.exp(-85 * np.maximum(0, age - length * step))
        i = round(start * step * RATE)
        x[i:i + len(sound)] += gate[:, None] * sound
    return x, y


def gestures(name, bank, render):
    """The extras supply isolated gestures without a left-hand score."""
    extras = [t for t in bank if t.layer == "Xtras"]
    if name == "shifts":
        x = [audio(t.path, .36) for t in extras if 10 <= t.index <= 17]
        # Move after the initial note is dead. Each pair reaches the
        # destination on the same string at the slide's default hand position.
        shifts = [(31, 40), (33, 42), (35, 46), (38, 47), (40, 34), (43, 50), (45, 39), (48, 43)]
        y = []
        if render:
            for i, (k, destination) in enumerate(shifts):
                notes = [(k, .83, 0, .48), (destination, .99, .36, .40)]
                params = {"fingering": "slide", "slide_time": 130 if i < 4 else 275,
                          "mute": 100, "frets": 100}
                y.append(render(notes, params, .80)[round(.36 * RATE):round(.72 * RATE)])
    elif name == "falls":
        x = [audio(t.path, .57) for t in extras if 18 <= t.index <= 22]
        y = []
        if render:
            for clip in x:
                # The map keys trigger gestures. Read the sounding pitch from
                # the first few cycles and give each player the same release.
                key = round(69 + 12 * np.log2(fall_pitch(clip, .044) / 440))
                y.append(render([(key, .92, 0., .048)],
                                {"fingering": "fall", "slide_time": 201, "frets": 69,
                                 "release": 88}, .57))
    elif name == "ghosts":
        x = [audio(t.path, .30) for t in extras if 25 <= t.index <= 40]
        y = [render([(k, .92, 0, .29)], {"mute": 100}, .30)
             for k in (28, 31, 33, 35, 38, 40, 43, 45) if render]
    else:
        raise ValueError(name)
    return x, y


def join(clips):
    """Play isolated gestures one after the other, fading only the cut."""
    parts = []
    for clip in clips:
        taper = np.ones(len(clip))
        taper[:12] = np.linspace(0, 1, 12)
        taper[-360:] = np.linspace(1, 0, 360)
        parts.append(clip * taper[:, None])
    return np.concatenate(parts)
