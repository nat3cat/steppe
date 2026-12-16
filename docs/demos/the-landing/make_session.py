# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Supple Audio

"""Write The Landing in one studio and play it back in two more."""
from __future__ import annotations

import hashlib
from pathlib import Path
import shutil
import sys

HERE = Path(__file__).resolve().parent
sys.dont_write_bytecode = True
sys.path.insert(0, str(HERE.parent))
from music_session import build_demo, session, temporary

BOUNDS = dict(bounds="custom", start_beat=0, end_beat=48, tail_s=0)
PARTS = (
    ("lead", "Bellows", "#e79057", -2.2),
    ("hall", "Stairwell", "#77bda9", .25),
    ("reed", "Held breath", "#6c9bcb", -1.3),
    ("notes", "Stair runner", "#c68295", -.71),
    ("bed", "Windows", "#8991bf", .3),
    ("steps", "Treads", "#c6ab67", .75),
)


def source(name):
    text = (HERE / (name + ".lua")).read_text(encoding="utf-8")
    if name in ("hall", "reed", "notes", "drawing"):
        # Make each answer self-contained. The two files share a header.
        return source("listen") + text.split("\n", 2)[2]
    return text


def instruments(run, command):
    plan = run(command)
    if not plan["ready"] or len(plan["instruments"]) != 1 or plan["recordings"]:
        raise AssertionError(plan)
    done = run(command, dry_run=False, expect_hash=plan["plan_hash"])
    if done["written"] != 1:
        raise AssertionError(done)


def write(run):
    run("project.set", name="The Landing", title="The Landing", console9=False, render=BOUNDS,
        notes="Choose File → Project instruments to bring in the bass. Play from bar 7. "
              "Undo once to hear the answers to the earlier take, then Redo. "
              "Open Bellows · 3 to try another last note.")
    run("tempo.set", points=[dict(beat=0, bpm=84)])
    run("key.set", at=0, tonic="B", scale="minor")
    run("track.set", track="tr_0", volume_db=1.75)
    tracks = {}
    for part, name, color, level in PARTS:
        if part == "notes":
            track = run("music.instrument", source=source("bass"), target="track")["track"]
        else:
            track = run("track.add", name=name)["track"]
        run("track.set", track=track, name=name, color=color, volume_db=level)
        tracks[part] = track
    lane = run("env.add", track=tracks["bed"], param="volume", points=[dict(beat=0, value=-12)])

    for flight, title in enumerate(("At the door", "First turn", "Another answer", "Above us"), 1):
        at = (flight-1)*12
        run("region.add", start=at, end=at+12, name=title, color=PARTS[flight-1][2])
        phrase = {}
        for part, name, _, _ in PARTS:
            recording = dict(input=phrase["lead"]) if part in ("hall", "reed", "notes") else {}
            controls = dict(Flight=flight)
            if part == "lead" and flight == 4:
                controls.update(Open=.392, Air=.224, Depth=1.081, Flutter=.27, Lean=-.52, Stay=.083)
            row = run("music.write", track=tracks[part], source=source(part), seed=381,
                      length=12, position=at, name=f"{name} · {flight}", controls=controls, **recording)
            phrase[part] = row["item"]
        run("music.automate", name=f"Breath · {flight}", env=lane["env"], source=source("drawing"),
            input=phrase["lead"], length=12, position=at)
        if flight == 3:
            third = phrase
            # Make the pickup anticipate the last flight, by hand.
            last = len(run("midi.notes", item=third["notes"])["notes"])-1
            run("midi.edit", item=third["notes"], ops=[dict(op="move", notes=[last], beats=-.19)])

    run("music.write", item=third["lead"], controls=dict(Late=.34, Stay=.54, Step=-5))
    run("project.save")
    instruments(run, "music.collect")
    return third


def answers(run, lead, status):
    rows = run("music.list", input=lead)["scores"]
    if len(rows) != 4 or any(row["input"]["status"] != status for row in rows):
        raise AssertionError(f"Expected four {status} answers")
    return rows


def refresh(run, third):
    def last():
        return run("music.check", item=third["hall"])["report"]["Last"]

    def pickup():
        return run("midi.notes", item=third["notes"])["notes"][-1]

    old, hand = last(), pickup()
    targets = []
    for row in answers(run, third["lead"], "changed"):
        kind = "automation_item" if row["kind"] == "automation" else "item"
        target = {kind: row[kind], "expect_hash": row["recipe_hash"],
                  "expect_input_hash": row["input"]["current_hash"]}
        if row["kind"] == "midi":
            target["expect_midi_hash"] = row["midi_hash"]
        targets.append(target)

    check = run("music.revise", scores=targets, refresh_input=True)
    if not check["ready"]:
        raise AssertionError(check)
    done = run("music.revise", scores=targets, refresh_input=True, dry_run=False)
    if done["written"] != 4 or hand != pickup() or abs(hand["start"] - 11.13) > .002:
        raise AssertionError("All four players must follow her and keep the hand edit")
    if done["pending_answers"]:
        raise AssertionError("One of the answers is still listening to an older take")
    new = last()
    if old[0] != 66 or new[0] != 61 or new[1] < old[1]+.8:
        raise AssertionError((old, new))
    print("Last note, end and reply in beats", old, "→", new)
    run("project.save", history=True)


def mix(run, name, copy_to=None):
    result = run("render.mix", name=name, format="wav", bit_depth=32, analyze="summary", **BOUNDS)
    path = Path(result["path"])
    if copy_to:
        shutil.copyfile(path, copy_to)
        print(result["analysis"]["summary"])
    return hashlib.sha256(path.read_bytes()).digest()


# A single key should sound the same in a studio that has never seen the song.
def strike(run, key, **voice):
    result = run("music.preview", key=key, hold=.75, velocity=1,
                 include_audio=False, preview=False, **voice)
    if not .005 < result["peak"] < 1:
        raise AssertionError(f"Unexpected key level {result['peak']}")
    return hashlib.sha256(Path(result["path"]).read_bytes()).digest()


def players(run, third, folder):
    folder.mkdir()
    exported = []
    for part, name, _, _ in PARTS:
        path = folder / f"{name}.instrument"
        voice = dict(source=source("bass")) if part == "notes" else dict(item=third[part])
        key = {"hall": 69, "notes": 37, "steps": 78}.get(part, 60)
        expected = strike(run, key, **voice)
        file = run("music.instrument", target="file", path=str(path), **voice)
        exported.append((dict(voice_file=str(path), voice_hash=file["voice_hash"]), key, expected))
    return exported


def check_stairwell(run, item):
    # From, Distance and Rewind can all move independently on each key.
    live = run("music.instrument", item=item, target="track", copy_notes=True)
    notes = run("midi.notes", item=live["item"])["notes"]
    backwards = [note for note in notes
                 if any(t["knob"]["name"] == "Rewind" and t["amount"] == -2
                        for t in note.get("turns", []))]
    if len(notes) != 9 or len(backwards) != 3:
        raise AssertionError("All nine echoes must reach the roll, three running backwards")


def check_endings(run):
    """Try the edits in the empty studio. Leave the delivered takes alone."""
    run("tempo.set", points=[dict(beat=0, bpm=84)])
    track = run("track.add", name="Practice")["track"]

    def sing(program, **controls):
        return run("music.write", source=program, track=track, controls=controls,
                   length=12, position=0, seed=381)["item"]

    def last(lead, key):
        heard = run("music.check", source=source("listen"), input=lead, length=12)["report"]["Last"]
        if heard[0] != key:
            raise AssertionError(f"Expected {key}, heard {heard}")
        return heard[1]

    last(sing(source("lead"), Flight=1, Step=-7), 57)
    third = sing(source("lead"), Flight=3, Step=-5, Late=.34, Stay=.54)
    for beats in (6, 5):
        run("item.set", item=third, length=beats)
        if abs(last(third, 61) - beats) > .02:
            raise AssertionError("The band missed a held note at the cut")
    last(sing("play(sine(pitch),0,60,1,.4)\nplay(sine(pitch),2,66,1,.05)"), 66)
    second = sing(source("lead"), Flight=2, Late=.4, Stay=.55, Step=-2, Depth=.65)
    last(second, 69)
    run("music.check", input=second, source=source("reed"), controls=dict(Flight=2), length=12)
    fourth = sing(source("lead"), Flight=4, Late=.4, Stay=.55, Open=.392,
                  Air=.224, Depth=1.081, Flutter=.27, Lean=-.52)
    last(fourth, 59)
    for name in ("hall", "reed", "notes"):
        run("music.check", input=fourth, source=source(name), controls=dict(Flight=4), length=12)
    print("Low, trimmed, quiet and late endings checked.")


def build(engine: Path, path: Path):
    # Limit discovery to the player from this build, even on a studio machine.
    player = next((p / "plugins/clap/Script Player.clap" for p in engine.parents
                   if (p / "plugins/clap/Script Player.clap").exists()), None)
    if player is None:
        raise FileNotFoundError("Build Script Player alongside the engine first")
    with session(engine, path, create=True, plugin_path=player) as run:
        third = write(run)
    with session(engine, path, create=False, plugin_path=player) as run:
        instruments(run, "music.bring")
        before = mix(run, "earlier", path.with_name("earlier-answers.wav"))
        refresh(run, third)
        after = mix(run, "landing", path.with_suffix(".wav"))
        band = players(run, third, path.parent / "Players")
        if before == after:
            raise AssertionError("The answers didn't change")
    with session(engine, path, create=False, plugin_path=player) as run:
        instruments(run, "music.bring")
        for command, status, digest in ((None, "current", after), ("history.undo", "changed", before),
                                        ("history.redo", "current", after)):
            if command:
                run(command)
            answers(run, third["lead"], status)
            if mix(run, command or "opened") != digest:
                raise AssertionError(f"Different mix after {command or 'reopening'}")
        check_stairwell(run, third["hall"])
    print("Reopen, Undo and Redo reproduced both mixes exactly.")
    with temporary() as studio, session(engine, studio / "empty.json", create=True,
                                        plugin_path=player) as run:
        for voice, key, expected in band:
            if strike(run, key, **voice) != expected:
                raise AssertionError(f"A key changed on {voice['voice_file']}")
        print(f"{len(band)} playable instruments in an empty studio.")
        check_endings(run)


if __name__ == "__main__":
    build_demo("the-landing", build, __doc__)
