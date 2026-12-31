# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Supple Audio
"""Play a piece without lifting a finger. Then trade the jobs of the two hands."""
from __future__ import annotations

import hashlib
from pathlib import Path
import shutil
import sys

HERE = Path(__file__).resolve().parent
sys.dont_write_bytecode = True
sys.path.insert(0, str(HERE.parent))
from music_session import build_demo, session, temporary

TITLE = "Nobody Moves"
KEYS = (50, 57, 62, 64, 65, 69, 72)
TEMPO = ((0, 112), (4, 116), (14, 116), (20, 115), (26, 102), (28, 121),
         (42, 126), (49, 129), (55, 132), (57, 108), (60, 111), (64, 120),
         (70, 133), (73, 134), (76, 124), (81, 99), (86, 111), (94, 114),
         (99, 101), (104, 99), (112, 86))
BOUNDS = dict(bounds="custom", start_beat=0, end_beat=121, tail_s=0)


def write(run):
    run("project.set", name=TITLE, title=TITLE, console9=False, render=BOUNDS,
        notes="File → Project instruments brings Hush into this studio. Play from the "
              "start. Seven notes begin together and each lasts the whole piece. "
              "Open the item in the piano roll. Right-click F4 and choose Draw finger "
              "pressure. On Mirror the two hands trade curves in one undo step.")
    run("timesig.set", bar=1, meter="7/4")
    run("tempo.set", points=[dict(beat=b, bpm=t, ramp=True) for b, t in TEMPO])
    run("key.set", at=0, tonic="D", scale="minor")
    for start, end, name, color in ((0, 28, "Far bank", "#71a0c8"),
                                    (28, 56, "A small motor", "#d3a45f"),
                                    (56, 84, "Lift", "#e17763"),
                                    (84, 116, "The other way up", "#619c94")):
        run("region.add", start=start, end=end, name=name, color=color)
    live = run("music.instrument", target="track", seed=617,
               source=(HERE / "hush.lua").read_text(encoding="utf-8"))
    if live.get("warnings") or not live["keyboard"]["pressure"]:
        raise AssertionError(live)
    track = live["track"]
    run("track.set", track=track, color="#619c94")
    item = run("music.write", name=TITLE, track=track, position=0, length=116,
               source=(HERE / "pressure.lua").read_text(encoding="utf-8"))["item"]
    run("fx.add", track=track, plugin="com.suppleaudio.cavern",
        patch=dict(params=dict(mix=33, low_cut=132, high_cut=10400, decay="2.6 s",
                               pre_delay=15, diffusion=72, width=124)))
    run("fx.add", track="tr_0", plugin="com.suppleaudio.kestrel",
        patch=dict(params=dict(gain=5.85, ceiling=-1.58, release=148)))
    return live, item


def hands(run, item):
    score = run("midi.notes", item=item, poly_pressure=True)
    if score["notes"] != [dict(pitch=p, start=0, length=116, velocity=83) for p in KEYS]:
        raise AssertionError("The chord changed")
    points = score["poly_pressure"]
    if len(points) != 3671:
        raise AssertionError("Check the pressure curves")
    return {p: [dict(beat=e["beat"], value=e["value"]) for e in points if e["pitch"] == p]
            for p in KEYS}


def mirror(run, item, curves):
    # Put the lowest player's breath on the highest key and so on.
    # Neither the notes nor the middle finger's curve moves.
    reflected = dict(zip(reversed(KEYS), curves.values()))
    run("branch.create", name="Mirror")
    ops = []
    for pitch, points in reflected.items():
        if curves[pitch] != points:
            ops.append(dict(op="poly_pressure.clear", pitch=pitch))
            ops.append(dict(op="poly_pressure.set", pitch=pitch, points=points))
    run("midi.edit", item=item, ops=ops)
    if hands(run, item) != reflected:
        raise AssertionError("The fingers should be reversed")
    return reflected


def transfer(run, command):
    plan = run(command)
    if not plan["ready"] or len(plan["instruments"]) != 1 or plan["recordings"]:
        raise AssertionError(plan)
    result = run(command, dry_run=False, expect_hash=plan["plan_hash"])
    if result["written"] != 1:
        raise AssertionError(result)


def digest(result):
    return hashlib.sha256(Path(result["path"]).read_bytes()).digest()


def mix(run, name, copy_to=None):
    out = run("render.mix", name=name, format="wav", bit_depth=32, analyze="summary", **BOUNDS)
    if copy_to:
        shutil.copyfile(out["path"], copy_to)
        print(name, out["analysis"]["summary"])
    return digest(out)


def alone(run, item, pitch):
    return digest(run("midi.preview", item=item, notes=[KEYS.index(pitch)], preview=False))


def touch(run, **voice):
    # A dry key can be heard with a steady finger even without a pressure keyboard.
    keys = [digest(run("music.preview", key=65, hold=2, pressure=p, include_audio=False,
                       preview=False, **voice)) for p in (0, .6, 1)]
    if len(set(keys)) != len(keys):
        raise AssertionError("Hush should respond to all three pressures")
    return keys


def make(engine, path):
    folder = path.parent
    file = folder / "Hush.instrument"
    with session(engine, path, create=True) as run:
        live, item = write(run)
        original = hands(run, item)
        print("Pressure points per key", {k: len(v) for k, v in original.items()})
        run("music.instrument", fx=live["fx"], path=str(file), target="file")
        dry = touch(run, fx=live["fx"])
        main = mix(run, "Main", folder / f"{TITLE}.wav")
        other = mirror(run, item, original)
        reverse = mix(run, "Mirror", folder / "Mirror.wav")
        if main == reverse:
            raise AssertionError("Exchanging the curves should change the music")
        run("branch.switch", name="main")
        run("project.save", history=True)
        transfer(run, "music.collect")
    with session(engine, path, create=False) as run:
        transfer(run, "music.bring")
        if hands(run, item) != original or mix(run, "Main") != main:
            raise AssertionError("Check the first handoff")
        e, f = (alone(run, item, pitch) for pitch in (64, 65))
        run("branch.switch", name="Mirror")
        if hands(run, item) != other or mix(run, "Mirror") != reverse:
            raise AssertionError("Check the second handoff")
        if alone(run, item, 64) != e or alone(run, item, 65) == f:
            raise AssertionError("E should sound the same and F should change")
        run("history.undo")
        if hands(run, item) != original or mix(run, "Back") != main:
            raise AssertionError("One undo should restore the whole performance")
        run("history.redo")
        if hands(run, item) != other:
            raise AssertionError("Check the redo")
    with temporary() as private, session(engine, private / "home.json", create=True) as run:
        player = run("music.instrument", target="track", voice_file=str(file))
        if player["plugin"] != live["plugin"] or touch(run, fx=player["fx"]) != dry:
            raise AssertionError("The loose instrument should play the same way")


if __name__ == "__main__":
    build_demo("nobody-moves", make, __doc__)
