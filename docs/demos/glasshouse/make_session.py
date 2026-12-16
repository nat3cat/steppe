# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Supple Audio

"""Write Glasshouse from scores, reopen the song and bounce it in a clean studio."""
from __future__ import annotations

import hashlib
from pathlib import Path
import shutil
import sys

HERE = Path(__file__).resolve().parent
sys.dont_write_bytecode = True
sys.path.insert(0, str(HERE.parent))
from music_session import build_demo, session, temporary

BOUNDS = dict(bounds="custom", start_beat=0, end_beat=246, tail_s=0)
SYMBOLS = dict(zip("DcbfAEgXGB", "Dmaj9 C#m7 Bm11 F#m9 Amaj9 E9 G#m7b5 C#7b9 Gmaj9 B9".split()))
SECTIONS = (
    ("Condensation", "DcbX", "#84d9e3"),
    ("Two step", "DcbfDAgX", "#ed9259"),
    ("First breath", "DcbfDAgX", "#e37888"),
    ("Cut up", "fbDEAcbX", "#e85394"),
    ("Under glass", "GDEAfBbX", "#9075c9"),
    ("Pressure", "DbgX", "#519995"),
    ("Double voice", "DcbfDAgX", "#e37888"),
    ("Shatter", "fbDEAcbX", "#ce5540"),
    ("After rain", "Dcbf", "#84d9e3"),
)
CHART = "".join(section[1] for section in SECTIONS)
# Zero-based bar, number of bars. An extra six beats let releases overlap
# the next section. The pickup notes live just before their downbeats.
PARTS = {
    "Tines": ((0, 4), (4, 8), (12, 8), (20, 8), (28, 8), (36, 4), (40, 8), (48, 8), (56, 4)),
    "Droplets": ((0, 4), (4, 8), (28, 8), (48, 8), (56, 4)),
    "Mouth": ((3, 1), (11, 1), (12, 8), (20, 8), (28, 8), (39, 1), (40, 8), (48, 8)),
    "Violas": ((8, 4), (16, 4), (24, 4), (28, 8), (36, 4), (44, 4), (48, 8), (59, 1)),
}


def read(name):
    return (HERE / (name + ".lua")).read_text(encoding="utf-8")


def excerpt(name):
    # The finished score already carries the shared file header.
    return read(name).split("\n\n", 1)[1]


def score(name, first=0, count=60):
    """The saved take holds a complete program. Keep its voice reusable on its own."""
    voice, marker, phrase = read(name.lower()).partition("-- @example")
    if name == "Mouth":
        phrase = excerpt("lead")
    if name not in PARTS and name != "Sub":
        return voice + marker + phrase
    lines = [voice + marker, f"local first,count = {first},{count}"]
    if name != "Mouth":
        lines.extend(("local chart = {" + ",".join(map(repr, CHART)) + "}", excerpt("changes")))
    return "\n".join(lines + [phrase.lstrip()])


def make(engine: Path, path: Path):
    with session(engine, path, create=True) as run:
        run("project.set", name="Glasshouse", title="Glasshouse", console9=False, render=BOUNDS,
            notes="Open a coloured item in Music to work on its sound or phrase. The muted Foot "
                  "plays the kick and shapes two volume curves. Shards cuts up the first full "
                  "Mouth hook. The six beats of overlap let the ends of the words ring.")
        run("tempo.set", points=[dict(beat=0, bpm=125)])
        run("key.set", at=0, tonic="F#", scale="minor")
        at = 0
        for title, bars, color in SECTIONS:
            end = at + 4 * len(bars)
            run("region.add", start=at, end=end, name=title, color=color)
            for symbol in bars:
                run("chord.set", at=at, symbol=SYMBOLS[symbol])
                at += 4

        run("track.set", track="tr_0", volume_db=1)
        glass = run("track.add", type="buss", name="Glass", color="#518c9a")["track"]
        tracks = {}
        for name, db, color in (
            ("Tines", 1.3, "#d99651"), ("Droplets", -.6, "#84d9e3"), ("Mouth", -.45, "#e37888"),
            ("Violas", .4, "#9075c9"), ("Sub", -2.8, "#557ade"), ("Kick", -.6, "#ce5540"),
            ("Claps", -3.4, "#ed9259"), ("Shaker", 1.45, "#e5c883"), ("Weather", -1.6, "#519995"),
            ("Shards", 0, "#e85394"), ("Foot", 0, "#948b83"),
        ):
            parent = glass if name in PARTS else "tr_0"
            channel = run("track.add", name=name, color=color, parent=parent)["track"]
            run("track.set", track=channel, volume_db=db, mute=name == "Foot")
            tracks[name] = channel

        items = {}

        def write(name, first=0, count=60, length=256, **kwargs):
            title = f"{name} · {first + 1}" if name in PARTS else name
            result = run("music.write", name=title, track=tracks[name], position=first * 4,
                         length=length, source=score(name, first, count), seed=2709, **kwargs)
            print(title, result["item"], result["kind"])
            items[name, first] = result["item"]
            return result["item"]

        foot = write("Foot")
        write("Kick", part=foot)
        curves = []
        for track, depth in ((glass, 6.1), (tracks["Sub"], 19.2)):
            base = 0 if track == glass else -2.8
            lane = run("env.add", track=track, param="volume", points=[dict(beat=0, value=base)])
            curve = run("music.automate", name="Room for the kick", env=lane["env"],
                        part=foot, source=read("space"),
                        controls={"Depth": depth}, position=0, length=256)
            curves.append(curve["automation_item"])
        for name in ("Sub", "Claps", "Shaker", "Weather"):
            write(name)
        for name, sections in PARTS.items():
            for first, count in sections:
                write(name, first, count, length=4 * count + 6)
        write("Shards", first=36, length=84, input=items["Mouth", 12])
        run("project.save")
        return items, curves


# One strike to compare with the same key played in an empty studio.
KEYS = {"Underfoot": 37, "Heel": 36, "Three hands": 38, "Rim": 40, "Sand": 42, "Shards": 69}


def strike(run, name, **source):
    probe = run("music.preview", key=KEYS.get(name, 60), velocity=1, hold=.55,
                include_audio=False, preview=False, **source)
    if not .01 < probe["peak"] < 1:
        raise AssertionError(f"{name} key audition peak is {probe['peak']}")
    return hashlib.sha256(Path(probe["path"]).read_bytes()).digest()


def export(run, folder, items):
    folder.mkdir()
    voices = []
    seen = set()
    for (track, _), item in items.items():
        if track in seen:
            continue
        seen.add(track)
        for name in run("music.check", item=item)["instruments"]:
            file = folder / (name + ".instrument")
            key = strike(run, name, item=item, instrument=name)
            voice = run("music.instrument", target="file", item=item, instrument=name, path=str(file))
            voices.append((name, file, voice["voice_hash"], voice["plugin"], key))
    if len(voices) != 12:
        raise AssertionError("one of the players is missing")
    return voices


def verify(engine: Path, path: Path, items, curves):
    with session(engine, path, create=False) as run:
        if run("music.check", item=items["Foot", 0])["events"] != 138:
            raise AssertionError("lost a footstep")
        kick = run("music.get", item=items["Kick", 0])["part"]
        for lane in curves:
            if run("music.get", automation_item=lane)["part"] != kick or kick["status"] != "current":
                raise AssertionError("the volume curves must follow the same steps as the drum")
        hook = run("music.get", item=items["Mouth", 12])["recipe"]["output_hash"]
        if run("music.get", item=items["Shards", 36])["recipe"]["input"]["hash"] != hook:
            raise AssertionError("the sampler must be playing the first hook")
        for key in (("Tines", 28), ("Mouth", 12), ("Shards", 36)):
            item = items[key]
            take = run("music.get", item=item)
            preview = run("music.preview", item=item, preview=False, include_audio=False)
            digest = hashlib.sha256(Path(preview["path"]).read_bytes()).hexdigest()
            if take["recipe"]["output_hash"] != "sha256:" + digest:
                raise AssertionError(f"reopening changed {key}")
        mix = run("render.mix", name="glasshouse", format="wav", bit_depth=32, analyze="summary", **BOUNDS)
        shutil.copyfile(mix["path"], path.with_suffix(".wav"))
        print(mix["analysis"]["summary"])
        voices = export(run, path.parent / "Instruments", items)

    with temporary() as studio, session(engine, studio / "empty.json", create=True) as run:
        for name, file, digest, plugin, key in voices:
            ref = dict(voice_file=str(file), voice_hash=digest)
            if run("music.instrument", **ref)["plugin"] != plugin or strike(run, name, **ref) != key:
                raise AssertionError(f"{name} changed in the other studio")
        print(f"{len(voices)} playable voices in a fresh studio")


def build(engine: Path, path: Path):
    verify(engine, path, *make(engine, path))


if __name__ == "__main__":
    build_demo("glasshouse", build, __doc__)
