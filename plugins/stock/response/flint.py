# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Flint's tuning, contact, sounding bodies, rolls, section map and playing surface."""

import math

from harness import note
from sound import read_float


RATE = 48000
SECTION = (36, 35, 37, 38, 39, 40, 41, 76, 77, 75, 72, 69,
           49, 50, 51, 59, 48, 46, 67, 68, 56, 54, 53, 55,
           78, 79, 80, 81, 82, 83, 61, 60, 63, 62, 65, 64)


def db(power):
    return 10.0 * math.log10(max(power, 1e-20))


def read(path, seconds, rate):
    actual, channels, samples = read_float(path)
    count = 2 * round(seconds * rate)
    if actual != rate or channels != 2 or len(samples) < count:
        raise ValueError("Expected a complete stereo percussion render at the test rate")
    return samples[:count]


def play(t, desk, notes, seconds=1.0, *, rate=RATE, automate=(), long_tail=False, **overrides):
    params = {"instrument": desk, "variation": 0, "hall": 0, "damping": 89, **overrides}
    args = {"automation": list(automate)} if automate else {}
    result = t.dsp(signals=["notes"], save=True, notes=notes, patch={"params": params},
                   seconds=seconds, sample_rate=rate, **args)
    # Resonant metals and undamped low bars can outlast the five-second probe.
    issues = [p for p in result["problems"] if not (long_tail and p.startswith("still sounding"))]
    t.ok(f"{desk}, {rate} Hz, {len(notes)} notes, no unexpected problems", not issues, issues)
    return read(result.sig["path"], seconds, rate)


def window(x, start, end):
    return x[2 * round(start * RATE):2 * round(end * RATE)]


def level(x):
    return db(sum(v * v for v in x) / len(x))


def brightness(x):
    """The first difference relative to the sound, in dB."""
    difference = sum((v - w) ** 2 for v, w in zip(x, x[2:]))
    return db(difference / max(1e-20, sum(v * v for v in x)))


def tone(x, hz, rate=RATE):
    """Project both microphones onto a mode without summing their phases."""
    c = 2 * math.cos(2 * math.pi * hz / rate)
    power = 0
    for channel in range(2):
        a, b = 0.0, 0.0
        for sample in x[channel::2]:
            a, b = sample + c * a - b, a
        power += a * a + b * b - c * a * b
    return db(power / (len(x) / 2) ** 2)


def pitched(t, text, x, hz):
    target = tone(x, hz)
    nearby = max(tone(x, hz * 2 ** (k / 12)) for k in (-1, 1))
    t.over(text + ", audible partial", target, -62)
    t.over(text + ", dB over either adjacent semitone", target - nearby, 9)


def keyboard(t):
    # The same key plays untransposed, an octave up, and two octaves up.
    c = 440 * 2 ** (-9 / 12)
    held = [note(60, 0.88, length=0.94)]
    bar = play(t, "marimba", held)
    pitched(t, "Marimba C4", window(bar, 0.14, 0.77), c)
    wood = play(t, "xylophone", held)
    pitched(t, "Xylophone written C4", window(wood, 0.08, 0.36), 2 * c)
    metal = play(t, "glockenspiel", held)
    pitched(t, "Glockenspiel written C4", window(metal, 0.16, 0.76), 4 * c)
    concert = play(t, "glockenspiel", [note(84, 0.88, length=0.94)], notation="concert")
    pitched(t, "Glockenspiel concert C6", window(concert, 0.16, 0.76), 4 * c)
    t.ok("Changing the spelling of a glockenspiel note keeps the same bar", metal == concert)
    bell = play(t, "tubular_bells", held)
    # The fourth mode gives the octave. A free tube's sixth mode misses
    # the fourth harmonic by much more than a bin in this window.
    body = window(bell, 0.055, 0.53)
    pitched(t, "Tube fourth mode", body, 2 * c)
    bent = 2 * c * (6.5 / 4.5) ** 2 * math.sqrt((1 + 0.00246 * 4.5**2) / (1 + 0.00246 * 6.5**2))
    t.over("The next strong tube partial is dispersive", tone(body, bent) - tone(body, 4 * c), 12)
    drum = play(t, "timpani", [note(48, 0.57, length=0.92)])
    pitched(t, "Timpani C3", window(drum, 0.18, 0.74), c / 2)
    t.rising("Xylophone falls away first, the bell last",
             {name: level(window(x, 0.71, 0.86)) - level(window(x, 0.02, 0.12))
              for name, x in [("wood", wood), ("bar", bar), ("bell", bell)]})


def contact(t):
    notes = [note(55, v, i * 0.36, 0.12) for i, v in enumerate((0.28, 0.63, 0.96))]
    touch = play(t, "marimba", notes)
    sections = [window(touch, i * 0.36, i * 0.36 + 0.08) for i in range(3)]
    t.rising("Strike level by velocity", {n["velocity"]: level(x) for n, x in zip(notes, sections)})
    t.over("Loud accents open the top of the sound", brightness(sections[2]) - brightness(sections[0]), 5)
    held = [note(55, 0.84, length=0.94)]
    soft = play(t, "marimba", held, hardness=6)
    hard = play(t, "marimba", held, hardness=94)
    t.over("Harder tips brighten a fixed velocity", brightness(window(hard, 0, 0.095))
           - brightness(window(soft, 0, 0.095)), 6)
    centre = play(t, "marimba", held, position=0)
    edge = play(t, "marimba", held, position=57)
    t.over("The second bending mode has a node at the centre",
           tone(window(edge, 0.01, 0.11), 786) - tone(window(centre, 0.01, 0.11), 786), 19)
    short = play(t, "marimba", held, ring=32, hardness=6)
    t.over("Ring sets the held decay", level(window(soft, 0.76, 0.91)) - level(window(short, 0.76, 0.91)), 14)
    released = [note(55, 0.83, length=0.25)]
    free = play(t, "marimba", released, damping=0, long_tail=True)
    stopped = play(t, "marimba", released, damping=100)
    t.ok("Damping leaves the attack alone", window(free, 0, 0.24) == window(stopped, 0, 0.24))
    t.over("The palm stops a released bar", level(window(free, 0.48, 0.59))
           - level(window(stopped, 0.48, 0.59)), 50)
    pair = [note(55, 0.73, start=i * 0.48) for i in range(2)]
    for variation in (0, 84):
        x = play(t, "marimba", pair, variation=variation)
        same = window(x, 0, 0.10) == window(x, 0.48, 0.58)
        t.ok(f"Repeated hits at variation {variation}% {'match' if variation == 0 else 'differ'}",
             same == (variation == 0))


def hand_rate(x):
    # The high end of the sound pulses with each brush of the mallet.
    hop = 2 * (RATE // 250)
    envelope = []
    for i in range(0, len(x) - hop, hop):
        for ch in (0, 1):
            frames = x[i + ch:i + ch + hop + 2:2]
            envelope.append(db(sum((a - b) ** 2 for a, b in zip(frames, frames[1:]))))
    offset = sum(envelope) / len(envelope)
    motion = [sample - offset for sample in envelope]
    return max((i / 10 for i in range(100, 161)), key=lambda f: tone(motion, f, 250))


def rolls(t):
    held = [note(48, 0.84, length=1.82)]
    single = play(t, "timpani", held, 2.3)
    tremolo = play(t, "timpani", [note(84, 0.84, length=1.82)], 2.3)
    t.ok("The roll key and the stroke switch use the same kettle",
         tremolo == play(t, "timpani", held, 2.3, stroke="roll"))
    t.over("The upper register rolls while held", level(window(tremolo, 1.3, 1.8))
           - level(window(single, 1.3, 1.8)), 17)
    t.under("Lifting the roll key stops the hands", level(window(tremolo, 2.13, 2.28)), -95)
    swell = play(t, "timpani", held, 2.3, stroke="swell", rise=1590)
    t.rising("Swell grows through the phrase",
             {start: level(window(swell, start, start + 0.39)) for start in (0.02, 0.65, 1.36)})
    changing = play(t, "timpani", held, 2.3, stroke="roll", strength=49,
                    automate=[{"param": "strength", "at_s": 0.81, "value": 109}])
    t.over("Live force change reaches the next strokes",
           level(window(changing, 1.1, 1.75)) - level(window(changing, 0.21, 0.79)), 9)
    for velocity, spread, expected in [(0.54, 38, 12.6), (0.92, 38, 13.9), (0.92, 0, 12.6)]:
        x = play(t, "timpani", [note(88, velocity, length=3.95)], 4, variation=spread)
        t.near(f"Hand rate for timpani at velocity {velocity} with {spread}% variation",
               hand_rate(window(x, 0.2, 3.9)), expected, 0.5)
    for speed in (6, 17):
        x = play(t, "xylophone", [note(84, 0.84, length=1.0)], 1.3,
                 stroke="roll", roll_rate=speed, ring=24)
        active = [level(window(x, i * 0.002, i * 0.002 + 0.002)) > -38 for i in range(500)]
        attacks = sum(a and not b for a, b in zip(active, [False] + active))
        t.near(f"Alternating hands at {speed} strokes per second", attacks, speed, 0)


def section(t):
    take = play(t, "section", [note(k, 0.9, i * 0.22, 0.09) for i, k in enumerate(SECTION)],
                len(SECTION) * 0.22, damping=100)
    sounds = {key: window(take, i * 0.22, i * 0.22 + 0.09) for i, key in enumerate(SECTION)}
    quiet = [key for key, x in sounds.items() if level(x) < -50]
    t.ok("Every section key speaks", not quiet, quiet)
    t.rising("Bass drum, snare, rim and triangle grow brighter",
             {k: brightness(sounds[k]) for k in (36, 38, 37, 79)})
    t.over("Wires add treble to the snare", brightness(sounds[38]) - brightness(sounds[40]), 7)
    t.over("The hand drum rings more strongly than a fingertip tap",
           level(sounds[63]) - level(sounds[62]), 7)
    rolls = [note(k, 0.79, i * 1.3, 1.05) for i, k in enumerate((39, 41, 48, 55))]
    pieces = [note(k, 0.79, i * 1.3, 1.05) for i, k in enumerate((38, 40, 51, 53))]
    gestures = play(t, "section", rolls, 5.2)
    t.ok("The four section roll keys agree with the stroke switch",
         gestures == play(t, "section", pieces, 5.2, stroke="roll"))
    t.over("All four keep striking while held",
           min(level(window(gestures, start + 0.66, start + 0.96)) for start in (0, 1.3, 2.6, 3.9)), -42)
    strong = play(t, "section", [note(51, 0.98, length=0.9)])
    gentle = play(t, "section", [note(51, 0.44, length=0.9)])
    t.over("The suspended cymbal brightens after the mallet leaves",
           brightness(window(strong, 0.28, 0.58)) - brightness(window(strong, 0, 0.041)), 4)
    t.over("A soft cymbal stroke leaves little high splash",
           brightness(window(strong, 0.28, 0.58)) - brightness(window(gentle, 0.28, 0.58)), 9)
    t.over("The stick excites high modes right away",
           brightness(sounds[59]) - brightness(sounds[51]), 7)
    swell = play(t, "section", [note(48, 0.99, length=1.59)], 1.8,
                 stroke="swell", rise=1220, roll_rate=10.3)
    t.over("A cymbal swell grows from a low hum into a wash of treble",
           brightness(window(swell, 1.21, 1.54)) - brightness(window(swell, 0, 0.22)), 13)
    for ringing, mute in ((51, 50), (79, 78), (36, 35)):
        first = [note(ringing, 0.93, length=0.95)]
        open_hit = play(t, "section", first)
        closed = play(t, "section", first + [note(mute, 0.66, 0.36, 0.03)])
        t.over(f"{mute} chokes the sound on {ringing}", level(window(open_hit, 0.69, 0.86))
               - level(window(closed, 0.69, 0.86)), 25)
    short = play(t, "section", [note(50, 0.91, length=0.85)])
    caught = play(t, "section", [note(49, 0.86, length=0.95), note(50, 0.91, 0.36, 0.49)])
    t.over("Catching the cymbals avoids a second clash",
           level(window(short, 0.048, 0.128)) - level(window(caught, 0.408, 0.488)), 19)
    t.over("A short clash closes even with the key held",
           level(window(short, 0.25, 0.30)) - level(window(short, 0.64, 0.71)), 38)
    tree = play(t, "section", [note(83, 0.91, length=2.02)], 2.5)
    t.over("The sweep keeps striking cups after the first second", level(window(tree, 1.22, 1.67)), -42)
    blank = t.dsp(signals=["notes"], notes=[note(66)], patch={"params": {"instrument": "section"}})
    t.silent("Unmapped section keys stay silent", blank.read("peak"))


def snares(t):
    # The wire bed should chatter after the direct impact has passed.
    # The second difference favours the coils over the two drumheads.
    def treble(x):
        return [(c - 2 * b + a) ** 2 for a, b, c in zip(x, x[2:], x[4:])]

    def arrival(x, fraction):
        y = treble(x)
        threshold = sum(y) * fraction
        for i, energy in enumerate(y):
            threshold -= energy
            if threshold <= 0:
                return i * 500.0 / RATE
        raise ValueError("expected a snare contact")

    blow = [note(38, 0.91, length=0.31)]
    loose, normal, tight = [
        play(t, "section", blow, 0.48, tension=tension) for tension in (0, 50, 100)]
    t.within("Wire rattle follows the tip by several milliseconds", arrival(normal, 0.05), 10, 25)
    t.over("Tighter wires catch the head sooner", arrival(loose, 0.05) - arrival(tight, 0.05), 5)
    t.over("Tightening the wires shortens their chatter", arrival(loose, 0.9) - arrival(tight, 0.9), 23)
    field = [note(40, 0.91, length=0.31)]
    t.ok("Wire tension leaves the loose head alone",
         play(t, "section", field, 0.48, tension=0) == play(t, "section", field, 0.48, tension=100))
    roll = [note(41, 0.91, length=0.96)]
    free = play(t, "section", roll, 1.18, squeeze=0)
    pressed = play(t, "section", roll, 1.18, squeeze=50)
    # With no rebounds, high frequencies have time to fall away.
    def floor(x):
        bursts = [sum(treble(window(x, k * 0.004, k * 0.004 + 0.008))) for k in range(10, 222)]
        return db(sorted(bursts)[len(bursts) // 5])

    t.over("Rebounds fill the spaces between alternate hands", floor(pressed) - floor(free), 8)
    t.under("Release cuts off both sticks", level(window(pressed, 1.1, 1.18)), -98)
    for rate in (8000, 44100, 96000, 192000):
        accent = [note(39, 0.98, length=0.5)]
        args = {"rate": rate, "squeeze": 98, "variation": 97, "roll_rate": 24, "ring": 197}
        first = play(t, "section", accent, 0.78, **args)
        again = play(t, "section", accent, 0.78, **args)
        t.ok(f"Rapid wire contacts at {rate} Hz repeat on a fresh drum", first == again)
        t.within(f"Rapid wire contacts at {rate} Hz stay bounded", max(map(abs, first)), 0.1, 1.0)


def stage(t):
    n = [note(60, 0.84, length=0.12)]
    mono = play(t, "marimba", n, width=0)
    stereo = play(t, "marimba", n, width=104)
    t.ok("Zero width folds down to mono", mono[::2] == mono[1::2])
    t.ok("Spaced microphones differ", stereo[::2] != stereo[1::2])
    hall = play(t, "marimba", n, hall=87)
    t.over("Reflections survive the hand damper", level(window(hall, 0.42, 0.69)), -66)
    soft = play(t, "marimba", n, width=0, volume=-20.5)
    t.near("Volume in dB", level(soft) - level(mono), -12.0, 0.08)
    retuned = play(t, "marimba", [note(60, 0.88, length=0.95)],
                   automate=[{"param": "tuning", "at_s": 0.31, "value": 100},
                             {"param": "instrument", "at_s": 0.46, "value": "section"}])
    pitched(t, "A ringing bar retunes and survives a change of desk", window(retuned, 0.54, 0.93), 277.18)
    dense = play(t, "timpani", [note(k, 0.94, (k - 38) * 0.004, 1.18) for k in range(38, 54)],
                 1.59, stroke="roll", roll_rate=24, ring=172, variation=53, hardness=81,
                 damping=100, volume=6, width=145, hall=26)
    middle = window(dense, 0.18, 1.12)
    t.under("Sixteen rolling drums retain headroom under sustained overload",
            sum(abs(v) > 0.82 for v in middle) / len(middle), 0.12)
    loose = play(t, "timpani", [note(12, 0.7, 0, 1.53)], 1.9, stroke="roll", roll_rate=24,
                 ring=172, variation=53, hardness=81, damping=100, volume=6, width=145, hall=26)
    t.under("Repeated impacts below the named range do not build steady pressure",
            max(abs(sum(loose[ch::2])) * 2 / len(loose) for ch in (0, 1)), 0.002)
    rush = [note(k, 1, i * 0.003, 0.34) for i, k in enumerate(SECTION)]
    for sr in (8000, 44100, 96000, 384000):
        result = t.dsp(signals=["notes"], notes=rush, seconds=0.75, sample_rate=sr,
                       patch={"params": {"instrument": "section", "stroke": "roll", "roll_rate": 24,
                                         "width": 150, "volume": 6, "damping": 100, "hall": 56,
                                         "variation": 100, "ring": 200}}, clean=True)
        t.within(f"Steals and overlapping rolls at {sr} Hz", result.read("peak"), -9, 0)


def names(t):
    plugin = {"plugin": t.plugin}
    instance = {"instance": "${p.instance}"}
    steps = [{"command": "plugin.load", "args": plugin, "as": "p"}]
    for desk in ("xylophone", "glockenspiel", "timpani", "section"):
        params = {"instrument": desk}
        steps.extend([{"command": "patch.merge", "args": {**instance, "patch": {"params": params}}},
                      {"command": "plugin.describe", "args": instance}])
    results = t.sandbox.exec({"batch": {"steps": steps}})["results"]
    xylophone, glock, timpani, kit = [
        {row["key"]: row["name"] for row in result["note_names"]} for result in results[2::2]]
    t.ok("Host names show the sounding pitch", xylophone[60] == "C5" and glock[60] == "C6")
    t.ok("All 25 kettledrum pitches have a roll key", len(timpani) == 50 and all(
        timpani[k + 36] == timpani[k] + " roll" for k in range(36, 61)))
    t.ok("The section names match the playing surface", set(kit) == set(SECTION), sorted(kit))
    t.ok("Names identify articulations", "roll" in kit[39] and "triangle" in kit[80] and "stick" in kit[59])
    patches = t.sandbox.exec({"command": "preset.list", "args": {**plugin, "source": "factory"}})["presets"]
    loads = steps[:1]
    for preset in patches:
        args = {**instance, "name": preset["name"], "source": "factory"}
        loads.extend([{"command": "preset.load", "args": args},
                      {"command": "patch.get", "args": instance}])
    loaded = [x["patch"] for x in t.sandbox.exec({"batch": {"steps": loads}})["results"][2::2]]
    desks = {p["name"]: p["params"].get("instrument", "marimba") for p in loaded}
    t.ok("Every factory patch loads the desk in its name", len(desks) == len(patches)
         and len(set(desks.values())) == 6
         and all(name.split(" · ")[0].lower().replace(" ", "_") == desk
                 for name, desk in desks.items()), len(desks))
    t.ok("A timpani roll puts the force of the hands on the wheel",
         any(desks[p["name"]] == "timpani" and p["params"].get("stroke") == "roll"
             and p.get("routes", {}).get("modwheel>strength", {}).get("amount", 0) > 0
             for p in loaded))


def check(t):
    stock = t.dsp(clean=True)
    t.near("No latency", stock["latency"], 0, 0)
    t.pitch("Middle-register marimba A", stock.read("pitch", 1), 440)
    t.silent("No incoming notes", stock.read("peak", 2))
    for meter in ("peak_l", "peak_r"):
        t.within(f"Output meter {meter}", stock.read(meter), -42, 0)
    names(t)
    keyboard(t)
    contact(t)
    rolls(t)
    section(t)
    snares(t)
    stage(t)


def editor(t):
    desk = {"params": {"instrument": "section"}}
    controls = t.preview([{"action": "click", "x": 336, "y": 377},
                          {"action": "click", "x": 627, "y": 377}], patch=desk)
    t.near("The wire clamp sets tension", controls["tension"], 18.09, 0.03)
    t.near("The second rail changes roll pressure", controls["squeeze"], 93.62, 0.03)
    fine = t.preview([{"action": "drag", "x": 366, "y": 377, "to_x": 412, "to_y": 377,
                       "shift": True}], patch=desk)
    t.within("Shift moves the wire clamp by a tenth", fine["tension"], 54.7, 55.1)
    bank = t.preview([{"action": "click", "x": 487, "y": 45},
                      {"action": "click", "x": 871, "y": 377}])
    t.ok("Glockenspiel and concert pitch", bank == {"instrument": "glockenspiel", "notation": "concert"}, bank)
    phrase = t.preview([{"action": "click", "x": 729, "y": 42},
                        {"action": "click", "x": 177, "y": 444},
                        {"action": "drag", "x": 116, "y": 528, "to_x": 148, "to_y": 528},
                        {"action": "click", "x": 157, "y": 314},
                        {"action": "press", "x": 119, "y": 178, "shift": True}])
    t.ok("Change the swell and play a roll on the first drum", phrase.get("instrument") == "timpani"
         and phrase.get("stroke") == "swell" and phrase.get("rise", 0) > 3000, phrase)
    drag = t.preview([{"action": "drag", "x": 305, "y": 489, "to_x": 305, "to_y": 440, "shift": True}])
    t.within("Shift gives fine mallet adjustments", drag["hardness"], 52.8, 53.2)
    reset = t.preview([{"action": "double_click", "x": 527, "y": 487}], patch={"params": {"ring": 186}})
    t.near("Reset ring", reset["ring"], 100, 0.01)
    for desk in ("marimba", "xylophone", "tubular_bells", "section"):
        change = t.preview([{"action": "drag", "x": 64, "y": 239, "to_x": 887, "to_y": 229}],
                           patch={"params": {"instrument": desk}})
        t.ok(f"A {desk} drag plays without changing the patch", not change, change)
