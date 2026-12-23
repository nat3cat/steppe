# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""The gestures, moving pitches, microphone feeds and note map of the acoustic kit."""

import math

from harness import note
from sound import db, read_float

RATE = 48000
PER_MS = 2 * (RATE // 1000)
DRY = {"room_monitor": "mute", "glue": 0}


def wave(path):
    rate, channels, audio = read_float(path)
    if rate != RATE or channels != 2:
        raise ValueError(f"expected stereo at {RATE} Hz, got {channels} channels at {rate} Hz")
    return audio


def play(t, events, seconds=.75, params=None, moves=None):
    r = t.dsp(signals=["notes"], sample_rate=RATE, seconds=seconds, save=True,
              notes=events, patch={"params": params or {}},
              clean=True, allow=("still sounding",), **({"automation": moves} if moves else {}))
    return wave(r.sig["path"])


def level(x, start, end, band="full"):
    """dBFS in a time window. The first difference favours the wires and bronze."""
    first, last = PER_MS * start, PER_MS * end
    if band == "bright":
        first = max(first, 2)
        values = (x[i] - x[i - 2] for i in range(first, last))
    elif band == "side":
        values = ((x[i] - x[i + 1]) * .5 for i in range(first, last, 2))
    else:
        values = x[first:last]
    n = (last - first) // (2 if band == "side" else 1)
    return 10 * math.log10(max(1.e-24, sum(v * v for v in values) / n))


def tone(x, start, end, lo, hi):
    """Strongest integer Hz and its dB level from a Hann-windowed Goertzel bank."""
    cut = x[start * PER_MS:end * PER_MS:2]
    step = math.tau / (len(cut) - 1)
    window = [s * (1 - math.cos(step * i)) for i, s in enumerate(cut)]

    def power(hz):
        pole = 2 * math.cos(math.tau * hz / RATE)
        a = b = 0.
        for v in window:
            a, b = v + pole * a - b, a
        return a * a + b * b - pole * a * b

    frequency = max(range(lo, hi + 1), key=power)
    return frequency, db(2 * math.sqrt(max(0, power(frequency))) / (len(window) - 1))


def pitch(x, start, end, lo, hi):
    return tone(x, start, end, lo, hi)[0]


def rattle(x, hz):
    """Relative modulation of the high-frequency power at the head pitch."""
    from cmath import exp

    length = 58 * RATE // 1000
    total = 0.
    harmonic = 0j
    for i in range(length):
        j = 7 * PER_MS + 2 * i
        power = (x[j + 2] - x[j]) ** 2 + (x[j + 3] - x[j + 1]) ** 2
        weighted = power * (1 - math.cos(math.tau * i / (length - 1)))
        total += weighted
        harmonic += weighted * exp(-1j * math.tau * hz * i / RATE)
    return db(2 * abs(harmonic) / total)


def hosts(t, params=None):
    steps = [{"command": "plugin.load", "args": {"plugin": t.plugin}, "as": "kit"}]
    if params:
        steps.append({"command": "patch.merge", "args": {"instance": "${kit.instance}",
                                                         "patch": {"params": params}}})
    steps.append({"command": "plugin.describe", "args": {"instance": "${kit.instance}"}})
    d = t.sandbox.exec({"batch": {"steps": steps}})["results"][-1]
    return {entry["key"]: entry["name"] for entry in d["note_names"]}


def check_map(t):
    names = hosts(t)
    t.ok("all factory strokes, catches and aliases have names",
         sorted(names) == [*range(19, 58), 59], sorted(names))
    for key, text in [(19, "Rimshot 1"), (26, "Hat on pedal"), (36, "Hard kick"), (38, "Snare 1"),
                      (39, "Snare 1 wires off"), (43, "Floor tom"), (48, "Mid tom"), (59, "Dark ride")]:
        t.ok(f"key {key} names {text}", names.get(key) == text, names.get(key))
    moved = hosts(t, dict(map_rim_one=38, map_bare_one=-1, map_floor=71, map_hat=48))
    t.ok("a collision names the first entry", moved.get(38) == names[19], moved.get(38))
    t.ok("aliases follow their default assignment and yield to an explicit one",
         moved.get(71) == names[41] and moved.get(48) == names[42] and
         not set(moved).intersection({19, 27, 39, 41, 42, 43}), sorted(moved))
    events = [note(39, .67), note(43, .58, .17), note(48, .48, .32)]
    targets = [note(27, .67), note(41, .58, .17), note(47, .48, .32)]
    t.ok("the three extra keys play exactly their named pieces", play(t, events) == play(t, targets))
    t.ok("a remap plays the same stroke at its new key",
         play(t, [note(71)], params={"map_hard_kick": 71}) == play(t, [note(36)]))
    disabled = t.dsp(signals=["notes"], notes=[note(36)], seconds=.4,
                     patch={"params": {"map_hard_kick": -1}})
    t.silent("unassigning a key disables it", disabled.read("peak"))


def check_heads(t):
    for key, early, late, search, attack, tail in [
            (36, (3, 47), (126, 310), (31, 84), (53, 70), (39, 46)),
            (41, (6, 82), (510, 910), (50, 106), (70, 84), (59, 64)),
            (50, (4, 48), (456, 810), (110, 183), (145, 163), (132, 139))]:
        x = play(t, [note(key, 1.)], 1.)
        t.within(f"key {key} attack pitch", pitch(x, *early, *search), *attack)
        t.within(f"key {key} settled pitch", pitch(x, *late, *search), *tail)
    raised = play(t, [note(50, 1.)], params={**DRY, "tom_tune": 6})
    t.within("six semitones raise the settled high tom by a tritone",
             pitch(raised, 335, 739, 155, 224), 187, 195)

    dry = play(t, [note(38, .92)], params=DRY)
    deep = play(t, [note(40, .91)], params=DRY)
    bare = play(t, [note(27, .92)], params=DRY)
    open_deep = play(t, [note(29, .91)], params=DRY)
    ghost = play(t, [note(25, .92)], params=DRY)
    hoop = play(t, [note(19, .92)], params=DRY)
    t.within("shallow snare head", pitch(dry, 7, 60, 155, 273), 195, 222)
    t.within("deeper snare head", pitch(deep, 7, 60, 105, 214), 139, 174)
    for name, hit, pitch_hz, bound in [("shallow", dry, 205.4, -13), ("deep", deep, 150.5, -9)]:
        direct = level(hit, 0, 6, "side") - level(hit, 0, 6)
        shell = level(hit, 9, 31, "side") - level(hit, 9, 31)
        t.over(f"the {name} snare spreads after the first pressure wave", shell - direct, 7)
        t.under(f"the {name} wires rebound independently of the fundamental",
                rattle(hit, pitch_hz), bound)
    t.over("wires add delayed high-frequency rattle",
           level(dry, 55, 141, "bright") - level(bare, 55, 141, "bright"), 6)
    for name, head, wired, low, high in (("shallow", bare, dry, 201, 209),
                                          ("deep", open_deep, deep, 146, 156)):
        t.within(f"the bare {name} head holds its tuning", pitch(head, 61, 132, 117, 256),
                 low, high)
        t.over(f"the unloaded {name} head keeps vibrating",
               level(head, 61, 132) - level(wired, 61, 132), 2)
    t.within("a full-strength ghost still sits below a backbeat",
             level(dry, 0, 28) - level(ghost, 0, 28), 7, 19)
    t.over("the ghost's wire noise rises after its tip",
           level(ghost, 18, 43, "bright") - level(ghost, 1, 7, "bright"), 2)
    t.over("a rimshot adds a sharp impact above the head",
           level(hoop, 1, 7, "bright") - level(dry, 1, 7, "bright"), 3)
    released = play(t, [note(38, .92)], params=DRY,
                    moves=[dict(param="wires", at_s=.041, value=0)])
    t.ok("throwing off the strainer leaves the attack intact",
         released[:41 * PER_MS] == dry[:41 * PER_MS])
    t.over("throwing it off damps the wires during the stroke",
           level(dry, 55, 140, "bright") - level(released, 55, 140, "bright"), 6)
    loose, tight = [play(t, [note(38, .92)], params={**DRY, "wire_tension": v}) for v in (10, 90)]
    t.over("a loose strainer rattles longer than a tight one",
           level(loose, 105, 201, "bright") - level(tight, 105, 201, "bright"), 7)
    listening = {**DRY, "snare_monitor": "solo", "sympathy": 100}
    buzz = play(t, [note(36, .92)], params=listening)
    t.within("the sympathetic rattle reaches the snare pair", level(buzz, 21, 49), -57, -40)
    muted = t.dsp(signals=["notes"], notes=[note(36, .92)], seconds=.25,
                  patch={"params": {**listening, "kick_monitor": "mute"}})
    t.silent("a muted kick cannot excite the strainer", muted.read("peak"))

    velocities = [note(38, v, .35 * i) for i, v in enumerate((.20, .48, .77, 1.))]
    x = play(t, velocities, 1.5, DRY)
    t.rising("a crescendo increases stroke energy",
             {v["velocity"]: level(x, i * 350, i * 350 + 60) for i, v in enumerate(velocities)})
    even = play(t, velocities, 1.5, {**DRY, "dynamics": 0})
    t.under("at zero dynamics a soft touch retains its weight",
            abs(level(even, 0, 54) - level(even, 1050, 1104)), 4.5)
    strokes = [note(36, .82, .121 * i) for i in range(8)]
    repeated = play(t, strokes, 1.25)
    peaks = [max(map(abs, repeated[i * 121 * PER_MS:(i * 121 + 32) * PER_MS])) for i in range(8)]
    t.over("equal velocities on a ringing head do not stamp identical attacks",
           db(max(peaks) / min(peaks)), .6)
    t.under("repeated strokes stay controlled", db(max(peaks) / min(peaks)), 9)
    strokes = [note(36, .82, .47 * i) for i in range(8)]
    spread = {}
    for amount in (0, 100):
        x = play(t, strokes, 3.8, {**DRY, "variation": amount})
        hits = [level(x, i * 470, i * 470 + 72) for i in range(8)]
        spread[amount] = max(hits) - min(hits)
    t.under("with variation down, the settled kicks keep their level", spread[0], .15)
    t.within("at full variation they move a few dB", spread[100], 1., 5.)


def check_plates(t):
    ringing = play(t, [note(46)], params=DRY)
    caught = play(t, [note(46), note(44, .83, .18)], params=DRY)
    tip = play(t, [note(46), note(54, .86, .18)], params=DRY)
    t.over("a chick catches a moving open hat",
           level(ringing, 412, 651) - level(caught, 412, 651), 31)
    t.under("the separate tip leaves the open plates in motion",
            abs(level(ringing, 512, 661) - level(tip, 512, 661)), .01)
    attack = slice(180 * PER_MS, 197 * PER_MS)
    t.over("the tip does add a transient",
           db(max(abs(a - b) for a, b in zip(ringing[attack], tip[attack]))), -36)

    pedal = [note(26)]
    states = {v: play(t, pedal, params={**DRY, "pedal": v}) for v in (0, 38, 100)}
    t.ok("the bottom of the controller reaches the closed stroke",
         states[0] == play(t, [note(42)], params=DRY))
    t.ok("the top of the controller reaches the open stroke", states[100] == ringing)
    t.rising("continuous pedal positions give progressively longer rings",
             {v: level(x, 192, 364) for v, x in states.items()})
    closing = play(t, pedal, params={**DRY, "pedal": 100},
                   moves=[dict(param="pedal", at_s=.171, value=0)])
    t.over("a controller closes the playing hat without a new note",
           level(states[100], 380, 552) - level(closing, 380, 552), 32)
    t.ok("the pedal has no effect before the event",
         closing[:171 * PER_MS] == states[100][:171 * PER_MS])
    t.ok("a fixed open stroke ignores the pedal",
         ringing == play(t, [note(46)], params={**DRY, "pedal": 0}))
    brush = play(t, [note(46, .24)], 2.6, DRY)
    t.within("a soft open tip excites the lighter ring",
             pitch(brush, 5, 38, 330, 718), 605, 650)
    t.within("a hard open stroke turns over the lower rim",
             pitch(ringing, 5, 38, 330, 718), 435, 478)
    initial = tone(brush, 162, 482, 615, 640)[1]
    frequency, held = tone(brush, 2190, 2510, 615, 640)
    t.within("the lighter ring survives the shimmer", frequency, 620, 631)
    t.within("two seconds of decay on the free upper plate", initial - held, 5, 15)
    rest = t.dsp(signals=["notes"], notes=[note(18)], seconds=.55,
                 automation=[dict(param="pedal", at_s=.12, value=100),
                             dict(param="pedal", at_s=.31, value=0)])
    t.silent("pedal travel alone cannot excite still plates", rest.read("peak"))

    for piece, hand in ((51, 21), (49, 22), (52, 23)):
        long = play(t, [note(piece)], params=DRY)
        short = play(t, [note(piece), note(hand, 1., .182)], params=DRY)
        t.over(f"{hand} catches {piece}", level(long, 321, 536) - level(short, 321, 536), 42)
        t.over(f"{piece} radiates a stereo field", level(long, 42, 192, "side"), -58)
    light = play(t, [note(49), note(22, .25, .182)], params=DRY)
    hard = play(t, [note(49), note(22, 1., .182)], params=DRY)
    t.over("a fingertip damps a crash more slowly than a firm grip",
           level(light, 210, 310) - level(hard, 210, 310), 25)
    held = play(t, [note(49, .94), note(22, .58, .083)], params=DRY)
    t.within("a catch leaves some of the crash ringing", level(held, 240, 420), -46, -36)
    t.within("a bending mode with a node under the fingers",
             pitch(held, 220, 395, 1670, 1795), 1722, 1744)
    empty = t.dsp(signals=["notes"], notes=[note(k, .58) for k in (21, 22, 23)], seconds=.25)
    t.silent("a hand on still metal spends no energy", empty.read("peak"))
    ride = play(t, [note(51)], params=DRY)
    t.ok("catching crashes leaves the ride alone",
         ride == play(t, [note(51), note(22, 1., .182)], params=DRY))
    rigid = play(t, [note(51)], params={**DRY, "motion": 0})
    t.over("plate motion changes the tail",
           db(max(abs(a - b) for a, b in zip(ride[25000:49000], rigid[25000:49000]))), -53)

    # All four are struck at the same instant. The ride tip reaches
    # the overheads first, the crest of a bending crash arrives later.
    strikes = {k: play(t, [note(k, 1.)], .65, DRY) for k in (49, 57, 51, 59)}
    for key, x in strikes.items():
        window = x[:31 * PER_MS]
        peak = max(range(len(window)), key=lambda i: abs(window[i]))
        if key in (49, 57):
            t.within(f"first edge flex of crash {key} in ms", peak / PER_MS, 7, 18)
            soft = play(t, [note(key, .37)], .65, DRY)
            wash = level(x, 143, 427, "bright") - level(x, 143, 427)
            brush = level(soft, 143, 427, "bright") - level(soft, 143, 427)
            t.over(f"more bending energy reaches the high wash on a hard {key}", wash - brush, 2.5)
        else:
            t.under(f"the stick on ride {key} projects immediately", peak / PER_MS, 1.5)
            t.within(f"crest of ride {key} above the first 31 ms",
                     db(abs(window[peak])) - level(x, 0, 31), 15, 24)
    dark = strikes[59]
    for centre in (620, 642):
        hz, dbfs = tone(dark, 87, 243, centre - 9, centre + 9)
        t.within(f"lower bow note near {centre} Hz", hz, centre - 4, centre + 4)
        t.over(f"the {centre} Hz note carries between strokes", dbfs, -55)
    # The short pulse from the wood averages out. The bend underneath
    # it first lowers the pressure at the right overhead, then reverses.
    for key in (53, 30):
        stroke = play(t, [note(key, 1.)], .4, DRY)
        bell = stroke[1:2 * PER_MS:2]
        peak = max(map(abs, bell))
        t.under(f"initial downward bend on bell {key}", sum(bell[:12]) / (12 * peak), -.17)
        t.over(f"first return on bell {key}", sum(bell[26:43]) / (17 * peak), .1)
        if key == 53:
            bow = strikes[51]
            dome = tone(stroke, 7, 54, 7470, 7550)[1] - tone(bow, 7, 54, 7470, 7550)[1]
            face = tone(bow, 7, 54, 9077, 9157)[1] - tone(stroke, 7, 54, 9077, 9157)[1]
            t.over("the bright dome launches a short 7.5 kHz wave", dome, 10)
            t.over("moving out to the bow favours its 9.1 kHz ring", face, 5)
        else:
            t.over("the dark ride tip brings out a neighbour of the bell",
                   tone(dark, 87, 243, 633, 651)[1] - tone(stroke, 87, 243, 633, 651)[1], 6)
    for key, channel in ((33, 0), (52, 1)):
        x = play(t, [note(key, 1.)], 3.3 if key == 52 else .4, DRY)
        lip = x[:280]
        peak = max(map(abs, lip))
        near, other = lip[channel::2], lip[1 - channel::2]
        t.under(f"china {key} bends towards the floor", sum(near[26:48]) / (22 * peak), -.1)
        t.over(f"china {key} recoils first at its own overhead",
               (sum(near[62:82]) - sum(other[62:82])) / (20 * peak), .27)
        if key == 52:
            t.within("the turned edge keeps ringing under the wash", level(x, 2800, 3200), -74, -58)
            for centre in (248, 261):
                hz, dbfs = tone(x, 2650, 3050, centre - 6, centre + 6)
                t.within(f"late china mode near {centre} Hz", hz, centre - 3, centre + 3)
                t.over(f"audible late component near {centre} Hz", dbfs, -81)
    small = play(t, [note(34, 1.)], 2.7, DRY)
    t.within("the small bell starts sharp", pitch(small, 12, 108, 1740, 1850), 1802, 1818)
    t.within("its slower mode takes over", pitch(small, 2120, 2360, 1750, 1830), 1786, 1798)
    t.within("the bell sustains a clear note", level(small, 2230, 2580), -65, -51)
    foot = play(t, [note(44, 1.)], .65, DRY)
    t.over("the chick builds pressure after the foot starts to move",
           level(foot, 10, 18) - level(foot, 0, 2), 15)
    splash = play(t, [note(24, .98)], 3.7, DRY)
    t.over("the foot splash also has pedal travel before the bright impact",
           level(splash, 9, 24, "bright") - level(splash, 0, 2, "bright"), 13)
    t.over("both hat plates keep moving after a foot splash",
           level(splash, 110, 281) - level(foot, 110, 281), 24)
    t.within("the spray gives way to a quieter ringing hat",
             level(splash, 9, 24, "bright") - level(splash, 403, 628, "bright"), 19, 32)
    frequency, held = tone(splash, 3340, 3660, 376, 427)
    t.within("the foot leaves a low note in the bottom plate", frequency, 393, 403)
    t.within("the low ring carries for several seconds", held, -72, -54)
    closed = play(t, [note(42, .98)], .35, DRY)
    t.within("a tight foot couples both cymbals to the stand",
             pitch(closed, 5, 38, 175, 617), 251, 281)
    t.over("a stick reaches the closed hat well before a foot can",
           level(closed, 0, 2, "bright") - level(foot, 0, 2, "bright"), 12)


def check_mix(t):
    stroke = [note(38, .89)]
    room = play(t, stroke, params={"room_monitor": "solo"})
    t.under("no dry sound in the room pair", level(room, 0, 4), -140)
    t.over("the first walls answer the stroke", level(room, 6, 24), -53)
    t.over("the scattered room field lingers", level(room, 151, 295), -83)
    short, long = [play(t, stroke, params={"room_monitor": "solo", "room_decay": ms})
                   for ms in (270, 1610)]
    t.ok("the decay control keeps the first reflections in place", long[:1920] == short[:1920])
    t.over("longer decay keeps more of the diffuse field",
           level(long, 325, 410) - level(short, 325, 410), 14)
    beat = [note(36), note(42, .69, .19), note(38, .85, .4), note(49, .9, .58)]
    stereo = play(t, beat, params={"width": 0})
    t.ok("zero width folds the whole kit to mono", stereo[::2] == stereo[1::2])
    stage = play(t, beat, params=DRY)
    front = play(t, beat, params={**DRY, "width": -100})
    t.ok("negative width reverses the overhead pair",
         stage[::2] == front[1::2] and stage[1::2] == front[::2])
    full = play(t, beat)
    audience = play(t, beat, params={"width": -100})
    t.ok("the room also reverses with the listener",
         full[::2] == audience[1::2] and full[1::2] == audience[::2])
    response = t.dsp(signals=["notes"], notes=beat, seconds=.88,
                     patch={"params": {"output": 12, "glue": 26}}, clean=True,
                     allow=("still sounding",))
    t.near("no processing latency", response["latency"], 0, 0)
    t.within("the main pair catches overloads", response.read("peak"), -2.5, -.12)
    t.over("main peak meter sees the phrase", response.read("main_left"), -20)


def check(t):
    check_map(t)
    check_heads(t)
    check_plates(t)
    check_mix(t)


def editor(t):
    def click(x, y, **extra):
        return dict(action="click", x=x, y=y, **extra)

    def drag(x, y, dy):
        return dict(action="drag", x=x, y=y, to_x=x, to_y=y + dy)

    edits = t.preview([click(108, 295), drag(760, 324, -24), drag(347, 590, -18)])
    t.over("the hat surface selects its own tuning", edits.get("hat_tune", 0), .5)
    t.over("the pedal remains at hand", edits.get("pedal", 0), 52)
    edits = t.preview([click(489, 37), drag(74, 280, 24), click(220, 132), click(112, 469, shift=True)])
    t.under("the kick fader moves", edits.get("kick_level", 0), -3)
    t.ok("listen to the snare", edits.get("snare_monitor") == "solo", edits)
    stems = [value for key, value in edits.items() if key.endswith("_out")]
    t.ok("route all eight pairs at once", stems == ["direct"] * 8, stems)
    edits = t.preview([click(583, 37), click(231, 145),
                       *[dict(action="key", key=k) for k in ("7", "8", "Enter")], drag(229, 181, 20)])
    t.near("type a key", edits.get("map_rim_one", -1), 78, 0)
    t.near("drag a key", edits.get("map_rim_two", -1), 15, 0)
    edits = t.preview([click(583, 37), click(231, 145),
                       *[dict(action="key", key=k) for k in ("Delete", "Tab", "Up", "Up")]])
    t.near("Delete unassigns a key", edits.get("map_rim_one", 19), -1, 0)
    t.near("Tab and arrows edit the next row", edits.get("map_rim_two", 20), 22, 0)
