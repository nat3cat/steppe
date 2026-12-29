# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Friction, rim strikes, keyboard tracking, decay and Rime's playing surface."""

from harness import note
from sound import Sound, db, rms


def play(t, surface="cymbal", tool="bow", *, key=60, hit=.9, hold=.98, seconds=1.26,
         rate=48000, automate=(), **changes):
    params = {"surface": surface, "tool": tool, "space": 0, "damping": 74, **changes}
    extra = {"automation": list(automate)} if automate else {}
    r = t.dsp(signals=["notes"], notes=[note(key, hit, length=hold)], save=True, clean=True,
              seconds=seconds, sample_rate=rate, patch={"params": params}, **extra)
    return Sound(r)


def bright(x, start, end):
    samples = x.channel(start, end)
    return db(rms([a - b for a, b in zip(samples, samples[1:])])) - db(rms(samples))


def tuned(t):
    for surface, tool, key, rate in (("cymbal", "bow", 69, 44100), ("skin", "rubber", 48, 48000),
                                     ("gong", "bow", 55, 96000), ("ring", "rubber", 76, 48000)):
        x = play(t, surface, tool, key=key, rate=rate, motion=4, pressure=56, stroke=153)
        hz = 440 * 2 ** ((key - 69) / 12)
        centre = x.tone(hz, .49, .91)
        other = max(x.tone(hz * 2 ** (k / 12), .49, .91) for k in (-1, 1))
        t.over(f"{surface} {tool} speaks at {rate} Hz", centre, -49)
        t.over(f"{surface} {tool} favours the key over both neighbours", centre - other, 13)

    def ring(key, mode):
        return play(t, "ring", "mallet", pitch=mode, key=key, point=36, flex=0, motion=0)

    root = ring(60, "natural")
    fixed = ring(72, "fixed")
    high = ring(72, "natural")
    t.ok("Fixed keeps the recorded size when the key changes", root.audio == fixed.audio)
    t.over("The free ring settles near 341 Hz", fixed.tone(341.16, .29, .79), -52)
    t.over("An octave up in Natural lifts the entire ring", high.tone(682.32, .29, .79)
           - high.tone(341.16, .29, .79), 20)
    t.over("The short loaded modes die before the clear octave",
           bright(root, 0, .053) - bright(root, .41, .62), 4)
    retuned = play(t, key=69, stroke=110, motion=0, hold=1.51, seconds=1.6,
                   automate=[{"param": "tuning", "at_s": .67, "value": 100}])
    sharp = 440 * 2 ** (1 / 12)
    for text, a, b, hz, off in [("before", .32, .63, 440, sharp), ("after", 1., 1.45, sharp, 440)]:
        t.over("Pitch " + text + " retuning the held bow",
               retuned.tone(hz, a, b) - retuned.tone(off, a, b), 14)


def contact(t):
    light = play(t, pressure=6, stroke=128)
    firm = play(t, pressure=73, stroke=128)
    t.over("Pressure gives the ribbon purchase on the cymbal",
           firm.level(.37, .89) - light.level(.37, .89), 10)
    slow = play(t, stroke=1510, pressure=73)
    t.over("Long strokes lean in more slowly", firm.level(.08, .27) - slow.level(.08, .27), 14)
    one = play(t, "ring", "scraper", stroke=239, ring=37)
    many = play(t, "ring", "scraper", stroke=239, ring=37, alternate=True)
    t.ok("The first tooth stays at the same position on the outward stroke",
         one.channel(0, .14) == many.channel(0, .14))
    t.over("Return drags the teeth across the ring again", many.level(.69, .91) - one.level(.69, .91), 15)
    skin = play(t, "skin", "rubber", pressure=64, pitch="natural", stroke=172, point=43, motion=0)
    t.over("A rubber head speaks in the low register", skin.level(.34, .73), -41)
    t.over("Scraping releases a broad high band",
           bright(many, .28, .49) - bright(skin, .32, .68), 10)
    for name, value in (("point", 15), ("speed", 35), ("ribbon", 86), ("grain", 96),
                        ("motion", 76), ("colour", 91), ("flex", 90)):
        alt = play(t, pressure=73, stroke=128, **{name: value})
        t.ok(name + " changes the bow", alt.channel(.4, .74) != firm.channel(.4, .74))


def ringing(t):
    def hammer(hit=.96, **params):
        return play(t, "gong", "mallet", hit=hit, pitch="natural", pressure=99, point=25,
                    colour=96, grain=54, hold=.44, **params)

    gentle, medium, hard = [hammer(hit) for hit in (.23, .47, .96)]
    t.rising("The same gong speaks across velocities",
             {v: x.level(0, .39) for v, x in enumerate((gentle, medium, hard))})
    t.over("Short waves bloom on a strong gong strike",
           bright(hard, .15, .39) - bright(gentle, .15, .39), 7)
    damped = hammer(damping=100)
    open_rim = hammer(damping=18)
    t.ok("Catching the gong leaves the blow alone", damped.channel(0, .43) == open_rim.channel(0, .43))
    t.over("Catch damps the moving surface at release",
           open_rim.level(.71, .84) - damped.level(.71, .84), 55)
    short = play(t, "ring", "mallet", ring=23)
    long = play(t, "ring", "mallet", ring=165)
    t.over("Material loss controls decay even before release", long.level(.53, .78) - short.level(.53, .78), 17)
    mono = hammer(width=0, space=59)
    t.ok("Zero width collapses both room and microphones", mono.channel() == mono.channel(index=1))
    room = hammer(space=67)
    t.over("Reflections outlive the stopped gong", room.level(.89, 1.2) - hard.level(.89, 1.2), 20)
    t.ok("Different channels from the moving surface", hard.channel() != hard.channel(index=1))


def factory(t):
    plugin = {"plugin": t.plugin}
    patches = t.sandbox.exec({"command": "preset.list",
                              "args": {**plugin, "source": "factory"}})["presets"]
    instance = {"instance": "${p.instance}"}
    steps = [{"command": "plugin.load", "args": plugin, "as": "p"}]
    for preset in [*patches, patches[0]]:
        args = {**instance, "name": preset["name"], "source": "factory"}
        steps.extend([{"command": "preset.load", "args": args},
                      {"command": "patch.get", "args": instance}])
    results = t.sandbox.exec({"batch": {"steps": steps}})["results"]
    bank = [r["patch"] for r in results[2:-2:2]]
    voices = [p["params"] for p in bank]
    contacts = {(p.get("surface", "cymbal"), p.get("tool", "bow")) for p in voices}
    t.ok("The factory set covers every surface and contact", len(contacts) == 16, contacts)
    natural = [(p["name"].split(" · ")[0].lower(), p["params"]) for p in bank
               if p["name"].split(" · ")[0].lower() in ("cymbal", "gong", "skin", "ring")]
    t.ok("The thirteen reference gestures use the named surface at natural size",
         len(natural) == 13 and all(v.get("pitch") == "natural" and v.get("surface", "cymbal") == name
                                    for name, v in natural))
    t.ok("The preset names are distinct",
         len({p["name"] for p in bank}) == len(patches) and len(bank) >= 26)
    t.ok("Returning to the first patch clears old routes and controls", results[-1]["patch"] == bank[0])
    t.ok("The wheel is mapped on twelve performance patches",
         sum(any(k.startswith("modwheel>") for k in p.get("routes", {})) for p in bank) >= 12)

    def sustained(middle):
        events = [(0, 0x90, 60, 101), *middle, (1450, 0x80, 60, 0)]
        return Sound(t.midi(events, preset="Bow · Mixed metal", seconds=1.6, tail_s=.1))

    still = sustained([])
    for gesture, event in [("poly pressure", (520, 0xa0, 60, 117)),
                           ("channel pressure", (520, 0xd0, 117)),
                           ("wheel", (520, 0xb0, 1, 114)), ("bend", (520, 0xe0, 64, 90))]:
        moved = sustained([event])
        t.ok(gesture + " leaves the first half of the stroke unchanged",
             moved.channel(0, .48) == still.channel(0, .48))
        t.ok(gesture + " moves the hand during a note",
             moved.channel(.82, 1.38) != still.channel(.82, 1.38))


def check(t):
    stock = t.dsp(clean=True)
    t.near("No latency", stock["latency"], 0, 0)
    t.silent("Hands off", stock.read("peak", 2))
    for meter in ("peak_l", "peak_r"):
        t.within(f"Output meter {meter}", stock.read(meter), -57, 0)
    tuned(t)
    contact(t)
    ringing(t)
    factory(t)
    notes = [note(29 + 5 * (i % 18), 1, .009 * i, .38) for i in range(32)]
    for rate in (8000, 44100, 96000, 384000):
        params = {"surface": "skin", "tool": "rubber", "pitch": "natural", "volume": 6,
                  "pressure": 100, "stroke": 40, "alternate": True, "width": 175,
                  "ring": 207, "flex": 100, "point": 97, "damping": 100}
        result = t.dsp(clean=True, sample_rate=rate, seconds=.93, notes=notes,
                       signals=["notes"], patch={"params": params})
        t.within(f"Note stealing under heavy pressure at {rate} Hz", result.read("peak"), -10, 0)


def editor(t):
    def hit(x, y, **flags):
        return {"action": "click", "x": x, "y": y, **flags}

    def key(value, **flags):
        return {"action": "key", "key": value, **flags}

    def drag(x, y, a, b, **flags):
        return {"action": "drag", "x": x, "y": y, "to_x": a, "to_y": b, **flags}

    both = t.preview([hit(416, 299), key("Right"), key("Down", shift=True)])
    t.near("The centre of the plate splits the point ruler", both["point"], 52, .01)
    t.near("Fine pressure adjustment", both["pressure"], 49.8, .01)
    for x, point in [(273, 0), (559, 100)]:
        for y, pressure in [(156, 100), (442, 0)]:
            corner = t.preview([drag(416, 299, x, y)])
            t.near("Reach the end of the surface", corner["point"], point, .02)
            t.near("Reach full or zero pressure there", corner["pressure"], pressure, .02)
    reset = t.preview([hit(78, 582), key("Home")], patch={"params": {"point": 8, "pressure": 91}})
    t.ok("Home restores both coordinates", reset == {"point": 47, "pressure": 51}, reset)
    play = t.preview([drag(300, 277, 541, 219, alt=True), hit(77, 584),
                      drag(285, 590, 672, 594), key("Escape")])
    t.ok("Alt, audition and the piano leave the hand settings alone", not play, play)
    mouse = t.preview([hit(80, 216), hit(85, 407), hit(322, 30), hit(882, 91)])
    t.ok("Select drum, rubber, natural size and return", mouse == {
        "surface": "skin", "tool": "rubber", "pitch": "natural", "alternate": True}, mouse)
    hands = t.preview([hit(78, 582), key("2", shift=True), key("3"), key("r"),
                       drag(690, 385, 690, 330, shift=True)])
    t.ok("Shortcuts can set up a returning gong scrape", hands.get("surface") == "gong"
         and hands.get("tool") == "scraper" and hands.get("alternate"), hands)
    t.near("Fine adjustment of the flex dial", hands["flex"], 29 + 550 / 149, .02)
    mallet = t.preview([hit(78, 582), key("4"), hit(904, 90), hit(837, 119), hit(789, 153), key("r")])
    t.ok("A single blow has no return, speed or span", mallet == {"tool": "mallet"}, mallet)
