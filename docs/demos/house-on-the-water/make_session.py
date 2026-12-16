# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Supple Audio
"""Build an editable session using a private MCP engine. All sound comes from the Lua scores."""
from __future__ import annotations

import hashlib
from pathlib import Path
import shutil
import sys
import textwrap

HERE = Path(__file__).resolve().parent
sys.dont_write_bytecode = True
sys.path.insert(0, str(HERE.parent))
from music_session import build_demo, session

TITLE = "A House on the Water"
LENGTH = 38
PARTS = {
    # Score name, track colour, a key to try after the project reopens.
    "Gannet": ("#ed984c", 69),
    "Flint": ("#cc755d", 36),
    "Jetty": ("#688fbc", 38),
    "Undertow": ("#589e93", 60),
    "Gull": ("#a489bb", 57),
}
BOUNDS = dict(bounds="custom", start_beat=0, end_beat=LENGTH, tail_s=0)


def score(name: str) -> str:
    file = name.lower().replace(" ", "-") + ".lua"
    return (HERE / file).read_text(encoding="utf-8")


def ensemble_score() -> str:
    """Keep Insert functions useful for the whole band as well as each part."""
    definitions, examples = [], []
    for name in PARTS:
        functions, example = score(name).split("-- @example\n")
        if definitions:
            # The five scores share a licence header.
            functions = functions.split("\n\n", 1)[1]
        definitions.append(functions.strip())
        examples.append("do\n" + textwrap.indent(example.strip(), "    ") + "\nend")
    return "\n\n".join([*definitions, "-- @example", *examples]) + "\n"


def make(engine: Path, path: Path):
    with session(engine, path, create=True) as run:
        run("project.set", name=TITLE, title=TITLE, console9=False, render=BOUNDS,
            notes="Five parts played from one recording. Double-click a coloured item "
                  "to edit its score. Unmute Water Piano at bar 11 to hear the source. "
                  "On the Ensemble branch the five parts share a single program.")
        run("tempo.set", points=[dict(beat=0, bpm=93), dict(beat=40, bpm=120)])
        for start, end, name, color in (
            (0, 18, "On the water", "#589e93"),
            (18, 22, "Updraft", "#a489bb"),
            (22, 38, "Home", "#ed984c"),
            (40, 72, "Material", "#688fbc"),
        ):
            run("region.add", start=start, end=end, name=name, color=color)

        piano = run("track.add", name="Water Piano", color="#929aa8")["track"]
        run("track.set", track=piano, mute=True)
        original = run("music.write", source=score("Water Piano"), track=piano, seed=1,
                       name="Water Piano", position=40, length=32)["item"]
        phrase = dict(length=LENGTH, position=0, seed=207, input=original)

        # Keep the one-program version alive on its own project branch.
        run("branch.create", name="Ensemble")
        band = run("track.add", name=TITLE, index=0, color="#589e93")["track"]
        ensemble = run("music.write", track=band, source=ensemble_score(),
                       name=TITLE, **phrase)["item"]

        run("branch.switch", name="main")
        items = {}
        for i, (name, (color, _)) in enumerate(PARTS.items()):
            track = run("track.add", name=name, color=color, index=i)["track"]
            items[name] = run("music.write", track=track, name=name,
                              source=score(name), **phrase)["item"]
        run("project.save")
        return original, items, ensemble


def compare_edits(run, items):
    """A listening switch has to sound like the corresponding edit to the score."""
    def listen(item, **changes):
        result = run("music.preview", item=item, event=1, preview=False,
                     include_audio=False, **changes)
        if result.get("listen_gain_db", 0) or result.get("dc_removed") or not 0 < result["peak"] < 1:
            raise AssertionError("this quiet strike should need no listening trim")
        return hashlib.sha256(Path(result["path"]).read_bytes()).digest()

    reed = items["Gannet"]
    stages = run("music.trace", item=reed, event=1, limit=64)["stages"]
    throat = next(row for row in stages if row["op"] == "add")["inputs"][1]["mute"]
    dry = listen(reed, without=throat)
    if dry == listen(reed) or dry != listen(reed, controls={"Open": 0}):
        raise AssertionError("removing the resonance should close the vowel")

    kit = items["Flint"]
    code = score("Flint")
    line = next(i for i, text in enumerate(code.splitlines(), 1) if "local hairs" in text)
    stages = run("music.trace", item=kit, event=1, limit=64)["stages"]
    brush = next(row["id"] for row in stages if row["line"] == line and row["bypass"])
    edit = code.replace("highpass(brush, 2900 + velocity * 4200)", "brush")
    raw = listen(kit, without=brush)
    if raw == listen(kit) or raw != listen(kit, source=edit):
        raise AssertionError("bypass changed the brush's random movement")


def verify(engine: Path, path: Path, original, items, ensemble):
    with session(engine, path, create=False) as run:
        source = run("music.get", item=original)["recipe"]["output_hash"]
        for name, item in items.items():
            recipe = run("music.get", item=item)["recipe"]
            if recipe["input"]["hash"] != source or recipe["source"] != score(name):
                raise AssertionError(f"{name} lost its source or recording")
            if not run("music.check", item=item)["renderable"]:
                raise AssertionError(f"{name} exceeds its render budget")
            if not run("music.instrument", item=item)["requires_material"]:
                raise AssertionError(f"{name} did not build a playable sampler")
            strike = run("music.preview", item=item, key=PARTS[name][1], include_audio=False)
            if not 0 < strike["peak"] < 1:
                raise AssertionError(f"{name} key audition peak is {strike['peak']}")
        compare_edits(run, items)
        mix = run("render.mix", name=TITLE, format="wav", bit_depth=32, analyze="summary", **BOUNDS)
        shutil.copyfile(mix["path"], path.with_suffix(".wav"))
        print(mix["analysis"]["summary"])
        run("branch.switch", name="Ensemble")
        check = run("music.check", item=ensemble)
        if set(check["instruments"]) != set(PARTS) or not check["renderable"]:
            raise AssertionError("the ensemble must contain all five playable instruments")
        replay = run("music.preview", item=ensemble, preview=False, include_audio=False)
        digest = hashlib.sha256(Path(replay["path"]).read_bytes()).hexdigest()
        saved = run("music.get", item=ensemble)["recipe"]
        if "sha256:" + digest != saved["output_hash"]:
            raise AssertionError("reopening the score changed the ensemble's sound")
        print(f'{check["events"]} events from one recording')
        # Switching to inspect another branch leaves the saved session on main.


def build(engine: Path, path: Path):
    verify(engine, path, *make(engine, path))


if __name__ == "__main__":
    build_demo("house-on-the-water", build, __doc__)
