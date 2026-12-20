#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Play every example in the music code guides through a private MCP engine."""
import argparse
import base64
from contextlib import contextmanager
import hashlib
from pathlib import Path
import re
import tempfile

from mcp_stdio import Connection, mirrored, spawn
from processes import stop


# Each kind of example has its own Lua fence. The minimums are the current
# totals across all guides, so a dropped chapter or a broken fence fails here.
FENCES = {"score": ("```", 20), "gesture": ("~~~", 1),
          "material": ("~~~~", 4), "part": ("~~~~~", 1)}


def guides():
    """The first complete score supplies the audio fixture for later tests."""
    folder = Path(__file__).resolve().parents[2] / "skill/guides"
    core = folder / "music-code.md"
    collection = folder / "music-code-examples.md"
    tasks = sorted(set(folder.glob("music-code-*.md")) - {collection})
    assert core.is_file() and collection.is_file() and tasks, f"missing guides in {folder}"
    return [collection, core] + tasks


def examples(kind="score"):
    """(where, source) for every Lua example of one kind, collection first."""
    fence, minimum = FENCES[kind]
    pattern = re.compile(rf"^{re.escape(fence)}lua\n(.*?)^{re.escape(fence)}$",
                         flags=re.MULTILINE | re.DOTALL)
    found, counts = [], {}
    for guide in guides():
        text = guide.read_text(encoding="utf-8")
        for match in pattern.finditer(text):
            line = text.count("\n", 0, match.start()) + 1
            found.append((f"skill/guides/{guide.name}:{line}", match.group(1)))
            counts[guide.name] = counts.get(guide.name, 0) + 1
    assert len(found) >= minimum, (
        f"found {len(found)} {kind} examples ({fence}lua fences), expected at least "
        f"{minimum}; per guide: {counts or 'none'}")
    return found


@contextmanager
def example(where):
    """Name the example behind any failure inside the block."""
    try:
        yield
    except Exception as error:
        context = f"while running the music code example at {where}"
        if not hasattr(error, "add_note"):  # Python before 3.11
            raise AssertionError(context) from error
        error.add_note(context)
        raise


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("binary")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="music-mcp-") as folder:
        process = spawn([args.binary, "--mcp", "--workdir", folder])
        try:
            mcp = Connection(process, 40)
            mcp.initialize("music-client")

            def run(command, **params):
                return mcp.tool("exec", {"command": "music." + command, "args": params})

            def saved(item):
                return mirrored(mcp.tool("query", {"command": "music.get",
                                                    "args": {"item": item}}))

            # Keep this original 1.0 file independent of the current exporter.
            house = Path(__file__).resolve().parents[2] / "docs/demos/house-on-the-water"
            water = dict(voice_file=str(house / "water-piano.instrument"))
            keyboard = mirrored(run("check", include_source=True, **water))
            assert keyboard["instruments"] == ["Water Piano"] and keyboard["events"] == 0
            assert [c["name"] for c in keyboard["controls"]] == [
                "Hammer", "Splash", "Ripple", "Current", "Ring"]
            assert keyboard["instrument_keyboard"]["Water Piano"] == {
                "gain": .25, "voices": 8, "dynamics": "both", "articulation": 1}
            original = dict(source=(house / "water-piano.lua").read_text(encoding="utf-8"),
                            seed=1, length=32)
            for key in (38, 69, 80):
                strike = dict(key=key, velocity=.65, hold=.35)
                placed = run("preview", **water, **strike)
                assert 0 < mirrored(placed)["peak"] < 1
                assert mirrored(placed)["keyboard"] == keyboard["instrument_keyboard"]["Water Piano"]
                assert placed["content"][1]["data"] == run(
                    "preview", **original, **strike)["content"][1]["data"]

            # A hand can lean on an already struck key. Probe the voice and
            # the control under a consistent pressure before installing it.
            wind = """local color = .24 + lowpass(pressure, 9) * .63
instrument("Wind", sine(pitch)*color*adsr(.001,0,1,.2))"""
            light = dict(source=wind, key=67, velocity=.6, hold=.75)
            quiet = mirrored(run("preview", preview=False, **light))
            loud = mirrored(run("preview", preview=False, pressure=.8, **light))
            assert quiet["pressure"] == 0 and loud["pressure"] == .8
            assert loud["peak"] > 2 * quiet["peak"] > 0
            path = mirrored(run("trace", detail=True, connections=True, seconds=.4,
                                pressure=.8, **light))
            assert path["keyboard"]["pressure"] and path["pressure"] == .8
            force = next(row for row in path["stages"] if row["op"] == "pressure")
            assert force["value"] == .8 and not force["listen"]
            assert abs(path["peak"] - loud["peak"]) < 1e-8  # preview is float32
            for bad_key in (dict(source=wind), dict(water, key=50)):
                bad = mcp.tool("exec", {"command": "music.preview",
                                        "args": dict(bad_key, pressure=.2)}, refused=True)
                assert bad["structuredContent"]["code"] == "music.key"

            # Nobody Moves. The separate player needs no recording and responds to
            # steady pressure. The long gestures belong to the MIDI item.
            piece = house.parent / "nobody-moves"
            hush = dict(voice_file=str(piece / "hush.instrument"))
            voice = mirrored(run("check", **hush))
            hush_code = (piece / "hush.lua").read_text(encoding="utf-8")
            written = mirrored(run("check", source=hush_code))
            assert voice["instrument_keyboard"]["Hush"]["pressure"]
            assert voice["instrument_nodes"] == written["instrument_nodes"]
            played = dict(key=65, hold=.75, pressure=.8, preview=False)
            left = mirrored(run("preview", **hush, **played))
            right = mirrored(run("preview", source=hush_code, seed=617, **played))
            assert left["path"] == right["path"]
            curves = (piece / "pressure.lua").read_text(encoding="utf-8")
            hands = mirrored(run("check", source=curves, length=116))
            assert hands["report"]["Points"] == 3671 and hands["events"] == 7

            # Three cycles of the clap from A Show of Hands travel without a sample.
            horn = dict(voice_file=str(house.parent / "show-of-hands/ovation.instrument"))
            ovation = mirrored(run("check", **horn))
            assert ovation["instruments"] == ["Ovation"] and "input" not in ovation
            listen = dict(key=57, hold=.6, velocity=.8, **horn)
            mark = run("preview", word="mark", **listen)
            away = run("preview", word="away", **listen)
            assert all(.01 < mirrored(p)["peak"] < 1 for p in (mark, away))
            assert mark["content"][1]["data"] != away["content"][1]["data"]

            # Soften just the second hand. Every page uses the same strike.
            def hands(**kwargs):
                banks = []
                first = 1
                while True:
                    page = mirrored(run("trace", **kwargs, detail=True, first=first, bins=8))
                    banks.extend(s for s in page["stages"] if s["op"] == "harmonics")
                    if "next" not in page:
                        return banks
                    first = page["next"]

            opened = dict(listen, controls={"Palm": 1})
            banks = hands(**opened)
            assert [len(b["harmonics"]) for b in banks] == [34] * 3
            assert all(b["weight_list"] for b in banks)
            draw = dict(stage=banks[1]["id"], op="harmonics",
                        levels=[dict(harmonic=2, level=0), dict(harmonic=3, level=.011)])
            trial = run("preview", **opened, swap=draw)
            change = mirrored(trial)["stage_edit"]
            assert change["instruments"] == ["Ovation"] and change["events"] == 0
            applied = dict(opened, patch=change["patch"])
            assert trial["content"][1]["data"] == run("preview", **applied)["content"][1]["data"]
            fresh = hands(**applied)
            for old, new in zip(banks, fresh):
                assert (old["harmonics"] != new["harmonics"]) == (old is banks[1])
            assert fresh[1]["harmonics"][1]["level"] == 0
            assert abs(fresh[1]["harmonics"][2]["level"] - .011) < 1e-12
            stale = mcp.tool("exec", {"command": "music.preview",
                                      "args": dict(applied, swap=draw)}, refused=True)
            assert stale["structuredContent"]["code"] == "music.trace.stale"

            # Start in a named project so its media can be checked independently.
            path = str(Path(folder) / "score.json")
            mcp.tool("project_save", {"path": path})
            # Checking an ordinary score project never creates a library or a package.
            for command in ("collect", "bring"):
                plan = mirrored(run(command))
                assert plan["ready"] and plan["instruments"] == [], plan
                assert mirrored(run(command, dry_run=False, expect_hash=plan["plan_hash"]))["written"] == 0
                assert not Path(plan["folder"]).exists()
            starters = mirrored(mcp.tool("query", {"command": "music.examples",
                                                    "args": {}}))["examples"]
            assert len(starters) >= 4 and all(s["name"] and s["about"] for s in starters)
            scores = examples() + [(f"music.examples starter {s['name']!r}", s["source"])
                                   for s in starters]
            for index, (where, code) in enumerate(scores):
                with example(where):
                    check = mirrored(run("check", source=code, at=0))
                    assert check["events"] and check["active"][0]["line"] > 0, check
                    result = run("preview", source=code, preview=False)
                    meta = mirrored(result)
                    audio = result["content"][1]
                    assert audio["type"] == "audio" and audio["mimeType"] == "audio/wav"
                    data = base64.b64decode(audio["data"], validate=True)
                    assert data == Path(meta["path"]).read_bytes()
                    assert 0 < meta["peak"] < 1, meta
                    track = mirrored(mcp.tool("track_add", {"name": f"Part {index}"}))["track"]
                    item = mirrored(run("write", source=code, track=track))["item"]
                    info = saved(item)
                    assert info["recipe"]["source"] == code
                    assert not info["modified"] and info["kind"] == check["kind"], info
                    if info["kind"] == "audio":
                        assert info["recipe"]["output_hash"] == "sha256:" + hashlib.sha256(data).hexdigest()
                    else:
                        assert meta["reference_voice"]
                    if not index:
                        original = item
                        original_track = track
            # A fixed-width vowel band catches more harmonics on a low key.
            # The starter should stay playable below the written phrase.
            pane = next(s["source"] for s in starters if s["name"] == "Pane")
            for word in ("ping", "oh", "ah", "frost"):
                for key in (12, 24, 36, 48, 60, 84, 108):
                    hit = mirrored(run("preview", source=pane, key=key, word=word,
                                       velocity=1, preview=False, include_audio=False))
                    assert hit["word"] == word and .04 < hit["peak"] < .6, (word, key, hit)
            # The last two notes of Pane share one written word. Compare just
            # the upper one, then try the returned edit against this source.
            on_b = dict(source=pane, event=5, preview=False, include_audio=False)
            heard = mirrored(run("preview", word="ah", **on_b))
            edit = heard["word_edit"]
            assert edit["events"] == [4, 5], edit
            assert edit["patch"][0]["new"] == "[E4 B4]:q(ah)"
            written = mirrored(run("preview", patch=edit["patch"], **on_b))
            assert written["path"] == heard["path"] and written["solo"] == heard["solo"]
            assert "word_edit" not in written
            # A matched pair of editor examples. Keep the fingers and move
            # the pedal across the pause. The far player loses a chance to enter.
            question = next(s["source"] for s in starters if s["name"] == "Held question")
            echo = next(s["source"] for s in starters if s["name"] == "After the pedal")
            ask = mirrored(run("write", new_track=True, source=question,
                               controls={"Lift": .31}))["item"]
            def whistles():
                result = mirrored(run("check", source=echo, part=ask, outline=True))
                return [n["beat"] for n in result["outline"] if n["instrument"] == "Whistle"]

            early = whistles()
            reply = mirrored(run("write", new_track=True, source=echo, part=ask))["item"]

            def answers():
                rows = mirrored(mcp.tool("query", {"command": "music.list", "args": {"part": ask}}))
                assert rows["total"] == 1 and rows["scores"][0]["item"] == reply
                assert rows["scores"][0]["recipe_hash"] == saved(reply)["recipe_hash"]
                return rows["scores"][0]["part"]

            assert answers()["status"] == "current"
            mirrored(run("write", item=ask, controls={"Lift": .72}))
            assert early and min(early) < 2.88 and not whistles()
            changed = answers()
            assert changed["status"] == "changed" and changed["current_hash"] != changed["hash"]
            old_reply = saved(reply)
            refresh = dict(scores=[dict(item=reply, expect_hash=old_reply["recipe_hash"],
                                        expect_part_hash=changed["current_hash"])],
                           refresh_part=True)
            plan = mirrored(run("revise", **refresh))
            assert plan["ready"] and not plan["written"] and answers() == changed
            job = mirrored(run("revise", **refresh, job=True, dry_run=False))
            waited = mirrored(mcp.tool("exec", {"command": "job.wait",
                                                 "args": dict(job=job["job"], timeout_s=30)}))
            assert waited["status"] == "done" and waited["result"]["written"] == 1, waited
            assert answers()["status"] == "current" and answers()["hash"] == changed["current_hash"]
            mirrored(mcp.tool("exec", {"command": "history.undo", "args": {}}))
            assert saved(reply) == old_reply and answers() == changed

            # Opening or inserting a score copies text. Agent and editor can
            # agree on the exact revision even when another writer is active.
            rain = next(s for s in starters if s["name"] == "Rain glass")
            library = mirrored(run("library.save", name="Rain", source=rain["source"],
                                   seed=9, length=5, about="A little bell"))
            listing = mirrored(mcp.tool("query", {"command": "music.library.list",
                                                    "args": {"search": "rain"}}))
            entry = listing["entries"][0]
            assert entry["hash"] == library["hash"] and entry["has_functions"]
            prefix = mirrored(mcp.tool("query", {"command": "music.library.get",
                                                   "args": {"name": "Rain", "part": "functions"}}))
            assert "rainGlass" in prefix["source"] and "@example" not in prefix["source"]
            use = dict(library="Rain", library_hash=entry["hash"])
            heard = mirrored(run("preview", preview=False, **use))
            copy = mirrored(run("write", new_track=True, **use))
            recipe = saved(copy["item"])["recipe"]
            assert recipe["seed"] == 9 and recipe["length"] == 5
            assert recipe["source"] == rain["source"]
            digest = hashlib.sha256(Path(heard["path"]).read_bytes()).hexdigest()
            assert recipe["output_hash"] == "sha256:" + digest
            mirrored(run("library.save", name="Rain", item=original, expect_hash=entry["hash"]))
            stale = mcp.tool("exec", {"command": "music.write",
                                     "args": dict(new_track=True, **use)}, refused=True)
            assert stale["structuredContent"]["code"] == "music.library.changed"
            assert saved(copy["item"])["recipe"] == recipe
            # The same starter can turn the first performance into another
            # instrument, or use the timing of that performance for MIDI.
            probe = mirrored(run("check", input=original, source=(
                "report('Notes', pitches(0)) report('Hits', hits(.5, .1))")))
            assert probe["kind"] == "analysis" and not probe["renderable"]
            assert probe["report"]["Notes"] and probe["report"]["Hits"]
            for where, code in examples("material"):
                with example(where):
                    grain = mirrored(run("preview", source=code, input=original, preview=False))
                    assert 0 < grain["peak"] < 1, grain
            for name in ("Turning tape", "Follow the hits", "Afterimage", "Pocket kit", "Pollen", "Lintel"):
                score = next(s["source"] for s in starters if s["name"] == name)
                params = dict(input=original, source=score)
                check = mirrored(run("check", **params))
                assert check["input"]["frames"] == 96000 and check["events"], check
                made = mirrored(run("write", new_track=True, **params))
                take = saved(made["item"])
                assert take["recipe"]["input"]["hash"] == saved(original)["recipe"]["output_hash"]
                if name == "Turning tape":
                    live = mirrored(run("instrument", item=made["item"]))
                    assert live["requires_material"] and "AudioFile" in live["source"]
                elif name == "Pocket kit":
                    keys = check["instrument_keys"][name]
                    assert keys == list(range(36, 44))
                    live = mirrored(run("instrument", item=made["item"]))
                    assert live["mapped_keys"] == keys and live["requires_material"]
                    pad = run("preview", item=made["item"], key=36, hold=.02, velocity=.8)
                    assert pad["content"][1]["type"] == "audio" and mirrored(pad)["peak"] > 0
                    # One file is enough to strike a pad or write another phrase.
                    voice_file = Path(folder).resolve() / "pocket.instrument"
                    packed = mirrored(run("instrument", item=made["item"], target="file",
                                          path=str(voice_file)))
                    assert packed["voice_hash"] == "sha256:" + hashlib.sha256(voice_file.read_bytes()).hexdigest()
                    guard = dict(voice_file=str(voice_file), voice_hash=packed["voice_hash"])
                    opened = mirrored(run("check", include_source=True, **guard))
                    assert opened["events"] == 0 and opened["instrument_keys"][name] == keys
                    assert mirrored(run("instrument", **guard))["plugin"] == live["plugin"]
                    struck = run("preview", key=36, hold=.02, velocity=.8, **guard)
                    assert struck["content"][1]["data"] == pad["content"][1]["data"]
                    draft = opened["source"] + "\nplay(voice, 1, 36, .25)"
                    reply = mirrored(run("write", new_track=True, source=draft, **guard))
                    voice_file.unlink()
                    after = saved(reply["item"])["recipe"]
                    assert after["source"] == draft
                    assert mirrored(run("check", item=reply["item"]))["input"]["hash"] == after["input"]["hash"]
                elif name == "Lintel":
                    live = mirrored(run("instrument", item=made["item"]))
                    assert live["requires_material"] and "resonate(" in live["source"]
                    sounding = mirrored(run("trace", item=made["item"], event=1, seconds=.075))
                    modes = [s for s in sounding["stages"] if s["op"] == "resonate"]
                    assert len(modes) == 3 and all(s["bypass"] for s in modes)
                    inputs = modes[0]["inputs"]
                    assert [i["name"] for i in inputs] == ["excitation", "frequency", "ring", "strike"]
                    assert inputs[3]["at_start"] and abs(inputs[3]["value"] - .78 * .54) < 1e-6
                    portable = Path(folder) / "lintel.instrument"
                    exported = mirrored(run("instrument", item=made["item"], target="file", path=str(portable)))
                    assert exported["includes_recording"]
                    preview = run("preview", item=made["item"], key=57, hold=.21)
                    again = run("preview", voice_file=str(portable), key=57, hold=.21)
                    assert preview["content"][1]["data"] == again["content"][1]["data"]
                    portable.unlink()
                elif name == "Pollen":
                    parts = mirrored(run("check", item=made["item"], outline=True))
                    assert parts["events"] == 68
                    assert any(e["offset"] > 0 for e in parts["outline"])
                    assert mirrored(run("instrument", item=made["item"]))["live_offset"] == 0
                elif name == "Afterimage":
                    assert made["kind"] == "audio" and check["report"]["Overtones"]
                    live = mirrored(run("instrument", item=made["item"]))
                    assert "AudioFile" not in live["source"]
                else:
                    assert made["kind"] == "midi" and check["input"]["hits"]
            # A mix audition is the proposed take on its channel. Drawing
            # automation uses the same audition path, with no file in media.
            target = mirrored(mcp.tool("exec", {"command": "env.add",
                "args": {"track": original_track, "param": "volume",
                         "points": [{"beat": 0, "value": -2}]}}))["env"]
            mix = run("preview", item=original, mix=True, preview=False)
            assert mirrored(mix)["mix"] and mix["content"][1]["type"] == "audio"
            gestures = mirrored(mcp.tool("query", {"command": "music.examples",
                                                    "args": {}}))["gestures"]
            assert len(gestures) >= 3
            for where, code in examples("gesture") + [
                    (f"music.examples gesture {g.get('name', i)!r}", g["source"])
                    for i, g in enumerate(gestures)]:
                with example(where):
                    draft = dict(env=target, input=original, source=code)
                    curve = mirrored(run("check", at=2, outline=True, **draft))
                    assert curve["kind"] == "automation" and curve["at"]["line"] > 0, curve
                    assert len(curve["lane"]["profile"]) == 257 and "blocked" not in curve, curve
                    assert curve["points"][0]["beat"] == 0 and curve["points"][-1]["beat"] == 4, curve
                    heard = run("preview", preview=False, **draft)
                    assert mirrored(heard)["mix"] and heard["content"][1]["type"] == "audio"
            drawing = mirrored(run("automate", **draft))["automation_item"]
            drawn = {"automation_item": drawing}
            applied = mirrored(mcp.tool("query", {"command": "music.get", "args": drawn}))
            assert not applied["modified"] and applied["recipe"]["source"] == draft["source"]
            rewritten = mirrored(run("automate", **drawn, seed=42))
            assert rewritten["automation_item"] == drawing
            # The compact preview is also an audio content block. A recipe
            # lookup is inert and cannot be used to request arbitrary files.
            result = run("preview", item=original)
            assert result["content"][1]["mimeType"] == "audio/mpeg"
            silent = run("preview", item=original, include_audio=False)
            assert len(silent["content"]) == 1
            mcp.tool("project_save", {})
            mcp.tool("project_open", {"path": path})
            assert saved(original)["recipe"]["source"] == examples()[0][1]
            reopened = mirrored(mcp.tool("query", {"command": "music.get", "args": drawn}))
            assert reopened["recipe"]["seed"] == 42
            mirrored(run("detach", **drawn))
            bad = mcp.tool("exec", {"command": "music.write",
                                   "args": {"item": original, "source": "while true do end"}},
                           refused=True)
            assert bad["structuredContent"]["code"] == "music.limit"
            assert saved(original)["recipe"]["source"] == examples()[0][1]
            # Listen before the filter on the actual note. An ordinary
            # control can be read but must never start a player.
            bell = {"source": "play(lowpass(saw(pitch),500),0,69,1)", "event": 1}
            path_info = mirrored(run("trace", **bell, bins=12, seconds=.02))
            pitch, saw, filtered = path_info["stages"]
            assert pitch["value"] == 440 and not pitch["listen"]
            assert saw["listen"] and len(saw["bins"]) == 12 and filtered["bypass"]
            close = mirrored(run("trace", **bell, bins=48, seconds=.02, window_seconds=.001))
            assert close["peak"] == path_info["peak"]
            assert close["window"] == {"first_frame": 936, "frames": 48}
            for wide, stage in zip(path_info["stages"], close["stages"]):
                assert stage["id"] == wide["id"]
                assert stage["bins"][24][2] == wide["value"]
            graph = mirrored(run("trace", **bell, connections=True))
            wire = next(row for row in graph["stages"] if row["id"] == saw["id"])["feeds"][0]
            reached = mirrored(run("trace", **bell, first=wire["step"], limit=1, detail=True))
            assert reached["stages"][0]["id"] == filtered["id"] == wire["id"]
            inside = run("preview", **bell, tap=saw["id"], preview=False)
            assert inside["content"][1]["mimeType"] == "audio/wav"
            raw = mirrored(run("preview", **bell, without=filtered["id"], preview=False))
            edit = mirrored(run("preview", source="play(saw(pitch),0,69,1)", event=1,
                                preview=False))
            assert raw["path"] == edit["path"] and not raw["dc_removed"]
            assert filtered["alternatives"] == ["highpass"]
            assert "triangle" in saw["alternatives"] and "alternatives" not in pitch
            trial = mirrored(run("preview", **bell, preview=False,
                                 swap={"stage": saw["id"], "op": "triangle"}))
            change = trial["stage_edit"]
            assert change["events"] == 1 and change["instruments"] == []
            same = mirrored(run("preview", **bell, preview=False, patch=change["patch"]))
            assert trial["path"] == same["path"] and "stage_edit" not in same
            assert trial["path"] != mirrored(inside)["path"]
            refused = mcp.tool("exec", {"command": "music.preview",
                                        "args": dict(bell, tap=pitch["id"])}, refused=True)
            assert refused["structuredContent"]["code"] == "music.trace.control"
            # A struck string has a pitch even with no oscillator driving it.
            wire = dict(source="instrument('Wire',resonate(0,pitch,1,velocity)*oneshot(.5))", key=60)
            struck = mirrored(run("trace", **wire))["stages"]
            mode = next(x for x in struck if x["op"] == "resonate")
            assert mode["listen"] and not mode["bypass"]
            assert mirrored(run("preview", **wire, tap=mode["id"], preview=False))["peak"] > 0
            # Try a tiny change against the exact source seen in the trace.
            assert path_info["lines"]["1"] == bell["source"]
            item = mirrored(run("write", new_track=True, source=bell["source"]))["item"]
            before = saved(item)
            path_info = mirrored(run("trace", item=item, event=1))
            draft = dict(item=item, expect_hash=path_info["recipe_hash"],
                         patch=[dict(old="500", new="880", line=filtered["line"])])
            checked = mirrored(run("check", include_source=True, **draft))
            assert checked["source"] == bell["source"].replace("500", "880")
            changed = run("preview", **draft)
            assert changed["content"][1]["mimeType"] == "audio/mpeg"
            assert saved(item) == before
            mirrored(run("write", **draft))
            assert saved(item)["recipe"]["source"] == checked["source"]
            refused = mcp.tool("exec", {"command": "music.write", "args": draft}, refused=True)
            assert refused["structuredContent"]["code"] == "music.stale"

            # The player changes an attack and plays a pickup. Vary the
            # accompaniment around them, first through the reference voice.
            text = ("local v=control('Touch',80,1,127)\n"
                    "note(0,48,1,v) note(2,52,1,v)")
            part = mirrored(run("write", new_track=True, source=text))["item"]
            before = saved(part)
            # Listen on the item's channel. This track has no instrument
            # yet, so the result should arrive as a silent WAV.
            trial = mcp.tool("exec", {"command": "midi.preview", "args": {
                "item": part, "notes": [1], "preview": False, "tail_seconds": 0}})
            heard = mirrored(trial)
            assert heard["start_beat"] == 2 and heard["notes"] == 1 and not heard["changed"]
            assert heard["peak"] < 1e-6 and heard["frames"] > 0, heard
            assert trial["content"][1]["mimeType"] == "audio/wav"
            assert base64.b64decode(trial["content"][1]["data"]) == Path(heard["path"]).read_bytes()
            middle = mirrored(mcp.tool("exec", {"command": "midi.preview", "args": {
                "item": part, "notes": [1], "preview": False, "from": 2.25, "to": 2.5}}))
            assert middle["start_beat"] == 2.25 and middle["frames"] * 4 == heard["frames"], middle
            assert saved(part) == before
            mcp.tool("exec", {"command": "midi.edit", "args": {
                "item": part, "ops": [
                    {"op": "velocity", "notes": [0], "velocity": 115},
                    {"op": "add", "pitch": 65, "start": 3.75, "length": 0.25},
                ]}})
            player = saved(part)
            assert player["modified"] and player["can_keep_edits"]
            assert player["midi_hash"] != before["midi_hash"]
            assert player["recipe_hash"] == before["recipe_hash"]
            revision = dict(item=part, controls={"Touch": 65}, edits="keep",
                            expect_hash=player["recipe_hash"], expect_midi_hash=player["midi_hash"])
            heard = mirrored(run("check", outline=True, **revision))
            assert [n.get("by_hand", False) for n in heard["outline"]] == [True, False, True]
            assert [round(n["velocity"] * 127) for n in heard["outline"][:2]] == [115, 65]
            assert [n["note_index"] for n in heard["outline"]] == [0, 1, 2]
            assert heard["edits"]["period"] == 4
            ref = mirrored(run("preview", preview=False, **revision))
            assert ref["reference_voice"] and ref["edits"] == heard["edits"]
            assert saved(part) == player
            made = mirrored(run("write", **revision))
            assert made["edits"] == heard["edits"]
            assert saved(part)["modified"] and saved(part)["take"] != player["take"]
            assert mirrored(run("check", item=part, edits="keep"))["edits"]["unchanged"]

            # An independent performance and a recording drive the same voice.
            mcp.tool("exec", {"command": "midi.edit", "args": {
                "item": part, "ops": [{"op": "cc.set", "number": 64, "points": [
                    {"beat": .2, "value": 127}, {"beat": 1.85, "value": 0}]}]}})
            answer = next(s["source"] for s in starters if s["name"] == "After the pedal")
            performance = mirrored(run("check", part=part, source=answer, outline=True))
            assert performance["part"]["notes"] == 3 and performance["part"]["controls"] == 2
            assert performance["outline"][0]["length"] == 1.85
            for where, code in examples("part"):
                with example(where):
                    settings = dict(part=part, input=original, source=code,
                                    expect_part_hash=performance["part"]["hash"])
                    read = mirrored(run("check", **settings))
                    assert read["report"]["First pedal or controller"]["number"] == 64, read
                    played = mirrored(run("preview", preview=False, **settings))
                    assert 0 < played["peak"] < 1 and played["part"] == read["part"], played
                    response = mirrored(run("write", new_track=True, **settings))
                    assert saved(response["item"])["part"] == read["part"]
                    entry = mirrored(run("library.save", name="Bellows", item=response["item"]))
                    assert entry["material"] and entry["uses_part"] and "part" not in entry

            # One column of the performance at a time. A new pedal would
            # change the reply. Give only the pedal back to the score.
            proposed = dict(item=part, edits="keep", source=text + (
                "\npedal(0,3) cc('expression', {{0,20},{2,108,'lin'}})"))
            kept = mirrored(run("check", outline=True, **proposed))
            lanes = {v["id"]: v for v in kept["midi_lanes"]}
            assert lanes["ch1:cc64"]["owner"] == "played"
            assert lanes["ch1:cc64"]["code_changed"]
            assert lanes["ch1:cc11"]["owner"] == "code"
            assert kept["outline"][0]["ring"] == 1.85
            assert kept["midi_controls"] == len(kept["midi_outline"]) == 35
            assert [v["beat"] for v in kept["midi_outline"] if v["number"] == 64] == [.2, 1.85]
            proposed["code_lanes"] = ["ch1:cc64"]
            renewed = mirrored(run("check", outline=True, **proposed))
            assert renewed["outline"][0]["ring"] == 3
            assert renewed["outline"][0]["by_hand"]
            assert all(lane["owner"] == "code" for lane in renewed["midi_lanes"])
            heard = mirrored(run("preview", preview=False, include_audio=False, **proposed))
            assert heard["reference_controllers"] == ["sustain"]
            assert heard["midi_lanes"] == renewed["midi_lanes"]
            wrote = mirrored(run("write", **proposed))
            assert wrote["midi_lanes"] == heard["midi_lanes"]
            copied = mirrored(run("check", part=part, outline=True, source=(
                "local p=part_pedals() assert(#p==1 and p[1].duration==3 and p[1].lifted) "
                "note(part()) midi_control(part_controls())")))
            assert copied["midi_outline"] == renewed["midi_outline"]

            # One keyboard voice, fourteen different syllables. The key on
            # its own has no performer's turns, even with the same source.
            mcp.tool("exec", {"command": "tempo.set", "args": {"points": [{"beat": 0, "bpm": 125}]}})
            lead = house.parent / "glasshouse/mouth.lua"
            singer = dict(source=lead.read_text(encoding="utf-8"), length=16, seed=2709)
            hook = mirrored(run("check", outline=True, **singer))
            assert hook["turns"] == {"events": 14, "clamped": 0}
            assert hook["instruments"] == ["Mouth"]
            turns = hook["outline"][0]["turn"]
            assert turns["Scoop"] == {"base": -1, "amount": -1, "value": -2, "clamped": False}
            assert abs(turns["Word"]["value"] - .68*.48) < 1e-9
            assert {e["turn"]["Vowel"]["value"] for e in hook["outline"]} == {0, 1, 2, 3}
            strike = mirrored(run("trace", event=1, detail=True, limit=64, **singer))
            assert strike["solo"] == hook["outline"][0]
            assert {s["label"]: s["turn"] for s in strike["stages"] if "turn" in s} == turns
            key = mirrored(run("trace", key=73, detail=True, limit=64, **singer))
            assert not any("turn" in s for s in key["stages"])
            result = mirrored(run("preview", preview=False, include_audio=False, **singer))
            assert result["turns"] == hook["turns"] and 0.05 < result["peak"] < 1

            # The two players trade the same notes at different speeds. Both
            # the reveal and the stolen phrase come from the written bars.
            demo = Path(__file__).resolve().parents[2] / "docs/demos/stolen-eighth.lua"
            for command, params in [("timesig.set", {"bar": 1, "meter": "7/8"}),
                                    ("tempo.set", {"points": [{"beat": 0, "bpm": 126}]})]:
                mcp.tool("exec", {"command": command, "args": params})
            song = dict(source=demo.read_text(encoding="utf-8"), length=56)
            study = mirrored(run("check", outline=True, **song))
            assert study["instruments"] == ["Ferry", "Magpie"] and study["events"] == 92
            take = mirrored(run("preview", preview=False, include_audio=False, **song))
            assert 0.2 < take["peak"] < 1, take
            mcp.close()
        finally:
            stop(process, timeout=5, graceful=False)


if __name__ == "__main__":
    main()
