# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Reed travel, bridge pressure, dampers, key expression and the optical tremolo."""

import math
import struct

from harness import note
from sound import read_float


def db(value):
    return 20 * math.log10(max(value, 1e-10))


class Sound:
    """Read the sandbox's floating-point stereo WAV without a third-party decoder."""

    def __init__(self, path):
        self.rate, channels, samples = read_float(path)
        if channels != 2:
            raise ValueError("Expected stereo audio")
        self.channel = (samples[::2], samples[1::2])

    def clip(self, start, end, ch=0):
        return self.channel[ch][round(start * self.rate):round(end * self.rate)]

    def level(self, start, end, ch=0):
        values = self.clip(start, end, ch)
        return db(math.sqrt(sum(x * x for x in values) / len(values)))

    def line(self, hz, start, end):
        """Goertzel power at one frequency after a Hann window."""
        samples = self.clip(start, end)
        step = math.tau / (len(samples) - 1)
        coefficient = 2 * math.cos(math.tau * hz / self.rate)
        a = b = 0.0
        for i, x in enumerate(samples):
            a, b = x * (1 - math.cos(i * step)) + coefficient * a - b, a
        return db(math.hypot(a - 0.5 * coefficient * b, b * math.sin(math.tau * hz / self.rate)) *
                  2 / len(samples))

    def ratio(self, harmonic, start=0.035, end=0.17, key=52):
        fundamental = 440 * 2 ** ((key - 69) / 12)
        return self.line(fundamental * harmonic, start, end) - self.line(fundamental, start, end)


def play(t, kind, key=52, velocity=0.72, hold=0.45, *, sequence=None, seconds=1.15,
         automation=None, **params):
    # Zero Wear isolates the action from small differences between individual strokes.
    patch = {"mechanism": kind, "action": 0, "wear": 0, "width": 0, **params}
    result = t.dsp(signals=["notes"], seconds=seconds, sample_rate=48000, save=True,
                   notes=sequence or [note(key, velocity, length=hold)], patch={"params": patch},
                   **({"automation": automation} if automation else {}))
    t.ok(f"{kind} key {key} {t.show(params)}", not result["problems"], t.show(result["problems"]))
    return Sound(result.sig["path"])


def keys(t, kind):
    r = t.dsp(clean=True, patch={"params": {"mechanism": kind}}, signals=["note", "silence"],
              seconds=0.6, sample_rate=48000)
    t.near(f"{kind} A4 in Hz", r.read("pitch"), 440, 3)
    t.silent(f"{kind} idle preamp", r.read("peak", 1))
    t.within(f"{kind} needle follows A4", r.sig["meters"]["peak"], -35, -10)
    t.near(f"{kind} native rate, zero latency", r["latency"], 0, 0)

    sequence = [note(52, v, start, 0.19) for v, start in [(0.2, 0), (0.4, 0.4), (0.64, 0.8)]]
    sequence.append(note(52, 0.86, 1.2, 2.1))
    x = play(t, kind, sequence=sequence, seconds=3.5)
    levels = {n["velocity"]: x.level(n["start_s"] + 0.035, n["start_s"] + 0.17) for n in sequence}
    t.rising(f"{kind} even steps under the fingers", levels)
    t.within(f"{kind} velocity range in dB", levels[0.86] - levels[0.2], 18, 28)
    lo, hi = {"hammer": (5, 12), "pluck": (-3.2, -0.8), "grand": (-5.4, -3.2)}[kind]
    t.within(f"{kind} H2 relative to H1 at a strong E3", x.ratio(2, 1.235, 1.37), lo, hi)
    h = 3 if kind == "pluck" else 5
    strong = x.ratio(h, 1.235, 1.37)
    t.over(f"{kind} H{h} comes forward at high velocity", strong - x.ratio(h), 8)
    t.over(f"{kind} H{h} recedes as the note rings", strong - x.ratio(h, 2.98, 3.17), 6)
    if kind == "pluck":
        t.silent("pad still stretching before the coil sees motion", x.level(0, 0.002))
    if kind == "hammer":
        t.over("the fundamental grows back as the tip returns to the slot",
               x.line(164.81, 2.98, 3.17) - x.line(164.81, 1.235, 1.37), 3)

    far = play(t, kind, pickup=0)
    near = play(t, kind, pickup=100)
    t.over(f"{kind} closer pickup brings out H4", near.ratio(4) - far.ratio(4), 5)
    short = play(t, kind, hold=1.05, ring=35)
    long = play(t, kind, hold=1.05, ring=220)
    t.over(f"{kind} free decay responds to Ring", long.level(0.89, 1) - short.level(0.89, 1), 6)
    quick = play(t, kind, key=57, hold=0.2, release=38)
    slow = play(t, kind, key=57, hold=0.2, release=510)
    t.under(f"{kind} fast damper seats", quick.level(0.34, 0.40), -96)
    t.over(f"{kind} slower damper lets go gradually", slow.level(0.34, 0.40), -46)
    return_sound = play(t, kind, key=57, hold=0.2, release=38, action=100)
    t.within(f"{kind} landing is audible with Action", return_sound.level(0.245, 0.27), -83, -35)
    t.under(f"{kind} no ringing contact", return_sound.level(0.46, 0.5), -88)


def strings(t):
    x = play(t, "grand", key=60, velocity=0.88)
    t.over("the seventh partial falls above the harmonic series",
           x.line(1846, 0.02, 0.32) - x.line(7 * 261.626, 0.02, 0.32), 13)
    t.over("the stretched mode is present", x.line(1846, 0.02, 0.32), -58)
    fresh = play(t, "grand", key=57, hold=1.1)
    worn = play(t, "grand", key=57, hold=1.1, wear=100)
    t.over("Wear separates the two strings at A3", fresh.line(440, 0.45, 1) - worn.line(440, 0.45, 1), 4)


def dampers(t):
    def event(param, at, value):
        return {"param": param, "at_s": at, "value": value}

    pedal = [event("pedal", 0.09, True), event("mechanism", 0.34, "grand"), event("pedal", 0.68, False)]
    held = play(t, "hammer", hold=0.68)
    latched = play(t, "hammer", hold=0.19, automation=pedal)
    t.ok("switching action under the pedal leaves the held reed on its own circuit",
         held.clip(0, 0.9) == latched.clip(0, 0.9))
    caught = play(t, "hammer", hold=0.19, automation=[event("pedal", 0.212, True), pedal[-1]])
    t.within("a late pedal catches part of the decay", caught.level(0.5, 0.6) - held.level(0.5, 0.6), -18, -1)
    t.under("lifting the pedal seats the dampers", caught.level(0.99, 1.1), -98)
    repeat = note(52, 0.4, 0.25, 0.12)
    first = note(52, 0.94, 0, 0.18)
    latch = [pedal[0], pedal[-1]]
    twice = play(t, "pluck", sequence=[first, repeat], automation=latch)
    once = play(t, "pluck", sequence=[repeat], automation=latch)
    t.near("a soft repeat under pedal replaces the loud stroke",
           twice.level(0.49, 0.64), once.level(0.49, 0.64), 0.05)

    # Format 0 at 120 bpm, five milliseconds per tick. Bend the sustained
    # note after key-up, return it to pitch, then release CC64.
    track = bytes([0, 0x90, 69, 108, 15, 0xB0, 64, 127, 25, 0x80, 69, 64,
                   20, 0xE0, 127, 127, 45, 0xE0, 0, 64, 55, 0xB0, 64, 0, 0, 255, 47, 0])
    midi = t.sandbox.work / "pedal.mid"
    header = b"MThd" + struct.pack(">IHHH", 6, 0, 1, 100)
    midi.write_bytes(header + b"MTrk" + struct.pack(">I", len(track)) + track)
    rendered = t.chain({"mechanism": "pluck"}, {"midi_file": str(midi), "seconds": 1.3, "tail_s": 0.1})
    x = Sound(rendered["path"])
    t.over("CC64 keeps the pad clear after note-off", x.level(0.6, 0.74), -39)
    t.over("sustained reed follows a two-semitone bend", x.line(493.88, 0.35, 0.5) - x.line(440, 0.35, 0.5), 25)
    t.over("wheel returns to centre", x.line(440, 0.6, 0.76) - x.line(493.88, 0.6, 0.76), 25)
    t.under("CC64 up damps the note", x.level(1.14, 1.24), -105)


def electronics(t):
    soft = play(t, "pluck", velocity=0.4, touch=0)
    heavy = play(t, "pluck", velocity=0.4, touch=100)
    t.over("a heavier action needs a stronger stroke", soft.level(0.04, 0.18) - heavy.level(0.04, 0.18), 10)
    dry = play(t, "pluck", key=69, velocity=0.71)
    driven = play(t, "pluck", key=69, velocity=0.71, drive=24)
    t.over("input transistor adds upper harmonics",
           driven.ratio(4, key=69) - dry.ratio(4, key=69), 14)
    warm = play(t, "hammer", velocity=0.89, tone=-12)
    bright = play(t, "hammer", velocity=0.89, tone=12)
    t.over("tone raises H7 relative to the fundamental", bright.ratio(7) - warm.ratio(7), 9)
    quiet = play(t, "pluck", key=69, velocity=0.71, volume=-12)
    t.near("output trim in dB", quiet.level(0.1, 0.4) - dry.level(0.1, 0.4), -12, 0.01)

    pulse = play(t, "pluck", key=62, hold=0.85, tremolo=95, rate=5)
    t.ok("zero width gives identical channels", pulse.channel[0] == pulse.channel[1])
    for start in [0, 0.2, 0.6]:
        t.over(f"5 Hz tremolo at {start} s", pulse.level(start + 0.14, start + 0.17) -
               pulse.level(start + 0.045, start + 0.065), 17)
    sweep = play(t, "pluck", key=62, hold=0.85, tremolo=95, rate=2.5, width=100)
    t.over("half speed, left photocell closes", sweep.level(0.18, 0.23, 1) - sweep.level(0.18, 0.23), 16)
    t.over("half speed, right photocell closes", sweep.level(0.38, 0.43) - sweep.level(0.38, 0.43, 1), 16)
    ends = play(t, "pluck", sequence=[note(36, length=0.2), note(90, start=0.55, length=0.3)], width=100)
    t.over("bass keys sit to the left", ends.level(0.04, 0.16) - ends.level(0.04, 0.16, 1), 8)
    t.over("top keys sit to the right", ends.level(0.59, 0.72, 1) - ends.level(0.59, 0.72), 8)


def patches(t):
    listing = t.sandbox.exec({"command": "preset.list", "args": {"plugin": t.plugin, "source": "factory"}})
    names = [p["name"] for p in listing["presets"]]
    steps = [{"command": "plugin.load", "args": {"plugin": t.plugin}, "as": "f"}]
    for name in names:
        args = {"instance": "${f.instance}"}
        steps.append({"command": "preset.load", "args": {**args, "name": name, "source": "factory"}})
        steps.append({"command": "patch.get", "args": {**args, "detail": "full"}})
    loaded = t.sandbox.exec({"batch": {"steps": steps}})["results"][2::2]
    chord = [note(k, 1.0, length=0.57) for k in (33, 45, 52, 56, 59, 64, 68, 74, 76, 81)]
    kinds = set()
    for name, item in zip(names, loaded):
        patch = item["patch"]
        kinds.add(patch["params"]["mechanism"])
        result = t.dsp(signals=["notes"], notes=chord, seconds=0.72, sample_rate=48000, patch=patch)
        t.ok(f"{name} at full velocity", not result["problems"], t.show(result["problems"]))
        t.within(f"{name} chord headroom", result.read("peak"), -18, -0.5)
    t.ok("factory patches play all three actions", kinds == {"hammer", "pluck", "grand"})


def check(t):
    for kind in ("hammer", "pluck", "grand"):
        keys(t, kind)
    strings(t)
    dampers(t)
    electronics(t)
    patches(t)
    for kind, rate in [("hammer", 22050), ("pluck", 44100), ("grand", 96000), ("grand", 384000)]:
        chord = [note(k, 0.66, 0.003 * i, 0.23) for i, k in enumerate([38, 53, 57, 60, 64, 69, 93])]
        r = t.dsp(clean=True, signals=["notes"], notes=chord, sample_rate=rate, seconds=0.51,
                  patch={"params": {"mechanism": kind}})
        t.within(f"{kind} chord headroom at {rate} Hz", r.read("peak"), -15, -1)
    roll = [note(31 + i, 0.41, 0.004 * i, 0.33) for i in range(42)]
    r = t.dsp(signals=["notes"], notes=roll, seconds=0.9, patch={"params": {"mechanism": "grand"}})
    t.ok("a roll across voice steals stays clean", not r["problems"], t.show(r["problems"]))
    t.within("the roll rings out and stops", r.read("release"), 90, 350)


def editor(t):
    edits = t.preview([{"action": "click", "x": 226, "y": 256},
                       {"action": "click", "x": 302, "y": 254},
                       {"action": "drag", "x": 281, "y": 92, "to_x": 281, "to_y": 72},
                       {"action": "wheel", "x": 483, "y": 256, "steps": 3},
                       {"action": "drag", "x": 594, "y": 259, "to_x": 594, "to_y": 239},
                       {"action": "drag", "x": 45, "y": 435, "to_x": 600, "to_y": 445}])
    t.ok("action selector and pedal latch", edits.get("mechanism") == "grand" and edits.get("pedal"))
    t.near("trim dial drag", edits["touch"], 63, 0.1)
    t.near("amplifier wheel", edits["tone"], 1.8, 0.1)
    t.near("lamp depth drag", edits["tremolo"], 13, 0.1)
    reset = t.preview([{"action": "double_click", "x": 893, "y": 257}],
                      patch={"params": {"volume": -15}})
    t.near("master dial resets to unity", reset["volume"], 0, 0.01)
