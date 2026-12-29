# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Supple Audio

"""Play A Show of Hands twice. Leave a coin in the second pair of hands."""
from __future__ import annotations

import hashlib
from pathlib import Path
import shutil
import sys

HERE = Path(__file__).resolve().parent
sys.dont_write_bytecode = True
sys.path.insert(0, str(HERE.parent))
from music_session import build_demo, session, temporary

TITLE = "A Show of Hands"
BOUNDS = dict(bounds="custom", start_beat=0, end_beat=170, tail_s=0)
TEMPO = ((0, 137), (60, 137), (79, 139), (95, 139), (100, 122), (106, 116),
         (113, 122), (120, 141), (155, 141), (160, 130), (165, 116))
SECTIONS = (
    (1, "In the audience", "#efad66", "Dm Dm Dm A7"),
    (5, "A show of hands", "#df755d", "Dm G7 Bbmaj7 A7 Dm G7 Bbmaj7 A7"),
    (13, "The whole theatre", "#80c6a3", "Bbmaj7 C Dm F7 Gm Em7b5 Dm A7"),
    (21, "Up in the gods", "#7795d2", "Ebmaj7 Bbmaj7 C7 A7"),
    (25, "Nobody seated", "#dc6f99", "Dm G7 Bbmaj7 A7 Bbmaj7 C Dm A7"),
    (33, "One more", "#efad66", "D6 D6"),
)

# Each player gets (first bar, length in beats including the ring, seed).
# The long parts have a little overlap so the bell can keep sounding.
BAND = (
    ("Ovation", "#d8894f", 8.1, ((5, 46, 1041), (13, 46, 1041), (25, 50, 1041))),
    ("Whistler", "#80c6a3", 5, ((1, 65, 822), (13, 66, 912), (25, 50, 144))),
    ("Balcony", "#9585cb", -.1, ((5, 46, 1046), (13, 46, 1046), (21, 26, 556), (25, 50, 1046))),
    ("Door", "#628edd", 3.2, ((1, 166, 377),)),
    ("Sole", "#b8615d", 3.8, ((1, 166, 122),)),
    ("Gallery", "#e7995e", 3, ((1, 170, 844),)),
    ("Rattle", "#f1ca6c", -1, ((1, 162, 235),)),
    ("Flutter", "#63b0c4", .1, ((12, 115, 926),)),
)
SAMPLE = {"Gallery", "Rattle", "Flutter", "Whistler"}


def source(name):
    return (HERE / f"{name}.lua").read_text(encoding="utf-8")


def write(run):
    run("project.set", name=TITLE, title=TITLE, console9=False, render=BOUNDS,
        notes="One clap on the muted track supplies every player. Switch to Silver for a coin "
              "in that hand. Undo there to hear the band play the old sound. Redo to catch up. "
              "Open any of the instruments in Players to try it on your own tune.")
    run("timesig.set", bar=1, meter="5/4")
    run("tempo.set", points=[dict(beat=b, bpm=t, ramp=True) for b, t in TEMPO])
    run("key.set", at=0, tonic="D", scale="minor")
    run("key.set", at=160, tonic="D", scale="major")
    for bar, title, color, chords in SECTIONS:
        start = 5*(bar-1)
        end = start+5*len(chords.split())
        run("region.add", start=start, end=end, name=title, color=color)
        for j, chord in enumerate(chords.split()):
            run("chord.set", at=start+5*j, symbol=chord)
    for beat, chord in ((53, "Eb7"), (68, "A7"), (88, "A7"), (148, "A7")):
        run("chord.set", at=beat, symbol=chord)
    run("fx.add", track="tr_0", plugin="com.suppleaudio.hickory",
        patch=dict(params=dict(width=143, bass_mono=True, mono_below=108)))
    run("fx.add", track="tr_0", plugin="com.suppleaudio.treeline",
        patch=dict(params=dict(gain=5.5, ceiling=-1.36, release=91)))

    hands = run("track.add", name="The clap", color="#efad66")["track"]
    run("track.set", track=hands, mute=True)
    clap = run("music.write", name="Three hands", track=hands, length=1,
               source=source("hands"), seed=377)["item"]
    first = {}
    for name, color, level, pages in BAND:
        track = run("track.add", name=name, color=color)["track"]
        run("track.set", track=track, volume_db=level)
        for bar, length, seed in pages:
            voice = name.lower()
            score = source(voice)
            label = name
            if len(pages) > 1:
                label += f" · {bar}"
                part = source(f"parts/{voice}-{bar:02d}")
                score += "\n-- @example\n" + part.split("\n", 2)[-1].lstrip()
            hit = run("music.write", name=label, track=track, position=(bar-1)*5, length=length,
                      source=score, input=clap, seed=seed)
            first.setdefault(name, hit["item"])
            print(label, hit["item"])
    return clap, first


def answers(run, clap, status):
    rows = run("music.list", input=clap)["scores"]
    if len(rows) != 15 or any(row["input"]["status"] != status for row in rows):
        raise AssertionError(f"Expected fifteen {status} answers")
    return rows


def performance(run, rows):
    notes = {}
    for row in rows:
        check = run("music.check", item=row["item"], outline=True)
        if check["events"] != len(check["outline"]):
            raise AssertionError(f"{row['name']} needs a longer outline")
        notes[row["item"]] = check["outline"]
    return notes


def silver(run, clap):
    notes = performance(run, answers(run, clap, "current"))
    run("branch.create", name="Silver")
    run("music.write", item=clap, controls=dict(Coin=1))
    targets = [dict(item=row["item"], expect_hash=row["recipe_hash"],
                    expect_input_hash=row["input"]["current_hash"])
               for row in answers(run, clap, "changed")]
    check = run("music.revise", scores=targets, refresh_input=True)
    if not check["ready"]:
        raise AssertionError(check)
    done = run("music.revise", scores=targets, refresh_input=True, dry_run=False)
    if done["written"] != 15 or done["pending_answers"]:
        raise AssertionError(done)
    if notes != performance(run, answers(run, clap, "current")):
        raise AssertionError("A player changed the notes")
    print(sum(map(len, notes.values())), "strikes kept across", check["frames"], "stereo frames")


def digest(file):
    return hashlib.sha256(Path(file).read_bytes()).digest()


def key(run, **ref):
    p = run("music.preview", key=60, velocity=1, hold=.5, preview=False, include_audio=False, **ref)
    if not .004 < p["peak"] < .9:
        raise AssertionError(p["peak"])
    return digest(p["path"])


def export(run, folder, first):
    folder.mkdir(parents=True)
    players = []
    for name, item in first.items():
        file = folder / f"{name}.instrument"
        out = run("music.instrument", item=item, target="file", path=str(file))
        if bool(out.get("requires_material")) != (name in SAMPLE):
            raise AssertionError(f"Check the recorded material for {name}")
        players.append((file, out["voice_hash"], out["plugin"], key(run, item=item)))
    return players


def mix(run, name, copy_to=None):
    out = run("render.mix", name=name, format="wav", bit_depth=32, analyze="summary", **BOUNDS)
    if copy_to:
        shutil.copyfile(out["path"], copy_to)
        print(name, out["analysis"]["summary"])
    return digest(out["path"])


def try_a_word(run, item):
    # The lower player now follows written beats. Trying a different
    # word on the opening A must leave everyone else alone.
    def hear(**kwargs):
        return run("music.preview", item=item, event=1, preview=False, include_audio=False, **kwargs)

    trial = hear(word="away")
    edit = trial["word_edit"]
    if edit.get("events") != [1] or digest(trial["path"]) != digest(hear(patch=edit["patch"])["path"]):
        raise AssertionError("Check the opening A and its lower answer")


def make(engine, path):
    folder = path.parent
    with session(engine, path, create=True) as run:
        clap, first = write(run)
        try_a_word(run, first["Ovation"])
        main = mix(run, "Main", folder / f"{TITLE}.wav")
        players = export(run, folder / "Players" / "Clap", first)
        silver(run, clap)
        coin = mix(run, "Coin", folder / "Silver.wav")
        extra = export(run, folder / "Players" / "Silver", first)
        for before, after in zip(players, extra):
            if before[-1] == after[-1]:
                raise AssertionError(f"{before[0].name} did not pick up the coin")
        players.extend(extra)
        run("branch.switch", name="main")
        run("project.save", history=True)
    with session(engine, path, create=False) as run:
        if coin == main or mix(run, "Clap") != main:
            raise AssertionError("Check the original mix")
        run("branch.switch", name="Silver")
        for command, status, expected in ((None, "current", coin), ("history.undo", "changed", main),
                                          ("history.redo", "current", coin)):
            if command:
                run(command)
            answers(run, clap, status)
            if mix(run, "Check") != expected:
                raise AssertionError(f"Different mix after {command or 'switch'}")
    with temporary() as tmp, session(engine, tmp / "New.json", create=True) as run:
        for file, hash_, plugin, sound in players:
            ref = dict(voice_file=str(file), voice_hash=hash_)
            if run("music.instrument", **ref)["plugin"] != plugin or key(run, **ref) != sound:
                raise AssertionError(f"{file} lost its sound")
    print("Both branches, one undo and redo, and sixteen players in an empty studio agree.")


if __name__ == "__main__":
    build_demo("show-of-hands", make, __doc__)
