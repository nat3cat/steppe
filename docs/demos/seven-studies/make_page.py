# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Supple Audio

"""Build the eight sessions and their offline listening page with Steppe."""

from __future__ import annotations

import argparse
import base64
import io
import itertools
import json
import math
import struct
import subprocess
import sys
import zipfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
DEMOS = HERE.parent
sys.dont_write_bytecode = True
sys.path.insert(0, str(DEMOS))
from music_session import session, temporary

RATE = 48000


def build_sessions(engine, folder, studies):
    # Each demo supplies the same two-argument command and reopens its own song.
    for study in studies:
        slug = study["slug"]
        script = DEMOS / slug / "make_session.py"
        if slug == "skater":
            script = DEMOS / "house-on-the-water/make_skater.py"
        print(f"Building {study['name']}", flush=True)
        subprocess.run([sys.executable, "-IBu", script, engine, folder / slug], check=True)


def pack(band, title):
    """A complete live MIDI session, including just its collected players."""
    song = band.name + ".json"
    players = {}
    data = io.BytesIO()
    with zipfile.ZipFile(data, "w", compression=zipfile.ZIP_DEFLATED) as archive:

        def put(name, content):
            dest = zipfile.ZipInfo(f"{title}/{name}")
            archive.writestr(dest, content, compress_type=zipfile.ZIP_DEFLATED)

        put("LICENSE", (DEMOS.parents[1] / "LICENSE").read_bytes())
        put(song, (band / song).read_bytes())
        put("Play first.txt", (HERE / (band.name + ".txt")).read_bytes())
        for file in sorted((band / "media/instruments").glob("*.instrument")):
            raw = file.read_bytes()
            name = json.loads(raw)["instrument"]
            if name in players:
                raise ValueError(f"Duplicate player {name}")
            players[name] = raw
            put(file.relative_to(band).as_posix(), raw)
    return players, data.getvalue()


def clock(project):
    """The cues and pressure curves follow the same tempo ramps as the song."""
    points = sorted(project["tempo"]["points"].values(), key=lambda p: p["beat"])

    def seconds(beat):
        time = 0.0
        for i, point in enumerate(points):
            start, bpm = point["beat"], point["bpm"]
            if beat <= start:
                break
            slope = 0.0
            length = beat - start
            if i + 1 < len(points):
                nxt = points[i + 1]
                span = nxt["beat"] - start
                length = min(span, length)
                if point.get("ramp"):
                    slope = (nxt["bpm"] - bpm) / span
            time += 60 * (math.log1p(slope * length / bpm) / slope if slope else length / bpm)
        # Fractional frame boundaries cause interpolation on later turns of a loop.
        return round(time * RATE) / RATE

    return seconds


def pressure(study, project, seconds):
    seq = project["sources"]["midi"]["mi_1"]["sequence"]
    hands = [n[3] for n in seq["notes"]]
    if hands != [50, 57, 62, 64, 65, 69, 72]:
        raise ValueError("Check the seven keys in Nobody Moves")
    study["pitches"] = ["D3", "A3", "D4", "E4", "F4", "A4", "C5"]
    study["controls"] = [
        [
            [seconds(tick / seq["ppq"]), value]
            for tick, kind, _, pitch, value in seq["controls"]
            if kind == "poly" and pitch == key
        ]
        for key in hands
    ]


def samples(path):
    """Read the data chunk from Steppe's stereo float mixes. Ignore metadata."""
    data = path.read_bytes()
    start = 12
    stereo = False
    while start + 8 <= len(data):
        chunk, length = struct.unpack_from("<4sI", data, start)
        start += 8
        if start + length > len(data):
            break
        if chunk == b"fmt ":
            stereo = struct.unpack_from("<HHIIHH", data, start) == (
                3,
                2,
                RATE,
                RATE * 8,
                8,
                32,
            )
        if chunk == b"data" and stereo and length > 0 and length % 8 == 0:
            return memoryview(data)[start : start + length].cast("f")
        start += length + length % 2
    raise ValueError(f"Expected a 48 kHz stereo float WAV from Steppe at {path}")


def encode(engine, wav, title):
    # Reuse Steppe's gapless MP3 encoder. Print a float copy in the same pass
    # to check for even a single changed frame before putting the pair on a loop.
    audio = samples(wav)
    frames = len(audio) // 2
    with (
        temporary() as scratch,
        session(engine, scratch / "player.json", create=True) as run,
    ):
        run("project.set", console9=False)
        run("tempo.set", points=[{"beat": 0, "bpm": 120}])
        track = run("track.add", name=wav.stem)["track"]
        item = run("item.add", track=track, position=0, audio_file=str(wav))["item"]
        run("item.set", item=item, fade_in=0, fade_out=0)
        result = run(
            "render.mix",
            bounds="custom",
            start_beat=0,
            end_beat=2 * frames / RATE,
            tail_s=0,
            outputs=[
                {"format": "wav", "bit_depth": 32},
                {"format": "mp3", "mp3": {"mode": "vbr", "vbr_quality": 0}},
            ],
        )
        pcm = samples(Path(result["path"]))
        if result.get("warnings") or pcm.cast("B") != audio.cast("B"):
            raise ValueError(f"The listening copy changed the mix of {wav.name}")
        mp3 = Path(result["secondary_path"]).read_bytes()
    bins = 780
    wave = []
    for i in range(bins):
        block = audio[2 * (i * frames // bins) : 2 * ((i + 1) * frames // bins)]
        wave.append(round(255 * max(max(block), -min(block))))
    return {
        "title": title,
        "duration": frames / RATE,
        "mp3": encoded(mp3),
        "wave": wave,
    }


def encoded(raw):
    return base64.b64encode(raw).decode("ascii")


def listen(engine, folder, studies):
    players, archive = pack(folder / "after-hours", "After Hours")
    for study in studies:
        name, slug = study["name"], study["slug"]
        print(f"Preparing {name}", flush=True)
        home = folder / slug
        project = json.loads((home / f"{slug}.json").read_bytes())
        seconds = clock(project)
        if study["key"] == "hush":
            pressure(study, project, seconds)
            solo, song = pack(home, name)
            if solo != {"Hush": players["Hush"]}:
                raise ValueError("The band borrowed a different Hush")
            study["session"] = encoded(song)
        clip = archive if slug == "after-hours" else players.pop(study["info"])
        study["file"] = encoded(clip)
        versions = [
            encode(engine, home / f"{stem}.wav", label) for stem, label in study.pop("songs")
        ]
        study["versions"] = versions
        duration = study["duration"] = versions[0]["duration"]
        if any(v["duration"] != duration for v in versions):
            raise ValueError(f"The two performances of {name} must have the same length")
        spots = study["spots"] = [
            [seconds(int(t[1:])) if isinstance(t, str) else t, label] for t, label in study["spots"]
        ]
        if (
            spots[0][0] != 0
            or spots[-1][0] >= duration
            or any(a[0] >= b[0] for a, b in itertools.pairwise(spots))
        ):
            raise ValueError(f"Check the listening marks on {name}")
        # The tempo map counts quarter notes.
        top, bottom = map(int, study["mark"].split("/"))
        if min(top, bottom) <= 0:
            raise ValueError(f"Invalid meter for {name}")
        width = 4 * top / bottom
        bars = study["bars"] = []
        for beat in itertools.count(0, width):
            when = seconds(beat)
            if when >= duration:
                break
            bars.append(when)
    if players:
        raise ValueError(f"Unused instruments in After Hours: {list(players)}")
    template = (HERE / "player.html.in").read_text(encoding="utf-8")
    if template.count("__AUDIO__") != 1:
        raise ValueError("The player template needs one __AUDIO__ slot")
    body = json.dumps(studies, ensure_ascii=False, separators=(",", ":")).replace("<", "\\u003c")
    (folder / "Seven studies.html").write_text(
        template.replace("__AUDIO__", body), encoding="utf-8"
    )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("engine", type=Path, help="path to the headless engine")
    parser.add_argument(
        "output", type=Path, help="new folder to hold the page and all eight sessions"
    )
    args = parser.parse_args()
    engine = args.engine.resolve(strict=True)
    target = args.output.resolve()
    if target.exists():
        parser.error(f"Choose a new folder, {target} already exists")
    target.parent.mkdir(parents=True, exist_ok=True)
    studies = json.loads((HERE / "studies.json").read_bytes())
    with temporary(target.parent) as folder:
        build_sessions(engine, folder, studies)
        listen(engine, folder, studies)
        if target.exists():
            parser.error(f"Choose a new folder, {target} already exists")
        folder.rename(target)
    print(target / "Seven studies.html")


if __name__ == "__main__":
    main()
