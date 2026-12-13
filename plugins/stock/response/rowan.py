# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Rowan, measured through the built plugin (dsp.test): the A4 note plays in
tune with every pickup, pluck, stereo and amp setting, every register from
E1 up sounds at about the same level, a hard pluck is louder than a soft
one, the palm mute deadens a note, Sustain lengthens it, a glide down from
far up the neck strikes no louder than the note struck again, Volume at its
minimum is silent, moving from note to note on one string (a drag across
the fretboard) strikes no louder than the notes alone in any play mode, and
nothing is wrong with the sound or the silence after it."""

from harness import note

IN_TUNE = [
    {},
    {"pickup": "neck", "neck_tone": 0},
    {"pickup": "bridge", "vintage_cap": False},
    {"output_mode": "stereo"},
    {"style": 100},
    {"growl": 200, "clank": 200},
    {"drive": 60, "cabinet": "cab_4x10"},
    {"cabinet": "cab_1x15", "bass": 6, "treble": -6},
]
E_STRING = [28, 29, 30, 31, 32]  # E1 to G#1; Poly takes A1 on the open A string


def keyed(keys, gap_ms, length_ms, last_ms):
    """The keys at velocity 0.6, gap_ms apart from 50 ms, each length_ms
    long but the last, last_ms."""
    return [note(key, 0.6, (50 + i * gap_ms) / 1000, (last_ms if i == len(keys) - 1 else length_ms) / 1000)
            for i, key in enumerate(keys)]


def check(t):
    # The A4 note (velocity 0.8, on the G string's 26th fret) with these
    # settings must sound at 440 Hz. dsp.test hears it from 30 ms, while a
    # pluck that firm still bends down from sharp (the string's tension
    # glide: up to about 25 cents for the thumb), so the window is 437 to
    # 448 Hz (-12 to +31 cents): a tuning fault is a semitone, or the loop's
    # delay a whole sample.
    for params in IN_TUNE:
        r = t.dsp(seconds=2, signals=["note", "silence"], patch={"params": params}, clean=True)
        pitch = r.read("pitch")
        t.ok(f"{t.show(params)}: the A4 note", 437 <= pitch < 448, f"{pitch} Hz (want 437 to under 448)")

    def heard(notes, seconds, params, rate=None):
        rate = {} if rate is None else {"sample_rate": rate}
        return t.dsp(seconds=seconds, **rate, notes=notes, patch={"params": params}, clean=True)

    def play(key, velocity, length, params=None, seconds=None):
        return heard([note(key, velocity, 0, length)], seconds or 2, params or {})

    # Every register sounds at about the same level, as the instrument does
    # (the strings and pickups alone would give a high note far more): every
    # key's RMS from E1 to G4 within 8 dB of D2's.
    d2 = play(38, 0.7, 1).read("rms")
    for key in (28, 33, 43, 48, 55, 62, 67):
        t.near(f"key {key}: RMS against D2's (dBFS)", play(key, 0.7, 1).read("rms"), d2, 8)

    # The pluck: the hardest is louder than the softest, by about the
    # measured 9 dB (at least 6).
    t.least("D3 hard over soft: RMS (dB)", play(50, 1.0, 1).read("rms") - play(50, 0.12, 1).read("rms"), 6)

    # The palm mute: an E2 held 3 s is far quieter fully muted (it dies in
    # about 75 ms) than open, and Sustain 200 % rings it longer than 40 %.
    t.least("E2 held 3 s, open over Mute 100 %: RMS (dB)",
            play(40, 0.7, 3, {}, 3).read("rms") - play(40, 0.7, 3, {"mute": 100}, 3).read("rms"), 10)
    t.over("E2 held 4 s at Sustain 200 % against 40 %: RMS (dBFS)", play(40, 0.7, 4, {"decay": 200}, 4).read("rms"),
           play(40, 0.7, 4, {"decay": 40}, 4).read("rms"))

    # A glide from far up the neck, in Mono and Legato, at both oversampling
    # settings: E1 struck after C6 (gliding down 56 semitones in 25 or 5 ms)
    # peaks no more than 3 dB over E1 struck after E1, and under 0 dBFS.
    # (The loop's length and its dispersion swept that fast once piled the
    # string's energy up into a first hit some 15 dB too loud, hard against
    # the clip.) Growl 0: the bridge channel's bend on its positive peaks
    # gives C6 a small DC offset of its own, which dsp.test would report.
    def slide(first, mode, glide, oversampling):
        notes = [note(first, 0.3, 0, 0.3), note(28, 0.8, 0.5, 0.4)]
        params = {"play_mode": mode, "glide": glide, "growl": 0, "oversampling": oversampling}
        return heard(notes, 1.2, params).read("peak")

    for oversampling in ("off", "x2"):
        for mode in ("mono", "legato"):
            again = slide(28, mode, 25, oversampling)
            for glide in (25, 5):
                down = slide(84, mode, glide, oversampling)
                what = f"{mode}, glide {glide} ms, {oversampling}: E1 after C6"
                t.under(f"{what}: peak (dBFS)", down, 0)
                t.most(f"{what}: peak over E1 after E1's (dB)", down - again, 3)

    # From note to note on one string, as a drag across the editor's
    # fretboard plays it: each key up as the next goes down, 37 ms apart, up
    # and down the E string's first frets, the last note held 1.8 s, in
    # every play mode, at both oversampling settings, at 48 and 96 kHz. No
    # change of note strikes louder than the same keys struck alone, and the
    # last note rings at its own level. (A choke switched on at once was a
    # seam in the string, which the pickups heard as a thump 9 dB over the
    # notes, dull as if fully muted; a restarted voice's last sample, held
    # for its fade, struck up to 3 dB over them in Mono; a hammer-on's tap
    # on the low strings, 8 dB in Legato.) In Poly the note before still
    # sounds under the new pluck while its choke comes on, and a Legato
    # slide's tap adds onto the string's own swing: up to 3 dB over; plucked
    # one note at a time, 2 dB (where a pluck lands on the pickups' swing
    # moves a peak about 1 dB). Velocity 0.6: the clip, which dsp.test
    # reports, is not what is measured.
    # Mode: (play mode, each key's length in ms, most dB over the keys alone).
    # Slide is Legato with each key down 20 ms before the last is up.
    modes = {"poly": ("poly", 37, 3), "mono": ("mono", 37, 2), "legato": ("legato", 37, 2),
             "slide": ("legato", 57, 3)}
    for rate in (48000, 96000):
        for oversampling in ("off", "x2"):
            sampling = {"oversampling": oversampling}
            alone = heard(keyed(E_STRING, 400, 37, 37), 2.2, sampling, rate).read("peak")
            for direction, keys in (("up", E_STRING), ("down", E_STRING[::-1])):
                # The last key alone where the drag's last note starts, held.
                own = heard([note(keys[-1], 0.6, (50 + 4 * 37) / 1000, 1.8)], 2, sampling, rate).read("rms")
                for mode, (play_mode, length, most) in modes.items():
                    r = heard(keyed(keys, 37, length, 1800), 2, {"play_mode": play_mode, **sampling}, rate)
                    what = f"{mode} {direction} the E string, {oversampling} at {rate} Hz"
                    t.most(f"{what}: peak over the keys alone (dB)", r.read("peak") - alone, most)
                    t.least(f"{what}: RMS against the last key alone (dB; under is a choked note)",
                            r.read("rms") - own, -1)

    # Volume at its minimum is off.
    r = t.dsp(seconds=2, notes=[note(40, 1.0, 0, 1)], patch={"params": {"volume": -48}})
    t.silent("a note at Volume's minimum", r.read("peak"))
