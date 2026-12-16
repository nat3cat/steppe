# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Supple Audio
"""Make two performances of Porcelain. Only the MIDI pedal changes between them."""
from __future__ import annotations

import hashlib
from pathlib import Path
import shutil
import sys

HERE = Path(__file__).resolve().parent
sys.dont_write_bytecode = True
sys.path.insert(0, str(HERE.parent))
from music_session import build_demo, session

LENGTH = 40
BOUNDS = dict(bounds="custom", start_beat=0, end_beat=LENGTH, tail_s=0)


def score(name):
    return (HERE / (name + ".lua")).read_text(encoding="utf-8")


def make(engine: Path, path: Path):
    with session(engine, path, create=True) as run:
        run("project.set", name="Porcelain", title="Porcelain", console9=False, render=BOUNDS,
            notes="One hand-written phrase, two readings of the pedal. Switch to Short-pedal "
                  "for the other duet. Edit Hands in the piano roll. Open Felt and Partner "
                  "and update their MIDI part to hear the difference. Cup is the recording.")
        run("tempo.set", points=[dict(beat=0, bpm=69)])
        for start, end, name, color in (
            (0, 8, "Ask", "#5b88ba"), (8, 17, "Higher", "#6faca3"),
            (17, 28, "Insist", "#d09553"), (28, 40, "Remember", "#b68da8"),
        ):
            run("region.add", start=start, end=end, name=name, color=color)

        def track(name, color, mute=False):
            channel = run("track.add", name=name, color=color)["track"]
            if mute:
                run("track.set", track=channel, mute=True)
            return channel

        hands_track = track("Hands", "#ce9456", mute=True)
        felt_track = track("Felt", "#609bba")
        partner_track = track("Partner", "#659e89")
        cup_track = track("Cup", "#ba86ac", mute=True)
        cup = run("music.write", track=cup_track, name="Cup", seed=3, length=8,
                  source=score("cup"))["item"]
        hands = run("music.write", track=hands_track, name="Hands", length=LENGTH,
                    source=score("hands"))["item"]
        felt = run("music.write", track=felt_track, name="Felt", part=hands, seed=5,
                   source=score("felt"))["item"]
        partner = run("music.write", track=partner_track, name="Partner", seed=5,
                      part=hands, input=cup, source=score("partner"))["item"]

        # Keep a second, independently editable performance. Moving the pedal
        # changes just the MIDI item until both players take a fresh reading.
        run("branch.create", name="Short-pedal")
        run("music.write", item=hands, controls={"Pedal": 0})
        for item in (felt, partner):
            take = run("music.get", item=item)
            if take["part"]["status"] != "changed":
                raise AssertionError("the new pedal should be waiting to be heard")
            run("music.write", item=item, part=hands, expect_hash=take["recipe_hash"])
        run("branch.switch", name="main")
        run("project.save")
        return hands, felt, partner, cup


def verify(engine: Path, path: Path, hands, felt, partner, cup):
    with session(engine, path, create=False) as run:
        material = run("music.get", item=cup)["recipe"]["output_hash"]
        takes = []
        for branch, name, answer in (("main", "porcelain", "sings"),
                                      ("Short-pedal", "porcelain-short", "taps")):
            if branch != "main":
                run("branch.switch", name=branch)
            gestures = run("music.check", item=hands, outline=True)
            if gestures["events"] != 64 or [c["id"] for c in gestures["midi_lanes"]] != ["ch1:cc64"]:
                raise AssertionError("the player needs 64 notes and one damper lane")
            fingers = [{key: p[key] for key in ("pitch", "beat", "length", "velocity", "release_velocity")}
                       for p in gestures["outline"]]
            check = run("music.check", item=partner)
            if check["report"]["Answers"][0]["answer"] != answer:
                raise AssertionError("changing the pedal should change the cup's first answer")
            if run("music.get", item=partner)["recipe"]["input"]["hash"] != material:
                raise AssertionError("both partners need the same recording")
            for item in (felt, partner):
                take = run("music.get", item=item)
                if take["part"]["status"] != "current" or take["part"]["hash"] != check["part"]["hash"]:
                    raise AssertionError("the duet should agree on the pianist's performance")
                rendered = run("music.preview", item=item, preview=False, include_audio=False)
                digest = hashlib.sha256(Path(rendered["path"]).read_bytes()).hexdigest()
                if take["recipe"]["output_hash"] != "sha256:" + digest:
                    raise AssertionError("reopening changed a performance")
            mix = run("render.mix", name=name, format="wav", bit_depth=32, analyze="summary", **BOUNDS)
            target = path.with_name(name + ".wav")
            shutil.copyfile(mix["path"], target)
            print(branch, check["report"]["Balance"], mix["analysis"]["summary"])
            takes.append((fingers, check["part"]["hash"], hashlib.sha256(target.read_bytes()).digest()))
        a, b = takes
        if a[0] != b[0] or a[1] == b[1] or a[2] == b[2]:
            raise AssertionError("two different performances with identical fingers were expected")


def build(engine: Path, path: Path):
    verify(engine, path, *make(engine, path))


if __name__ == "__main__":
    build_demo("porcelain", build, __doc__)
