# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Drumlin, measured through the built plugin (dsp.test, and analyze on
what it saved): the kit sounds on General MIDI's drum keys and on its own
keys below them and nowhere else, a harder stroke is louder and differs in
tone, Dynamics 0 % evens the levels out, the closed hat and the pedal choke
the open hat, the foot splash rings shorter than the open hat and a tip
after it longer, Half Open moves the hat's ring from closed to open in
order, a hand on key 22 stops a crash, the wires brighten the snare, Tune
moves the kick's and the toms' pitch, Decay the toms' ring, the hall rings
longest and widest, Width 0 % is mono, a level at its minimum is off, a
piece on an extra output leaves the main one but for its room, and the MIDI
map moves and frees keys."""

from harness import note

STILL = {"space": "dry", "humanize": 0}
SOUNDING = (-45, -3)  # a stroke at velocity 0.8 peaks in this range (dBFS)


def stroke(key, velocity=0.8, start=0.0):
    return note(key, velocity, start, 0.05)


def check(t):
    # dsp.test of notes over some seconds with params. Anything it finds
    # wrong fails the test, but what a drum kit does by its nature: a cymbal
    # rings on longer than dsp.test waits for a voice to end, and a key the
    # kit does not have (or a hand on a silent cymbal) is silent.
    def played(params, notes, seconds=2, save=False):
        return t.dsp(seconds=seconds, signals=["notes"], notes=notes, patch={"params": params},
                     **({"save": True} if save else {}), clean=True, allow=("still sounding ", "no sound "))

    def peak(params, notes, seconds=2):
        return played(params, notes, seconds).read("peak")

    def rings(params, notes, seconds=4):
        return played(params, notes, seconds).read("release")

    def sounds(what, value):
        return t.within(f"{what}: peak (dBFS)", value, *SOUNDING)

    # The keys: General MIDI's drums from 35 to 59 and the kit's own from 24
    # to 34 sound; the hands (21 to 23) alone, the key the kit leaves out
    # (58) and the keys above it are silent.
    for key in [*range(21, 61), 69, 70, 75]:
        value = peak({}, [stroke(key)])
        if key < 24 or key == 58 or key > 59:
            t.silent(f"key {key}, which plays nothing", value)
        else:
            sounds(f"key {key}", value)

    # The stroke: on the kick, the snare, a tom, the closed hat and a crash
    # the hardest is 15 dB or more louder than a soft one, and with Dynamics
    # at 0 % within 4 dB of it.
    for key in (36, 38, 47, 42, 49):
        hard = peak(STILL, [stroke(key, 1.0)])
        t.least(f"key {key} hard over soft (dB)", hard - peak(STILL, [stroke(key, 0.1)]), 15)
        even = peak({**STILL, "dynamics": 0}, [stroke(key, 0.1)])
        t.near(f"key {key} soft at Dynamics 0 % against hard (dBFS)", even, hard, 4)

    # The hi-hat: open, it rings on for seconds; the closed hat or the pedal
    # 100 ms on stops it.
    open_hat = rings({}, [stroke(46)])
    t.least("the open hat rings (ms)", open_hat, 3000)
    t.most("the open hat after the closed hat rings (ms)", rings({}, [stroke(46), stroke(42, start=0.1)]), 1000)
    t.most("the open hat after the pedal rings (ms)", rings({}, [stroke(46), stroke(44, start=0.1)]), 1000)

    # The foot splash (key 24) opens the pedal and rings as its own recording
    # does, shorter than a stick on the open hat; a tip (key 54) after it is
    # a stroke on the hat the splash left open, ringing longer.
    splash = rings({}, [stroke(24)])
    t.most("the foot splash rings (ms), 1500 under the open hat's", splash, open_hat - 1500)
    tipped = rings({}, [stroke(24), stroke(54, 0.5, 0.02)])
    t.least("the foot splash with a tip after it rings (ms), 1500 over its own", tipped, splash + 1500)

    # Half Open: key 26's ring grows with it, each step longer than the last.
    half_open = {f"{half} %": rings({**STILL, "hat_half_open": half}, [stroke(26)], 10)
                 for half in (0, 25, 50, 75, 100)}
    t.over("key 26 at Half Open 0 % rings (ms)", half_open["0 %"], 0)
    t.rising("key 26's ring (ms) at Half Open", half_open)

    # A hand on the crashes (key 22) 150 ms after a crash stops it.
    t.least("the crash rings (ms)", rings({}, [stroke(49)]), 3000)
    t.most("the crash under a hand rings (ms)", rings({}, [stroke(49), stroke(22, start=0.15)]), 1200)

    # One stroke per key, saved and analysed in one run.
    def analysed(cases, seconds):
        saved = {name: played(params, [stroke(key)], seconds, save=True) for name, (params, key) in cases.items()}
        return saved, t.analyze(saved)

    # The wires: with them on the snare is brighter by half or more; Tune:
    # seven semitones up, the kick's and the rack tom's pitch is half again
    # higher (1.4 to 1.6 times).
    _, reports = analysed({wires: ({**STILL, "snare_wires": wires}, 38) for wires in (0, 100)}, 2)
    off, on = (reports[wires]["spectral"]["centroid_hz"] for wires in (0, 100))
    t.least("the snare's centroid with the wires (Hz), half again over without", on, off * 3 / 2)
    tune = {(piece, tuned): ({**STILL, **({f"{piece}_tune": 7} if tuned else {})}, key)
            for piece, key in (("kick", 36), ("toms", 47)) for tuned in (False, True)}
    _, reports = analysed(tune, 3)
    for piece, key in (("kick", 36), ("toms", 47)):
        natural, tuned = (reports[piece, x]["harmonic"]["f0_hz"] for x in (False, True))
        t.within(f"key {key} seven semitones up: pitch (Hz), from {natural}", tuned, natural * 1.4, natural * 1.6)

    # The toms' Decay: at 200 % the rack tom rings twice as long as at 50 % or more.
    decay = {d: rings({**STILL, "toms_decay": d}, [stroke(47)], 8) for d in (50, 200)}
    t.least("the rack tom at Decay 200 % rings (ms), twice 50 %'s", decay[200], 2 * decay[50])

    # The spaces: the snare rings on longer in the hall than in the studio's
    # room and no shorter there than dry, and the hall is wider (less
    # correlated) than the dry kit. Width: 0 % is mono (correlation 0.99 or
    # more); 100 % is not.
    spaces = {s: ({"space": s, "humanize": 0}, 38) for s in ("dry", "studio", "hall")}
    widths = {f"width {w}": ({"width": w, "humanize": 0}, 38) for w in (0, 100)}
    saved, reports = analysed({**spaces, **widths}, 3)
    after = {s: saved[s].read("release") for s in spaces}
    corr = {k: r["stereo"]["correlation"] for k, r in reports.items()}
    t.over("the snare in the hall against the studio rings (ms)", after["hall"], after["studio"])
    t.least("the snare in the studio against dry rings (ms)", after["studio"], after["dry"])
    t.under("the snare's correlation in the hall against dry", corr["hall"], corr["dry"])
    t.least("the snare's correlation at Width 0 %", corr["width 0"], 0.99)
    t.under("the snare's correlation at Width 100 %", corr["width 100"], 0.98)

    # The kick's level at its minimum is off. On Out 1 the kick leaves the
    # main output: dry, nothing is left there; in the studio, its room alone.
    # All with Sympathetic at 0 %: the other drums answer a stroke at their
    # own levels, on their own outputs.
    kick = [stroke(36, 1.0)]
    alone = {"space": "dry", "sympathetic": 0}
    t.silent("the kick at its level's minimum", peak({**alone, "kick_level": -60}, kick))
    t.silent("the kick on Out 1, dry, on the main output", peak({**alone, "kick_output": "out1"}, kick))
    room = peak({"sympathetic": 0, "kick_output": "out1"}, kick)
    t.least("the kick on Out 1, in the studio: its room on the main output (dBFS)", room, -90)
    t.under("the kick on Out 1, in the studio: its room against the kick (dBFS)", room, peak(alone, kick))

    # MIDI map: remapping moves articulations to any MIDI key (0..127), -1
    # disables them, and moving Floor Tom away from 41 also frees its GM
    # compatibility alias on key 43.
    remap = {"space": "dry", "map_kick": 60, "map_snare": -1, "map_tom_floor": 72}
    for key in (36, 38, 41, 43):
        t.silent(f"remapped, key {key}", peak(remap, [stroke(key)]))
    for key in (60, 72):
        sounds(f"remapped, key {key}", peak(remap, [stroke(key)]))
