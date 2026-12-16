# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Supple Audio

"""Play the same duet from its written scores and on a keyboard in a fresh studio."""
from __future__ import annotations

import hashlib
from pathlib import Path
import shutil
import sys

HERE = Path(__file__).resolve().parent
sys.dont_write_bytecode = True
sys.path.insert(0, str(HERE.parent))
from music_session import build_demo, session

LENGTH = 52
BOUNDS = dict(bounds="custom", start_beat=0, end_beat=LENGTH, tail_s=0)


def digest(result):
    return hashlib.sha256(Path(result["path"]).read_bytes()).digest()


def mix(run, name, copy_to=None):
    take = run("render.mix", name=name, format="wav", bit_depth=32, analyze="summary", **BOUNDS)
    if copy_to:
        shutil.copyfile(take["path"], copy_to)
        print(name, take["analysis"]["summary"])
    return digest(take)


def transfer(run, command):
    check = run(command)
    if not (check["ready"] and len(check["instruments"]) == 1 and
            check["recordings"] == 1 and check["recording_seconds"] == 2):
        raise AssertionError(check)
    # The low A is ours to share. The player needs just those two seconds.
    permission = dict(include_recordings=True) if command == "music.collect" else {}
    result = run(command, dry_run=False, expect_hash=check["plan_hash"], **permission)
    if result["written"] != 1:
        raise AssertionError(result)


def write(run):
    run("project.set", name="The Skater", title="The Skater", render=BOUNDS, console9=False,
        notes="The first two seconds of Water Piano supply the bow. Double-click Skater "
              "for the score. Choose File → Project instruments to bring in the player, "
              "then switch to Keys. Try a word on the long B in bar 11.")
    run("tempo.set", points=[dict(beat=0, bpm=120)])
    run("key.set", at=0, tonic="A", scale="major")
    run("region.add", name="Across the water", start=0, end=32, color="#64a3c2")
    run("region.add", name="On the other bank", start=32, end=48, color="#c098de")
    run("track.set", track="tr_0", volume_db=4.2)
    piano = run("track.add", name="Water Piano", color="#64a3c2")["track"]
    run("track.set", track=piano, volume_db=-8.7)
    study = run("music.write", track=piano, name="Water Piano", length=32, position=0,
                seed=1, source=(HERE / "water-piano.lua").read_text(encoding="utf-8"))
    low = run("item.duplicate", item=study["item"], to=LENGTH)["id"]
    run("item.set", item=low, name="Low A", length=4, mute=True)
    piece = dict(source=(HERE / "skater.lua").read_text(encoding="utf-8"),
                 length=LENGTH, position=0, input=low, seed=28)

    run("branch.create", name="Keys")
    live = run("music.instrument", target="track", copy_notes=True, **piece)
    if (live.get("warnings") or live["material_seconds"] != 2 or live["notes"] != 37 or
            live["turns"] != dict(events=37, clamped=0)):
        raise AssertionError("Check the keyboard copy, touch and bank of each note")
    run("track.set", track=live["track"], color="#c098de")
    played = mix(run, "Keys")

    run("branch.switch", name="main")
    skater = run("track.add", name="Skater", color="#c098de")["track"]
    score = run("music.write", name="Skater", track=skater, **piece)["item"]
    run("project.save")
    transfer(run, "music.collect")
    return score, live["item"], played


def change_one_note(run, item):
    def notes():
        return run("midi.notes", item=item)["notes"]

    before = notes()
    index = next(i for i, n in enumerate(before) if n["pitch"] == 59 and n["start"] == 40)
    selection = dict(item=item, notes=[index], preview=False)
    current = digest(run("midi.preview", **selection))
    tried = digest(run("midi.preview", word="climb", **selection))
    if current == tried or notes() != before:
        raise AssertionError("The trial should change only what you hear")
    run("midi.edit", item=item, ops=[dict(op="word", notes=[index], word="climb")])
    after = notes()
    changed = [i for i, (old, new) in enumerate(zip(before, after)) if old != new]
    if (digest(run("midi.preview", **selection)) != tried or changed != [index] or
            len(before) != len(after)):
        raise AssertionError("Only the long B should change, exactly as heard")
    run("history.undo")
    if notes() != before:
        raise AssertionError("The first take should be back")


def try_another_body(run, score):
    # Hear the sound of a different body on the very same bow stroke.
    # A change to its filter reaches both parts, including the high E.
    strike = dict(item=score, key=59, word="climb", hold=2, velocity=.75)
    path = run("music.trace", **strike, limit=64)
    body = next(stage for stage in path["stages"] if stage["op"] == "lowpass")
    listen = dict(**strike, preview=False, include_audio=False)
    original = digest(run("music.preview", **listen))
    sounds = {original}
    for op in ("bandpass", "highpass"):
        trial = run("music.preview", **listen, swap=dict(stage=body["id"], op=op))
        edit = trial["stage_edit"]
        if edit["events"] != 37 or edit["instruments"] != ["Skater"]:
            raise AssertionError(edit)
        written = run("music.preview", **listen, patch=edit["patch"])
        if digest(written) != digest(trial):
            raise AssertionError("The filter in the draft should sound exactly as auditioned")
        sounds.add(digest(trial))
    if len(sounds) != 3 or digest(run("music.preview", **listen)) != original:
        raise AssertionError("Three different sounds should leave the bow as written")


def build(engine: Path, path: Path):
    with session(engine, path, create=True) as run:
        score, roll, first = write(run)
    with session(engine, path, create=False) as run:
        mix(run, "Score", path.with_name("as-written.wav"))
        for key in (33, 76, 93):
            trace = run("music.trace", item=score, key=key, hold=5, bins=12, limit=64)
            output = next(stage for stage in trace["stages"] if stage.get("output"))
            # The penultimate bin is inside the hold. The last includes the release.
            if max(map(abs, output["bins"][-2])) < .005 or trace["peak"] >= 1:
                raise AssertionError(f"Check the sustained bow on MIDI key {key}")
        try_another_body(run, score)
        transfer(run, "music.bring")
        run("branch.switch", name="Keys")
        if mix(run, "Keyboard", path.with_suffix(".wav")) != first:
            raise AssertionError("Moving the player changed the performance")
        change_one_note(run, roll)


if __name__ == "__main__":
    build_demo("skater", build, __doc__)
