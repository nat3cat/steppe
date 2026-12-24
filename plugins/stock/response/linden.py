# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Strike, double decay, real pedal catches, open-string coupling and the microphone pair."""

import math

from harness import note
from sound import Sound


def db(power):
    return 10 * math.log10(max(1e-18, power))


class Take(Sound):
    """Stereo, including the part after note-off."""

    def __init__(self, result):
        super().__init__(result)
        if self.channels != 2:
            raise ValueError("Expected a stereo piano render")

    def level(self, start=.025, end=.18):
        samples = self.audio[2 * round(start * self.rate):2 * round(end * self.rate)]
        return db(sum(x * x for x in samples) / len(samples))

    def brightness(self):
        # The first difference weights upper partials. Divide out playing level.
        energy, treble = 0., 0.
        for ch in (0, 1):
            samples = self.channel(.015, .17, ch)
            energy += sum(x * x for x in samples)
            treble += sum((x - y) ** 2 for x, y in zip(samples, samples[1:]))
        return db(treble / energy)

    def tone(self, hz, start, end):
        # Both projections enter as power so a spaced pair cannot null the test.
        turn = math.tau * hz / self.rate
        step = complex(math.cos(turn), math.sin(turn))
        power = 0.
        for ch in (0, 1):
            samples = self.channel(start, end, ch)
            value, z = 0j, 1.
            for i, x in enumerate(samples):
                value += z * x * (1 - math.cos(math.tau * i / len(samples)))
                z *= step
            power += abs(value / len(samples)) ** 2
        return db(power)

    def beating(self):
        # Curvature removes a steady decay in dB.
        levels = [self.level(.15 + .04 * i, .19 + .04 * i) for i in range(21)]
        return sum(abs(a + c - 2 * b) for a, b, c in zip(levels, levels[1:], levels[2:])) / 19


def move(key, time, value):
    return {"param": key, "at_s": time, "value": value}


def take(t, notes, seconds, events=(), **params):
    changes = {"automation": events} if events else {}
    return Take(t.dsp(clean=True, seconds=seconds, signals=["notes"], notes=notes,
                      patch={"params": params}, save=True, **changes))


def strike(t, key, velocity=.8, length=.26, **params):
    return take(t, [note(key, velocity, length=length)], length + .03, **params)


def check(t):
    for model in ("grand", "old", "studio"):
        sound = t.dsp(signals=["note", "silence"], clean=True, seconds=1,
                      patch={"params": {"piano": model}})
        t.pitch(model + " concert A", sound.read("pitch"), 440)
        t.silent(model + " at rest", sound.read("peak", 1))
        t.within(model + " headroom", sound.read("peak"), -32, -6)
        layers = [strike(t, 53, v, piano=model) for v in (.22, .55, .97)]
        t.rising(model + " dynamics", {v: x.level() for v, x in zip(("p", "mf", "ff"), layers)})
        t.over(model + " force range in dB", layers[-1].level() - layers[0].level(), 11)
        t.over(model + " hard felt makes more upper partials",
               layers[-1].brightness() - layers[0].brightness(), 2)

    outside = t.dsp(signals=["notes"], seconds=.15, notes=[note(20), note(109)])
    t.silent("No strings beyond the 88 keys", outside.read("peak"))
    for rate in (22050, 48000, 96000, 384000):
        ends = t.dsp(signals=["notes"], clean=True, seconds=.35, sample_rate=rate,
                     notes=[note(21), note(108, start=.2)])
        t.within(f"Keyboard ends at {rate} Hz", ends.read("peak"), -36, -5)
        for channel in ("peak_left", "peak_right"):
            t.over(f"{channel} reports playing at {rate} Hz", ends.read(channel), -60)

    isolated = dict(character=0, stretch=0, mechanics=0, body=0, room=0, sympathy=0)
    bass = strike(t, 21, .94, .92, **isolated)
    t.over("Wound bass radiates through its overtones",
           bass.tone(110.18, .12, .88) - bass.tone(27.5, .12, .88), 12)
    wire = strike(t, 36, .96, 1.2, **isolated)
    root = 440 * 2 ** ((36 - 69) / 12)
    harmonic = 12 * root
    t.over("Stiff wire raises the twelfth partial",
           wire.tone(harmonic + 4.6, .16, 1.12) - wire.tone(harmonic, .16, 1.12), 12)
    # Stretching the wire twice per cycle makes a peak at twice the
    # thirteenth bending frequency, well below the 26th bending frequency.
    b = 97e-6 * (74 / 97) ** (4 / 11)
    c = 61e-6 * 4 / 19
    rigidity = b * (1 + 289 * c) / (1 + 169 * c)
    double = 2 * 13 * root * math.sqrt((1 + 169 * rigidity) / (1 + rigidity))
    peak = wire.tone(double, .16, 1.12)
    t.over("The bass changes length twice per cycle", peak, -93)
    nearby = max(wire.tone(double + offset, .16, 1.12) for offset in (-11, 11))
    t.over("The longitudinal pressure has a distinct pitch", peak - nearby, 16)
    # A blow on a low string also sets the undamped treble moving. Choose
    # a string between the low note's harmonics so there is no direct drive.
    bare = strike(t, 33, .94, .48, **isolated)
    ring = strike(t, 33, .94, .48, **{**isolated, "sympathy": 100})
    treble = 440 * 2 ** ((91 - 69) / 12)
    t.over("The G6 wire sings after striking A1", ring.tone(treble, .055, .34), -96)
    t.over("Shock reaches the undamped treble through the bridge",
           ring.tone(treble, .055, .34) - bare.tone(treble, .055, .34), 25)
    tune = strike(t, 69, .9, .8, tuning=432, **isolated)
    t.over("A4 follows tuning", tune.tone(432, .1, .72) - tune.tone(440, .1, .72), 20)
    stretched = strike(t, 84, .92, .6, stretch=150, character=0, sympathy=0)
    t.over("Upper octaves stretch at the treble end",
           stretched.tone(1054, .045, .42) - stretched.tone(1046.5, .045, .42), 4)

    light = strike(t, 57, .49, touch=-70)
    heavy = strike(t, 57, .49, touch=70)
    t.over("A lighter touch reaches forte sooner", light.level() - heavy.level(), 5)
    hard = strike(t, 57, .82, voicing=63)
    felt = strike(t, 57, .82, voicing=-63)
    t.over("Voicing changes contact brightness", hard.brightness() - felt.brightness(), 4)
    normal = strike(t, 57)
    shifted = strike(t, 57, soft=100)
    t.over("Soft pedal reduces energy", normal.level() - shifted.level(), 1.5)
    t.over("Soft pedal changes colour", normal.brightness() - shifted.brightness(), 1)
    plain = strike(t, 69, .84, 1.1, piano="old", character=0)
    wide = strike(t, 69, .84, 1.1, piano="old", character=100)
    t.over("The old unisons beat as Character increases", wide.beating() - plain.beating(), .6)
    grand = strike(t, 53, .97, piano="grand")
    upright = strike(t, 53, .97, piano="studio")
    t.over("The studio action has a rounder forte", grand.brightness() - upright.brightness(), 1)
    # The old case can emphasise nearby notes. Its fixed resonances must
    # not make a semitone change sound like an extra accent.
    adjacent = [strike(t, k, .57, piano="old").level(.022, .23) for k in (45, 46)]
    t.under("No sudden jump across the bass bridge", abs(adjacent[1] - adjacent[0]), 4.5)
    upper = strike(t, 108, .96, .90)
    t.over("The top note has a short, percussive sound",
           upper.level(.015, .095) - upper.level(.65, .84), 25)

    sustained = [note(51, .81, length=.59)]
    first = take(t, sustained, .60, **isolated)
    switched = take(t, sustained, .60, [move("piano", .29, "old"), move("tuning", .42, 466)],
                    **isolated)
    t.ok("Changing frame and tuning leaves the struck strings alone",
         first.channel(.1, .58) == switched.channel(.1, .58), "")

    dampers(t, isolated)
    pedals(t, isolated)
    microphones(t)
    workshop(t, isolated)
    # Cross the voice limit while previous notes still move.
    chord = [note(24 + k % 48, .23, .003 * k, .34) for k in range(76)]
    stress = t.dsp(signals=["notes"], seconds=.65, clean=True, notes=chord)
    t.within("Overlapping notes and voice steals", stress.read("peak"), -28, -1)


def workshop(t, isolated):
    def play(kind, point=50, depth=90, key=53, **settings):
        return strike(t, key, .84, .94, **isolated, preparation=kind, prep_point=point,
                      prep_depth=depth, **settings)

    raw = play("open")
    midpoint = play("harmonic")
    third = play("harmonic", 100 / 3)
    root = 440 * 2 ** ((53 - 69) / 12)
    upper = 2 * root + .08
    t.over("At half length the first partial meets the finger",
           raw.tone(root, .17, .76) - midpoint.tone(root, .17, .76), 44)
    t.near("Its second partial has a node there",
           midpoint.tone(upper, .17, .76), raw.tone(upper, .17, .76), 3)
    t.over("At a third of the length the third partial wins",
           third.tone(3 * root + .34, .17, .76) - third.tone(upper, .17, .76), 38)
    felt = play("felt", 23)
    t.over("The broad felt damps even the nodes",
           raw.level(.52, .88) - felt.level(.52, .88), 14)
    t.over("Felt softens the attack", raw.brightness() - felt.brightness(), 2)

    # At the centre the mass-loaded equation simplifies to
    # cot(q/2) = mass * q/2. This estimate uses neither the general shape
    # equation nor the phase rotations that put the root between two modes.
    depth = .51
    mass = (.034 + .79 * depth) * depth * 2 ** ((53 - 62) / 41)
    q = 1.
    for _ in range(6):
        q += (1 / math.tan(q) - mass * q) / (math.sin(q) ** -2 + mass)
    expected = root * q * 2 / math.pi
    clamped = play("bolt", depth=100 * depth)
    t.over("The bolt lowers the first bending frequency",
           clamped.tone(expected, .15, .83) - clamped.tone(root, .15, .83), 28)
    t.over("The second mode stays on pitch under the bolt",
           clamped.tone(upper, .15, .83) - clamped.tone(2 * expected, .15, .83), 28)
    t.over("The bolt transmits the lowered mode", clamped.tone(expected, .15, .83), -53)

    bead = play("bead", 18, 70)
    # A bouncing mass exchanges energy with the wire after the blow.
    # Isolate the changes between two otherwise identical strikes.
    dry, wet = raw.channel(.12, .43), bead.channel(.12, .43)
    t.over("The bead keeps moving after the hammer leaves",
           db(sum((x - y) ** 2 for x, y in zip(dry, wet)) / len(dry)), -62)
    # Use a different duration to force a fresh sandbox instance.
    repeat = strike(t, 53, .84, 1.05, preparation="bead", prep_point=18, prep_depth=70, **isolated)
    t.ok("A fixed bead start repeats exactly",
         all(bead.channel(0, .92, ch) == repeat.channel(0, .92, ch) for ch in (0, 1)))
    for kind in ("bolt", "bead", "harmonic", "felt"):
        t.ok(kind + " at zero leaves the note intact", play(kind, depth=0).audio == raw.audio)
    t.ok("Outside a preparation the wire is untouched",
         play("bolt", depth=51, low_key=54, high_key=69).audio == raw.audio)
    t.ok("Swapping the two inclusive limits keeps the preparation",
         play("bolt", depth=51, low_key=81, high_key=53).audio == clamped.audio)
    held = [note(53, .84, length=.94)]
    swap = take(t, held, .97, [move("preparation", .22, "open"), move("prep_point", .31, 9),
                                move("prep_depth", .39, 0), move("low_key", .52, 62)],
                preparation="bead", prep_point=18, prep_depth=70, **isolated)
    t.ok("Moving the object leaves a sounding string alone", swap.audio == bead.audio)
    for rate in (8000, 44100, 96000):
        for obj in ("bead", "bolt"):
            bank = t.dsp(sample_rate=rate, clean=True, seconds=.64, signals=["notes"],
                         notes=[note(k, .82, length=.22) for k in (21, 36, 59, 85, 108)],
                         patch={"params": {"preparation": obj, "prep_depth": 100, "prep_point": 3}})
            t.within(f"{obj} from bass to treble at {rate}", bank.read("peak"), -31, -2)

    def wheel(value):
        events = [(0, 0xb0, 1, value), (98, 0x90, 53, 108), (778, 0x80, 53, 0)]
        return Take(t.midi(events, preset="Mute on the wheel", seconds=.83, tail_s=.1))

    t.over("The wheel lowers the felt before the blow",
           wheel(0).level(.51, .74) - wheel(127).level(.51, .74), 12)


def pedals(t, isolated):
    def play(events, **params):
        result = t.midi(events, {**isolated, **params}, seconds=1.25, tail_s=.1)
        return Take({"signals": [result], "sample_rate": 48000})

    def lift(depth, **params):
        return play([(0, 0x90, 57, 104), (50, 0xb0, 64, depth), (140, 0x80, 57, 0),
                     (800, 0xb0, 64, 0)], **params)

    rail = {n: lift(n) for n in (0, 32, 64, 96, 127)}
    t.rising("CC64 gives continuous damper travel",
             {n: x.level(.37, .55) for n, x in rail.items()})
    t.over("A half-pedalled wire still loses energy",
           rail[127].level(.44, .7) - rail[64].level(.44, .7), 4)
    t.over("CC64 up damps the wire",
           rail[127].level(.58, .76) - rail[127].level(1.02, 1.17), 30)
    panel = lift(32, sustain=100)
    t.near("Panel and MIDI produce the same lift", panel.level(.48, .69),
           rail[127].level(.48, .69), .03)
    t.over("Returning the foot leaves the panel pedal down",
           panel.level(1.02, 1.17) - rail[127].level(1.02, 1.17), 30)

    caught = play([(0, 0x90, 57, 104), (100, 0xb0, 66, 127), (180, 0x80, 57, 0),
                   (260, 0x90, 61, 104), (420, 0x80, 61, 0), (850, 0xb0, 121, 0)], release=148)
    t.over("CC66 catches the key already down",
           caught.tone(220, .57, .82) - caught.tone(277.18, .57, .82), 28)
    t.over("Reset controllers releases the captured damper",
           caught.tone(220, .57, .82) - caught.tone(220, .99, 1.16), 36)
    keys = [(10, 0x90, 57, 104), (300, 0x80, 57, 0)]
    soft = play([(0, 0xb0, 67, 127), *keys])
    t.over("CC67 shifts the hammer before the strike", play(keys).level() - soft.level(), 1.5)
    t.near("Shifted contact matches Soft", soft.brightness(), play(keys, soft=100).brightness(), .03)


def dampers(t, isolated):
    short = strike(t, 57, .83, .92, decay=48, **isolated)
    long = strike(t, 57, .83, .92, decay=169, **isolated)
    t.over("Decay acts while held", long.level(.69, .88) - short.level(.69, .88), 5)
    strike_and_lift = [note(57, .83, length=.14)]
    fast = take(t, strike_and_lift, .84, release=120, **isolated)
    slow = take(t, strike_and_lift, .84, release=980, **isolated)
    t.over("Release sets the damper loss", slow.level(.28, .36) - fast.level(.28, .36), 24)

    def pedal(start, depth):
        return take(t, strike_and_lift, 1.2, [move("sustain", start, depth), move("sustain", .81, 0)],
                    **isolated)

    half, full = pedal(.05, 50), pedal(.05, 100)
    catch, missed = pedal(.185, 100), pedal(.50, 100)
    t.rising("Continuous lift changes damping", {d: x.level(.37, .51)
                                                for d, x in ((0, fast), (50, half), (100, full))})
    t.over("A half pedal still damps", full.level(.5, .72) - half.level(.5, .72), 4)
    t.over("The pedal catches a still moving string", catch.level(.58, .77) - missed.level(.58, .77), 32)
    t.over("Catching cannot restore energy", full.level(.58, .77) - catch.level(.58, .77), 3)
    t.over("Pedal up damps the catch", catch.level(.58, .76) - catch.level(1.02, 1.17), 30)

    notes = [note(57, .8, 0, .18), note(61, .8, .26, .16)]
    held = take(t, notes, 1.2, [move("sostenuto", .1, True), move("sostenuto", .85, False)],
                release=148, **isolated)
    t.over("Sostenuto catches only the earlier key",
           held.tone(220, .57, .82) - held.tone(277.18, .57, .82), 28)
    t.over("Sostenuto up returns that damper",
           held.tone(220, .57, .82) - held.tone(220, .99, 1.16), 36)

    for piano, first_open in (("grand", 89), ("old", 86), ("studio", 89)):
        closed = take(t, [note(first_open - 1, length=.093)], .5, piano=piano, release=90,
                      **isolated)
        # These wires can ring for longer than the default release probe.
        ringing = take(t, [note(first_open, length=.093)], 10, piano=piano, release=90,
                       **isolated)
        t.over(piano + " last damper leaves the next key open",
               ringing.level(.25, .41) - closed.level(.25, .41), 25)
        t.under(piano + " undamped wire dies away", ringing.level(9.1, 9.5), -98)

    pedal_only = [move("sustain", .11, 100), move("sustain", .42, 0)]
    # Listen to both stops of the linkage before the first key moves.
    muted = take(t, [note(60, start=.7)], .87, pedal_only, mechanics=0)
    audible = take(t, [note(60, start=.7)], .87, pedal_only, mechanics=75)
    t.silent("Action mutes the linkage", muted.level(0, .66))
    t.over("Pressing the pedal moves the rail", audible.level(.11, .25), -66)
    t.over("Lifting the pedal returns the rail", audible.level(.42, .56), -66)

    # Hold a key almost silently and sound its octave below. After the lower
    # damper lands, a matching open string can keep vibrating on its own.
    def coupling(key, amount):
        notes = [note(key, .004, 0, .76), note(45, .89, .04, .17)]
        params = {**isolated, "sympathy": amount, "release": 90}
        return take(t, notes, .88, **params).tone(220, .38, .68)

    response = coupling(57, 100)
    t.over("Sympathetic response favours a matching key", response - coupling(58, 100), 20)
    t.over("Sympathy controls the shared bridge", response - coupling(57, 0), 20)

    # By the second stroke the first key's own vibration and its return
    # noise have died away. Its damper position still matters.
    def silent_key(key, latch):
        notes = [note(key, .0001, 0, .08 if latch else 1.83), note(45, .88, 1.12, .17)]
        changes = [move("sostenuto", .05, True), move("sostenuto", 1.83, False)] if latch else ()
        params = {**isolated, "sympathy": 100, "release": 90}
        return take(t, notes, 2.0, changes, **params).tone(220, 1.47, 1.80)

    closed = silent_key(58, False)
    for latch, label in ((False, "A held silent key"), (True, "A key caught by sostenuto")):
        open_wire = silent_key(57, latch)
        t.over(label + " can respond to a later chord", open_wire, -84)
        t.over(label + " still has its damper up", open_wire - closed, 24)


def microphones(t):
    mono = strike(t, 52, width=0)
    t.ok("Coincident microphones are mono", mono.channel(0, .25) == mono.channel(0, .25, 1), "")
    pair = strike(t, 52, width=125)
    side = [a - b for a, b in zip(pair.channel(0, .25), pair.channel(0, .25, 1))]
    t.over("Spreading the pair recovers a side signal", db(sum(x*x for x in side) / len(side)), -47)
    trim = strike(t, 52, width=125, level=-12)
    t.near("Trim follows the pair in dB", trim.level() - pair.level(), -12, .02)
    close = strike(t, 62, .96, distance=0, room=0)
    far = strike(t, 62, .96, distance=100, room=0)
    t.over("Distant microphones soften the attack", close.brightness() - far.brightness(), 1)
    def tap(room=0, body=0, mechanics=0):
        return take(t, [note(62, .96, length=.075)], .55, mechanics=mechanics, release=90,
                    room=room, sympathy=0, body=body)

    dry, wet = tap(), tap(room=92)
    t.over("The room outlasts the dry sound", wet.level(.36, .50) - dry.level(.36, .50), 14)
    board = tap(body=100)
    residual = [a - b for a, b in zip(board.channel(0, .12), dry.channel(0, .12))]
    t.over("Soundboard contributes to the radiated pressure",
           db(sum(x*x for x in residual) / len(residual)), -54)
    release = tap(mechanics=100)
    t.over("Key return sounds after damping", release.level(.21, .29) - dry.level(.21, .29), 11)


def editor(t):
    def click(x, y):
        return {"action": "click", "x": x, "y": y}

    def drag(x, y, u, v):
        return {"action": "drag", "x": x, "y": y, "to_x": u, "to_y": v}

    change = t.preview([click(460, 45), click(307, 471), click(456, 476), drag(605, 484, 605, 438)])
    t.ok("Select the upright action", change.get("piano") == "old", t.show(change))
    t.ok("Soft and sostenuto latch", change.get("soft") == 100 and change.get("sostenuto"), t.show(change))
    t.near("The pedal can stop halfway", change.get("sustain", -1), 50, .1)
    changes = t.preview([drag(355, 293, 322, 223)])
    t.within("Drag the left mic out", changes.get("width", 0), 128, 130)
    t.within("Drag the pair away", changes.get("distance", 0), 61, 63)
    resets = t.preview([{"action": "double_click", "x": 475, "y": 231}],
                       patch={"params": {"distance": 70, "width": 4}})
    t.near("Restore the mic distance", resets.get("distance", -1), 26, .1)
    t.near("Restore the mic width", resets.get("width", -1), 100, .1)
    knobs = t.preview([drag(60, 139, 60, 96), drag(832, 359, 832, 316),
                       {"action": "wheel", "x": 51, "y": 472, "steps": 2}])
    t.near("Turn the felt dial", knobs.get("voicing", -1), 50, .1)
    t.near("Turn the room dial", knobs.get("room", -1), 42, .1)
    t.near("Tune with the wheel", knobs.get("tuning", -1), 441, .1)
    keys = t.preview([drag(29, 532, 950, 601), click(456, 542)])
    t.ok("Playing the keyboard leaves the patch intact", not keys, t.show(keys))

    def key(name, **mods):
        return {"action": "key", "key": name, **mods}

    edits = t.preview([click(82, 34), key("w"), key("3"), click(414, 261), key("Up", shift=True),
                       {**drag(801, 604, 362, 604), "shift": True}])
    t.ok("W opens the workshop and 3 selects harmonics", edits.get("preparation") == "harmonic")
    t.near("Hit the exact third", edits["prep_point"], 100 / 3, .0001)
    t.near("Nudge the pressure by a tenth", edits["prep_depth"], 65.1, .001)
    t.ok("Shift-drag selects an ascending range either way",
         (edits["low_key"], edits["high_key"]) == (52, 95))
    edits = t.preview([click(910, 457), click(597, 127), drag(494, 215, 614, 190),
                       drag(416, 378, 356, 378)])
    t.ok("Clamp a bolt to the string", edits.get("preparation") == "bolt")
    t.near("Drag toward the bridge", edits["prep_point"], 75, .01)
    t.near("Lift to add mass", edits["prep_depth"], 85, .01)
    t.within("Drag the low split point", edits["low_key"], 39, 43)
    edits = t.preview([click(898, 453), key("5"), key("Tab"), key("Tab"), key("Right"),
                       key("Tab"), key("Left"), key("Escape"), drag(355, 293, 322, 223)])
    t.ok("Place the bead by keyboard", edits.get("preparation") == "bead")
    t.near("Tab to Position", edits["prep_point"], 51, .01)
    t.near("Tab to Amount", edits["prep_depth"], 64, .01)
    t.within("Escape gives the microphones back", edits["width"], 128, 130)
