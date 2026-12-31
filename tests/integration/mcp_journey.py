#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""An agent makes a song over MCP, and what is checked is what is heard.

A 20-bar lead sheet in A minor, C major, F# minor and A minor is written once. Twelve clips in
three scenes say how they follow it. The scenes are launched on the dummy backend, captured and
committed; then laid out as a song, modulated, changed, saved and reopened. The checks read notes
as they sound, the bass's pitch and the keys' pitch classes in renders, levels, and whether two
ways to the same music render the same samples. Each command's own rules are tested in
host/engine/tests; this follows one path through all of them with the real plug-ins.

Nothing is decided by a clock: the live part polls the transport, and a limit only ends a hang.

  mcp_journey.py <engine> <stock plug-in folder> <test-fixtures.clap>
"""
from array import array
import hashlib
import math
from pathlib import Path
import re
import sys
import tempfile
import time

from mcp_stdio import session

STOCK = "com.suppleaudio."
FIXTURE = STOCK + "test."
HANG = 600.0  # seconds; below the test's own limit
BEAT = 60.0 / 160  # seconds

# Four bars each: Verse, Hook, Hook over other chords (Bb and Fm are borrowed), Bridge, and the
# Verse over an E7 it was not written with.
LEAD_SHEET = """1: key A minor {Am}:w
2: {F}:w
3: {G}:w
4: {Am}:w
5: key C major {C}:w
6: {Am}:w
7: {F}:w
8: {G}:w
9: {C}:w
10: {Em}:w
11: {Bb}:w
12: {Fm}:h {G}:h
13: key F# minor {F#m}:w
14: {D}:w
15: {A}:w
16: {E}:w
17: key A minor {Am}:w
18: {F}:w
19: {E7}:w
20: {Am}:w
"""
SONG = ("Verse", "Hook", "Hook", "Bridge", "Verse")

NAMES = ("C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B")
QUALITY = {"": (0, 4, 7), "m": (0, 3, 7), "7": (0, 4, 7, 10)}


def pitch_class(name):
    return (NAMES.index(name[0]) + name.count("#") - name[1:].count("b")) % 12


def chord(symbol):
    """The root's pitch class and all of the chord's."""
    name, quality = re.fullmatch(r"([A-G][#b]?)(m|7|)", symbol).groups()
    root = pitch_class(name)
    return root, {(root + step) % 12 for step in QUALITY[quality]}


def chords(sheet):
    """Beat -> chord symbol of a lead sheet in 4/4."""
    found = {}
    for line in sheet.splitlines():
        beat = (int(line.split(":")[0]) - 1) * 4
        for symbol, length in re.findall(r"\{([^}]*)\}:([wh])", line):
            found[beat] = symbol
            beat += 4 if length == "w" else 2
    return found


# --- the parts --------------------------------------------------------------------------------

def part(voice, bars):
    lines = [f"{number}: {bar}" for number, bar in enumerate(bars, 1)]
    return "\n".join(["notation 1", "meter 4/4", f"voice {voice}", *lines]) + "\n"


def drums(kick, snare, hat):
    return part("drums ch 10 grid s", [f"kick  {kick}\n1: snare {snare}\n1: hat   {hat}"]) + "2-4 = 1\n"


def bass(*roots):
    return part("bass ch 1 vel 100", [f"{r}:e {r}:e r:e {r}:e {r}:e r:e {r}:e {r}:e" for r in roots])


def keys(*symbols):
    return part("keys ch 1 vel 80 octave 4", ["{%s}:w" % symbol for symbol in symbols])


VERSE_LEAD = part("lead ch 1 vel 90 octave 5",
                  ["E5:q C5:q D5:q E5:q", "F5:q A5:q C6:q A5:q", "D5:q B4:q G4:q B4:q", "A4:h r:h"])
HOOK_LEAD = part("lead ch 1 vel 90 octave 5",
                 ["G5:q E5:q C5:q E5:q", "A5:q E5:q C5:q E5:q", "C6:q A5:q F5:q A5:q", "G5:h D5:h"])
# Scene -> the bar it is written against, then a clip for each track and how it follows. The
# Bridge's lead is the Verse's, in the wrong key on purpose and told to stay as it is.
SCENES = {
    "Verse": (1, {"Drums": (drums("x...x...x...x...", "....x.......x...", "x.x.x.x.x.x.x.x."), "none"),
                  "Bass": (bass("A1", "F1", "G1", "A1"), "chords"),
                  "Keys": (keys("Am", "F", "G", "Am"), "chords"),
                  "Lead": (VERSE_LEAD, "key")}),
    "Hook": (5, {"Drums": (drums("x..xx...x..xx...", "....x.......x..x", "xxxxxxxxxxxxxxxx"), "none"),
                 "Bass": (bass("C2", "A1", "F1", "G1"), "chords"),
                 "Keys": (keys("C", "Am", "F", "G"), "chords"),
                 "Lead": (HOOK_LEAD, "key")}),
    "Bridge": (13, {"Drums": (drums("x.......x.......", "........x.......", "..x...x...x...x."), "none"),
                    "Bass": (bass("F#1", "D1", "A1", "E1"), "chords"),
                    "Keys": (keys("F#m", "D", "A", "E"), "chords"),
                    "Lead": (VERSE_LEAD, "none")}),
}
# One plain oscillator at an even level: the checks read pitch and level back from the audio.
PLAIN = {"halo": 0, "sub": 0, "ensemble": 0, "space": 0, "vibrato": 0, "sustain": 100, "depth": 0}
TRACKS = {  # track -> its plug-in, patch and level
    "Drums": ("cairn", {}, -8),
    "Bass": ("sundog", {**PLAIN, "core": "saw", "cutoff": "350 Hz", "attack": "5 ms", "release": "120 ms"}, 0),
    "Keys": ("sundog", {**PLAIN, "core": "saw", "cutoff": "900 Hz", "attack": "20 ms", "release": "300 ms"}, -5),
    "Lead": ("sundog", {**PLAIN, "core": "pulse", "cutoff": "2.5 kHz", "attack": "5 ms", "release": "150 ms"}, -6),
}


# --- listening --------------------------------------------------------------------------------

class Audio:
    """A rendered 32-bit float WAV."""

    def __init__(self, path):
        data = Path(path).read_bytes()
        assert data[:4] == b"RIFF" and data[8:16] == b"WAVEfmt " and data[20] == 3, "32-bit float"
        self.channels, self.rate = data[22], int.from_bytes(data[24:28], "little")
        start = data.index(b"data", 36) + 8
        size = int.from_bytes(data[start - 4:start], "little")
        self.values = array("f", data[start:start + size])
        if sys.byteorder == "big":
            self.values.byteswap()

    def beats(self, start, end):
        first, last = (round(beat * BEAT * self.rate) * self.channels for beat in (start, end))
        assert first < last <= len(self.values), (start, end, len(self.values))
        return self.values[first:last]

    def level(self, start, end):
        """dB."""
        values = self.beats(start, end)
        return 10 * math.log10(sum(v * v for v in values) / len(values) + 1e-18)

    def pitch_classes(self, start, end):
        """The three strongest, from a Goertzel filter on each semitone from A3 to B5."""
        mono = self.beats(start, end)[::self.channels]
        low = [sum(mono[i:i + 8]) for i in range(0, len(mono) - 7, 8)]
        window = [v * math.sin(math.pi * i / len(low)) ** 2 for i, v in enumerate(low)]
        energy = [0.0] * 12
        for note in range(57, 84):
            turn = 2 * math.cos(2 * math.pi * 440 * 2 ** ((note - 69) / 12) * 8 / self.rate)
            a = b = 0.0
            for value in window:
                a, b = value + turn * a - b, a
            energy[note % 12] += a * a + b * b - turn * a * b
        return set(sorted(range(12), key=lambda p: -energy[p])[:3])


def difference(a, b, spans):
    """The largest difference between two renders inside spans of beats."""
    return max(abs(x - y) for span in spans for x, y in zip(a.beats(*span), b.beats(*span)))


class Song:
    """The project under way: its connection and the ids the commands answered."""

    def __init__(self, mcp):
        self.mcp, self.do = mcp, mcp.exec
        self.track, self.fx, self.scene, self.clip = {}, {}, {}, {}
        self.chords = chords(LEAD_SHEET)

    def described(self):
        return self.do("session.describe")["text"]

    def undo_to(self, text):
        for _ in range(20):
            if self.described() == text:
                return
            self.do("history.undo")
        raise AssertionError("undo never reached the earlier session")

    def mix(self, bars):
        path = self.do("render.mix", {"start_beat": 0, "end_beat": 4 * bars})["path"]
        return hashlib.sha256(Path(path).read_bytes()).hexdigest()

    def stems(self, end, *names):
        files = self.do("render.stems", {"tracks": [self.track[n] for n in names], "start_beat": 0,
                                         "end_beat": end, "bounds": "custom"})["files"]
        assert len(files) == len(names), files
        return {name: Audio(next(f["path"] for f in files if f["path"].endswith(f"-{name}.wav")))
                for name in names}

    def written(self, item):
        return [(n["start"], n["pitch"]) for n in self.do("midi.notes", {"item": item})["notes"]]

    def sounding(self, item, start):
        """(beat of the song, pitch class) of an item that starts at beat `start`, as it plays."""
        notes = self.do("midi.notes", {"item": item, "sounding": True})["notes"]
        return [(start + n["start"], n["sounds"] % 12) for n in notes]

    def held(self, beat):
        return self.chords[max(b for b in self.chords if b <= beat)]

    def check_notes(self, bass_item, keys_item, start):
        """Four bars of bass on the roots and keys on the chords of the lead sheet."""
        for beat, pitch in self.sounding(bass_item, start):
            assert pitch == chord(self.held(beat))[0], ("bass", beat, NAMES[pitch], self.held(beat))
        struck = {}
        for beat, pitch in self.sounding(keys_item, start):
            struck.setdefault(beat, set()).add(pitch)
        assert len(struck) == 4, struck
        for beat, pitches in struck.items():
            tones = chord(self.held(beat))[1]
            assert pitches <= tones and len(pitches) >= 3, ("keys", beat, pitches, self.held(beat))

    def check_heard(self, bars):
        """The same from the audio: the bass's pitch, and what the keys' stem holds."""
        stem = self.stems(4 * max(bars), "Keys")["Keys"]
        for bar in bars:
            start = 4 * (bar - 1)
            root, tones = chord(self.held(start))
            end = min([b for b in self.chords if b > start] + [start + 4])
            note = self.do("analyze.track", {"track": self.track["Bass"], "start_beat": start + 0.5,
                                             "end_beat": end - 0.5})["harmonic"]["note"]
            assert pitch_class(re.match("[A-G]#?", note)[0]) == root, (bar, note, self.held(start))
            top = stem.pitch_classes(start + 0.4, end - 0.4)
            assert top <= tones, (bar, sorted(NAMES[p] for p in top), self.held(start))


# --- the steps --------------------------------------------------------------------------------

def build(song):
    steps = [{"command": "tempo.set", "args": {"points": [{"beat": 0, "bpm": 160}]}}]
    for name, (plugin, params, volume) in TRACKS.items():
        track = "${%s.track}" % name
        steps += [{"command": "track.add", "args": {"name": name}, "as": name},
                  {"command": "track.set", "args": {"track": track, "volume_db": volume}},
                  {"command": "fx.add", "as": name + "_fx", "args": {
                      "track": track, "plugin": STOCK + plugin, "patch": {"params": params}}}]
    steps += [{"command": "track.add", "args": {"name": "Verb", "type": "buss"}, "as": "Verb"},
              {"command": "fx.add", "args": {"track": "${Verb.track}", "plugin": STOCK + "cavern"}},
              {"command": "route.add", "args": {"from": "${Keys.track}", "to": "${Verb.track}"}},
              # One gain whose parameters have names only, as most third-party plug-ins', and one
              # with semantic keys.
              {"command": "fx.add", "as": "plain", "args": {
                  "track": "${Keys.track}", "plugin": FIXTURE + "raw-gain"}},
              {"command": "fx.add", "as": "keyed", "args": {
                  "track": "${Lead.track}", "plugin": FIXTURE + "gain"}}]
    answers = song.do("batch", {"label": "Set up the band", "steps": steps})["results"]
    made = {step.get("as"): answer for step, answer in zip(steps, answers)}
    song.track = {name: made[name]["track"] for name in (*TRACKS, "Verb")}
    song.fx = {name: made[name]["fx"] for name in ("plain", "keyed")}
    assert (made["plain"]["semantic"], made["keyed"]["semantic"]) == (False, True), made
    text = song.described()
    assert all(name in text for name in song.track), text


def write_harmony(song):
    read = {"from": 0, "to": 80}
    added = song.do("context.write", {"text": LEAD_SHEET})
    assert (added["added"], added["removed"]) == (25, 0), added  # 21 chords, 4 keys
    first = song.do("context.get", read)
    assert first["text"] == LEAD_SHEET, first["text"]
    at = song.do("context.at", {"at": 46})
    assert (at["key"]["tonic"], at["key"]["scale"], at["chord"]["symbol"]) == ("C", "major", "G"), at
    # Writing two bars again leaves the others alone, down to their ids.
    song.do("context.write", {"text": "3: {Dm}:w\n4: {E7}:w\n"})
    second = song.do("context.get", read)
    assert "3: {Dm}:w\n4: {E7}:w\n5:" in second["text"], second["text"]
    others = [[p["id"] for p in answer["points"] if p["bar"] not in (3, 4)] for answer in (first, second)]
    assert others[0] == others[1], others
    song.do("history.undo")
    assert song.do("context.get", read)["points"] == first["points"], "undo restores the lead sheet"


def write_scenes(song):
    for name, (bar, clips) in SCENES.items():
        song.scene[name] = song.do("scene.add", {"name": name})["id"]
        for track, (notation, follow) in clips.items():
            context = {"context_at": {"bar": bar}}
            if (name, track) == ("Bridge", "Lead"):
                context = {"context": "1: key A minor ~:w\n2: ~:w\n3: ~:w\n4: ~:w\n"}
            made = song.do("clip.add", {"track": song.track[track], "scene": song.scene[name],
                                        "notation": notation, "name": f"{name} {track}",
                                        "follow": follow, **context})
            assert made["length"] == 16.0, made
            song.clip[name, track] = made["clip"]
    verse = song.do("midi.get", {"item": song.clip["Verse", "Keys"]})
    assert verse["context"]["text"] == "".join(LEAD_SHEET.splitlines(True)[:4]), verse
    assert verse["follow"] == "chords" and "[A4 C5 E5]:w" in verse["text"], verse


def modulate(song):
    """An LFO, a macro and a follower; a target is found by name, id or key alike."""
    plain, keyed = song.fx["plain"], song.fx["keyed"]
    lfo = song.do("modulate", {"target": {"fx": plain, "param": "Gain"}, "source": "lfo", "depth": 0.5})
    macro = song.do("modulate", {"target": {"fx": keyed, "param": "gain"}, "source": "macro", "depth": 0.5})
    duck = song.do("modulate", {"target": {"track": song.track["Bass"], "param": "volume"}, "depth": -24,
                                "source": "follower", "from": song.track["Drums"]})
    for made, spelled in ((lfo, "0"), (lfo, "gain"), (macro, "0"), (macro, "Gain")):
        fx = plain if made is lfo else keyed
        again = song.do("modulate", {"target": {"fx": fx, "param": spelled}, "source": "lfo"})
        assert again["param"] == made["param"], (made, again)
        if made is lfo:  # two LFOs on one parameter: allowed, and the answer names the first
            assert any(lfo["modulation"] in w["message"] for w in again["warnings"]), again
        song.do("modulation.remove", {"modulation": again["modulation"]})
    assert (lfo["param"], macro["param"]) == ("0", "gain"), "the id where there is no key"
    for target, code in (({"fx": plain, "param": "1"}, "modulation.target"),  # stepped
                         ({"fx": keyed, "param": "nope"}, "modulation.target"),
                         ({"track": song.track["Bass"], "param": "mute"}, "modulation.target")):
        song.mcp.refused("modulate", {"target": target, "source": "lfo"}, code)
    song.mcp.refused("modulate", {"target": {"track": song.track["Bass"], "param": "volume"},
                                  "source": "follower", "from": song.track["Bass"]}, "modulation.cycle")
    song.do("module.set", {"module": lfo["module"],
                           "params": {"sync": True, "division": "d1_1", "shape": "sine"}})
    song.do("module.set", {"module": macro["module"], "params": {macro["knob"]: "60 %"}})
    song.do("module.set", {"module": duck["module"], "params": {"gain": 24}})
    routes = song.do("modulation.list")["modulations"]
    assert [r["modulation"] for r in routes] == [m["modulation"] for m in (lfo, macro, duck)], routes
    assert all(r["fed_by"] and not r.get("inert") for r in routes), routes
    return [r["modulation"] for r in routes]


def poll(what, condition):
    end = time.monotonic() + HANG
    while not condition():
        assert time.monotonic() < end, f"never saw: {what}"
        time.sleep(0.02)


def launch(song, name):
    """A launch is refused while the transport is still moving, and says to try again."""
    answers = []

    def launched():
        result = song.mcp.tool("exec", {"command": "launch.scene", "args": {"scene": song.scene[name]}},
                               refused=None)
        answers.append(result["structuredContent"])
        assert not result.get("isError") or answers[-1]["code"] == "launch.later", answers[-1]
        return not result.get("isError")

    poll(f"{name} is launched", launched)
    return answers[-1]["beat"]


def states(song):
    return [row["plays"] for row in song.do("launch.state")["tracks"]]


def beat(song):
    return song.do("transport.get")["beat"]


def play_live(song):
    """Under a master playrate a launch still lands on a bar line."""
    song.do("engine.start", {"backend": "dummy"})
    song.do("transport.playrate.set", {"rate": 1.25})
    song.do("transport.play")
    poll("the transport runs", lambda: beat(song) > 0.5)
    at = launch(song, "Verse")
    assert at > 0 and at % 4 == 0, at
    poll("the Verse plays", lambda: states(song) == ["clip"] * 4)
    song.do("launch.stop")
    poll("the clips stop", lambda: states(song) == ["stopped"] * 4)
    song.do("transport.playrate.set", {"rate": 1.0})
    poll("the rate returns to 1", lambda: abs(
        song.do("transport.playrate.get")["effective_rate"] - 1) < 1e-4)
    song.do("launch.arrangement")
    poll("the arrangement again", lambda: states(song) == ["arrangement"] * 4)
    song.do("transport.stop")


def perform(song):
    """Three scenes launched, captured and committed. How late each launch lands depends on the
    machine, so every expectation comes from the beats in the answers."""
    before = song.described()
    song.do("launch.capture", {"on": True})
    beats = []
    for name in SCENES:
        beats.append(launch(song, name))
        poll(f"a bar of {name}", lambda: beat(song) >= beats[-1] + 4.5)
    end = song.do("launch.capture", {"on": False})["to"]
    assert beats[0] == 0 and beats == sorted(set(beats)) and all(b % 4 == 0 for b in beats), beats
    # A renderer starved on a busy machine leaves a gap in what was heard, and the capture says so.
    plan = song.do("render.dry-run", {"performance": "captured"})
    assert plan["as_heard"] or plan["not_heard_because"] == ["dropout"], plan
    song.do("launch.arrangement")
    poll("the arrangement again", lambda: states(song) == ["arrangement"] * 4)
    song.do("transport.stop")

    committed = song.do("launch.commit")
    assert [(s["scene"], s["start"]) for s in committed["sections"]] == [
        (song.scene[name], start) for name, start in zip(SCENES, beats)], committed
    assert len(committed["items"]) == 12 and committed["to"] == end, committed
    after = song.described()
    last = beats[2] + 4
    played = song.stems(last, *TRACKS)
    song.do("history.undo")
    assert song.described() == before, "one undo step"
    song.do("history.redo")
    assert song.described() == after
    song.do("history.undo")
    # The same scenes laid out for as many bars are the same samples, away from the short fades
    # at each launch.
    bars = [int(b - a) // 4 for a, b in zip(beats, beats[1:])] + [1]
    song.do("arrangement.build", {"sequence": [{"scene": song.scene[name], "bars": count}
                                               for name, count in zip(SCENES, bars)]})
    laid = song.stems(last, *TRACKS)
    spans = [(a + 0.1, b - 0.1) for a, b in zip(beats, beats[1:] + [last])]
    for name in TRACKS:
        worst = difference(played[name], laid[name], spans)
        assert worst < 1e-6, (name, worst)
    song.undo_to(before)


def arrange(song):
    """The song from its scenes: every part is in the harmony under it, by notes and by ear."""
    built = song.do("arrangement.build", {"sequence": [{"scene": song.scene[name], "bars": 4}
                                                       for name in SONG]})
    track = {id: name for name, id in song.track.items()}
    sections = [{track[row["track"]]: row for row in segment["items"]} for segment in built["segments"]]
    warned = [(w["code"], w["path"]) for w in built["warnings"]]
    assert warned == [("context.mismatch", "/sequence/3/scene")], "only the lead in the wrong key"
    assert "A minor" in built["warnings"][0]["message"] and "F# minor" in built["warnings"][0]["message"]
    for index, items in enumerate(sections):
        song.check_notes(items["Bass"]["item"], items["Keys"]["item"], 16 * index)
        assert items["Drums"]["followed"] == {"mode": "none"}, items["Drums"]
    song.check_heard(range(1, 21))
    return built, sections


def check_modulation(song, routes):
    on = song.stems(16, "Bass", "Keys", "Lead")
    for route in routes:
        song.do("modulation.set", {"modulation": route, "enabled": False})
    off = song.stems(16, "Bass", "Keys", "Lead")
    for route in routes:
        song.do("modulation.set", {"modulation": route, "enabled": True})
    for bar in range(4):  # the LFO is at its bottom on each bar line, and at its top halfway
        swing = [s["Keys"].level(4 * bar + 2, 4 * bar + 3) - s["Keys"].level(4 * bar, 4 * bar + 1)
                 for s in (on, off)]
        assert swing[0] > 10 and abs(swing[1]) < 2, (bar, swing)
    assert on["Lead"].level(0, 15) > off["Lead"].level(0, 15) + 2, "the macro opens the lead"
    assert on["Bass"].level(0, 16) < off["Bass"].level(0, 16) - 2, "the drums push the bass down"


def change_a_chord(song, section):
    """An item that follows plays a new chord at once; its notes stay as written."""
    bass_item, keys_item = section["Bass"]["item"], section["Keys"]["item"]
    before = song.written(bass_item)
    song.do("context.write", {"text": "18: {Bb}:w\n"})
    kept = dict(song.chords)
    song.chords[68] = "Bb"
    assert song.written(bass_item) == before
    song.check_notes(bass_item, keys_item, 64)
    song.check_heard((17, 18, 19))
    song.do("history.undo")
    song.chords = kept


def back_to_a_scene(song, built):
    """A section becomes a scene again, and lies elsewhere in the harmony there."""
    captured = song.do("scene.capture", {"region": built["segments"][2]["region"], "name": "Again"})
    for row in captured["clips"]:
        assert song.written(row["clip"]) == song.written(row["source_item"]), row
    laid = song.do("scene.insert", {"scene": captured["scene"], "bar": 21, "bars": 4})
    items = {row["track"]: row for row in laid["items"]}
    song.check_notes(items[song.track["Bass"]]["item"], items[song.track["Keys"]]["item"], 80)
    # What does not fit is refused, and says where and what next.
    error = song.mcp.refused("scene.insert", {"scene": captured["scene"], "bar": 3, "bars": 2},
                             "scene.insert.occupied")
    assert error["path"] == "/args/bar" and "it_" in error["message"], error
    error = song.mcp.refused("item.set", {"item": captured["clips"][0]["clip"], "position": 4}, "item.kind")
    assert "clip.set" in error["hint"], error


def save_and_reopen(song):
    text, sound = song.described(), song.mix(8)
    assert song.mix(8) == sound, "a render repeats"
    song.do("project.save", {"path": "song.json"})
    song.do("project.open", {"path": "song.json"})
    assert song.described() == text and song.mix(8) == sound, "a reopened project is the same"


def main():
    engine, plugins, fixtures = sys.argv[1:]
    with tempfile.TemporaryDirectory(prefix="supple-journey-") as workdir, \
            session([engine, "--mcp", "--workdir", workdir, "--plugin-path", plugins,
                     "--plugin-path", fixtures], "journey", timeout=HANG) as mcp:
        song = Song(mcp)
        build(song)
        write_harmony(song)
        write_scenes(song)
        routes = modulate(song)
        play_live(song)
        perform(song)
        built, sections = arrange(song)
        check_modulation(song, routes)
        change_a_chord(song, sections[4])
        back_to_a_scene(song, built)
        save_and_reopen(song)
    print("MCP journey: harmony, scenes, modulation, a performance and a song, as heard")


if __name__ == "__main__":
    main()
