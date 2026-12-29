# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Supple Audio

"""Play the seven borrowed instruments together, then leave the listener four bars."""

from __future__ import annotations

import hashlib
import math
import shutil
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
DEMOS = HERE.parent
sys.dont_write_bytecode = True
sys.path[:0] = [str(HERE), str(DEMOS)]
import arrangement
from music_session import build_demo, session, temporary

TITLE = "After Hours"
# Sixteen bars plus room for the last breath and the tail.
BEATS = 68
BOUNDS = {"bounds": "custom", "start_beat": 0, "end_beat": BEATS, "tail_s": 0}
TEMPO = [
    (0, 93),
    (3, 100),
    (7.5, 105),
    (11, 100),
    (14.5, 89),
    (16, 115),
    (20, 120),
    (26, 119),
    (30, 116),
    (32, 124),
    (38, 124),
    (41, 126),
    (43, 119),
    (44, 100),
    (46, 83),
    (47, 88),
    (48, 113),
    (54, 119),
    (57, 116),
    (60, 109),
    (62, 89),
    (64, 81),
]
CHANGES = [
    "Dmaj9",
    "C#m7",
    "Bm11",
    "C#7b9",
    "Dmaj9",
    "C#m7",
    "Bm11",
    "F#m9",
    "Dmaj9",
    "Amaj9",
    "G#m7b5",
    "C#7b9",
    "Dmaj9",
    "B9",
    "Bm11",
    "F#m9",
]

# Level in dB, pan, colour and reverb mix. Every player stays live.
DESK = {
    "Water Piano": (-0.75, -23, "#67b3bd", 17),
    "Stair runner": (-2.3, 0, "#d3aa6f", 0),
    "Hush": (-0.8, 4, "#61a799", 15),
    "Mouth": (-0.2, 1, "#d96c6f", 21),
    "Ovation": (-5.8, 26, "#dc915e", 21),
    "Skater": (-6.7, -32, "#b387ca", 24),
    "Rubbed": (-7.7, 33, "#9eb7df", 32),
}


def borrow(engine, folder):
    """Gather the voices that the musicians brought from the other seven sessions."""
    files = {name: folder / f"{name}.instrument" for name in DESK}
    for name, relative in (
        ("Hush", "nobody-moves/hush.instrument"),
        ("Ovation", "show-of-hands/ovation.instrument"),
        ("Water Piano", "house-on-the-water/water-piano.instrument"),
    ):
        shutil.copyfile(DEMOS / relative, files[name])

    def score(path):
        return (DEMOS / path).read_text(encoding="utf-8")

    # Recover the other four from their scores. This studio is gone before we play.
    with temporary() as scratch, session(engine, scratch / "source.json", create=True) as run:

        def take(name, **voice):
            run("music.instrument", target="file", path=str(files[name]), instrument=name, **voice)

        take("Stair runner", source=score("the-landing/bass.lua"))
        run("tempo.set", points=[{"beat": 0, "bpm": 125}])
        take("Mouth", source=score("glasshouse/mouth.lua"), length=16, seed=2709)
        run("tempo.set", points=[{"beat": 0, "bpm": 69}])
        take("Rubbed", source=score("porcelain/cup.lua"), length=8, seed=3)
        run("tempo.set", points=[{"beat": 0, "bpm": 120}])
        piano = run("track.add", name="Water Piano")["track"]
        low = run(
            "music.write",
            track=piano,
            position=0,
            length=32,
            source=score("house-on-the-water/water-piano.lua"),
        )["item"]
        run("item.set", item=low, length=4)
        take("Skater", input=low, source=score("house-on-the-water/skater.lua"), length=52)
    return files


def room(run):
    run(
        "project.set",
        name=TITLE,
        title=TITLE,
        console9=False,
        render=BOUNDS,
        notes="File > Project instruments > Bring into this studio for all seven players. "
        "On Your-turn, play the solo in bars 5–8. Try a word on Skater or draw finger pressure on Hush.",
    )
    run("tempo.set", points=[{"beat": b, "bpm": v, "ramp": True} for b, v in TEMPO])
    run("key.set", at=0, tonic="F#", scale="minor")
    for bar, symbol in enumerate(CHANGES):
        run("chord.set", at=4 * bar, symbol=symbol)
    for start, end, name, color in (
        (0, 16, "Stacking the chairs", "#70bfc9"),
        (16, 32, "One more time", "#e7968e"),
        (32, 44, "Pass it along", "#c6a273"),
        (44, 48, "Lights out", "#9c86bc"),
        (48, 64, "All together", "#62b7a6"),
    ):
        run("region.add", start=start, end=end, name=name, color=color)
    run(
        "fx.add",
        track="tr_0",
        plugin="com.suppleaudio.hickory",
        patch={"params": {"width": 120, "bass_mono": True, "mono_below": 113}},
    )
    run(
        "fx.add",
        track="tr_0",
        plugin="com.suppleaudio.treeline",
        patch={"params": {"gain": 3.75, "ceiling": -1.59, "release": 115}},
    )


def fingers(arcs):
    """A quick rise knocks. A gradual rise lets the wind through."""
    curves = {}
    for pitch, start, length, force, peak in sorted(arcs):
        points = curves.setdefault(pitch, [])
        if points and points[-1]["beat"] > start:
            raise ValueError(f"Overlapping gestures on key {pitch} at beat {start}")
        steps = max(12, int(length * 22))
        for n in range(steps + 1):
            x = n / steps
            up = min(x / peak, (1 - x) / (1 - peak))
            value = round(force * math.sin(0.5 * math.pi * up) ** 1.25)
            points.append({"beat": start + x * length, "value": value})
    return curves


def perform():
    parts = {name: [] for name in DESK}
    gestures = []

    def note(player, at, pitch, length, velocity, word=None, **turns):
        parts[player].append((at, pitch, length, velocity, word, turns))

    def arc(pitch, start, length, force, peak=0.26):
        gestures.append((pitch, start, length, force, peak))

    arrangement.water_piano(note)
    arrangement.stair_runner(note)
    arrangement.hush(note, arc)
    arrangement.mouth(note)
    arrangement.ovation(note)
    arrangement.skater(note)
    arrangement.rubbed(note)
    return parts, fingers(gestures)


def part(run, name, file, notes, pressure):
    level, pan, color, wet = DESK[name]
    voice = run("music.check", voice_file=str(file))
    live = run(
        "music.instrument", voice_file=str(file), voice_hash=voice["voice_hash"], target="track"
    )
    if live.get("warnings"):
        raise AssertionError(live["warnings"])
    track = live["track"]
    run("track.set", track=track, volume_db=level, pan=pan, color=color, name=name)
    if wet:
        run(
            "fx.add",
            track=track,
            plugin="com.suppleaudio.ghyll",
            patch={
                "params": {
                    "mix": wet,
                    "low_cut": 207,
                    "high_cut": 8460,
                    "decay": 172,
                    "predelay": 17,
                    "scatter": 76,
                    "width": 126,
                }
            },
        )

    # Each item starts on the bar containing its first note. Leave a bar to ring.
    notes.sort(key=lambda n: (n[0], n[1]))
    first = math.floor(notes[0][0] / 4) * 4
    end = max(at + duration for at, _, duration, *_ in notes)
    last = min(math.ceil(end / 4) * 4 + 4, BEATS)
    rests = "\n".join(f"{i + 1}: r:w" for i in range((last - first) // 4))
    item = run(
        "item.add", track=track, position=first, length=last - first, name=name, notation=rests
    )["item"]
    knobs = {
        row["knob"]["name"]: row["knob"]
        for row in run("midi.notes", item=item, knobs=True)["knobs"]
    }
    ops = []
    words = {}
    for i, (at, pitch, length, touch, word, turns) in enumerate(notes):
        add = {
            "op": "add",
            "pitch": pitch,
            "start": at - first,
            "length": length,
            "velocity": touch,
        }
        if turns:
            add["turns"] = [
                {"knob": knobs[key], "amount": amount} for key, amount in turns.items() if amount
            ]
        ops.append(add)
        if word:
            words.setdefault(word, []).append(i)
    for pitch, points in pressure.items():
        local = [{"beat": p["beat"] - first, "value": p["value"]} for p in points]
        ops.append({"op": "poly_pressure.set", "pitch": pitch, "points": local})
    run("midi.edit", item=item, ops=ops)

    # As in the roll, choose the syllables after playing the notes.
    played = run("midi.notes", item=item)["notes"]
    if [(round(z["start"] * 960), z["pitch"]) for z in played] != [
        (round((n[0] - first) * 960), n[1]) for n in notes
    ]:
        raise AssertionError(f"A note changed on {name}")
    if pressure:
        points = run("midi.notes", item=item, poly_pressure=True)["poly_pressure"]
        if len(points) != sum(map(len, pressure.values())):
            raise AssertionError(f"A gesture lost points on {name}")
    if words:
        run(
            "midi.edit",
            item=item,
            ops=[{"op": "word", "notes": ids, "word": w} for w, ids in words.items()],
        )
    return item, first


def mix(run, name, save=None):
    out = run("render.mix", name=name, format="wav", bit_depth=32, **BOUNDS)
    if out.get("warnings"):
        raise AssertionError(out["warnings"])
    if save:
        shutil.copyfile(out["path"], save)
    digest = hashlib.sha256(Path(out["path"]).read_bytes()).hexdigest()
    print(name, digest)
    return digest


def remove_solo(run, item, start):
    # Leave the first little answer and the last ensemble in place.
    before = run("midi.notes", item=item)["notes"]
    # Positions in the roll are relative to the item.
    indices = [i for i, n in enumerate(before) if 16 <= start + n["start"] < 32]
    if not indices:
        raise AssertionError("Mouth needs a solo in bars 5–8")
    run("branch.create", name="Your-turn")
    run("midi.edit", item=item, ops=[{"op": "remove", "notes": indices}])
    rest = run("midi.notes", item=item)["notes"]
    if rest != [n for i, n in enumerate(before) if i not in indices]:
        raise AssertionError("The singer changed somewhere else")
    return before, rest


def check_players(run, command):
    plan = run(command)
    if (
        not plan["ready"]
        or len(plan["instruments"]) != 7
        or plan["recordings"] != 1
        or plan["recording_seconds"] != 2
    ):
        raise AssertionError(plan)
    # The only recording we need to share is the first two seconds of Water Piano.
    args = {"include_recordings": True} if command == "music.collect" else {}
    done = run(command, dry_run=False, expect_hash=plan["plan_hash"], **args)
    if done["written"] != 7:
        raise AssertionError(done)


def make(engine, path):
    parts, curves = perform()
    with temporary() as t:
        files = borrow(engine, t)
        with session(engine, path, create=True) as run:
            room(run)
            items = {
                name: part(run, name, files[name], notes, curves if name == "Hush" else {})
                for name, notes in parts.items()
            }
            first = mix(run, "Band", path.with_name("After Hours.wav"))
            singer, start = items["Mouth"]
            before, rest = remove_solo(run, singer, start)
            backing = mix(run, "Backing", path.with_name("Your turn.wav"))
            if backing == first:
                raise AssertionError("The gap should be audible")
            run("branch.switch", name="main")
            run("project.save", history=True)
            check_players(run, "music.collect")
    with session(engine, path, create=False) as run:
        check_players(run, "music.bring")

        def check(label, notes, digest):
            if run("midi.notes", item=singer)["notes"] != notes or mix(run, label) != digest:
                raise AssertionError(label)

        check("Band in another studio", before, first)
        run("branch.switch", name="Your-turn")
        check("Backing in another studio", rest, backing)
        run("history.undo")
        check("One undo", before, first)
        run("history.redo")
        check("One redo", rest, backing)


if __name__ == "__main__":
    build_demo("after-hours", make, __doc__)
