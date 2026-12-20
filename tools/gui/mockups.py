#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Take native offscreen screenshots of the four designs using dummy audio.

  mockups.py --build build/dev --out DIR [--theme ochre] [--view mixer] [--transport bottom]
  mockups.py --build build/dev --out DIR --view playback --size 1600x1080

The engine's MCP server builds Nocturne.json with original percussion, a
synth bus, automation, sends, a mix print and four scenes. The rack and music
editor also use Instruments.json. Sessions and their UI files are rewritten
under DIR/session. The transport uses a private DIR/profile and defaults
to the top. Each capture is DIR/<theme>-<view>.png. Floating windows
also write their own <theme>-<view>.<window>.png beside the main window.
"""

import argparse
import json
import math
import os
import random
import re
import struct
import subprocess
import sys
import wave
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tests" / "integration"))
from mcp_arrangement import BASS, LEAD, PAD  # noqa: E402
from pipe_ready import wait_pipe  # noqa: E402

SYNTH = "com.suppleaudio.marram"
ARP = {"schema": "supple.marram-patch/1.0", "name": "Glass arp",
       "params": {"osc1.wave": "triangle", "filter1.type": "svf", "filter1.cutoff": "2.4 kHz",
                  "amp.attack": "2 ms", "amp.sustain": "20 %", "amp.release": "120 ms"}}

BASS_LINE = ("voice bass; 1: A1:q A1:q A1:e C2:e E2:q | F1:q F1:q F1:e A1:e C2:q | "
             "G1:q G1:q G1:e B1:e D2:q | E1:q E1:q E1:h")
PAD_CHORDS = "voice pad; 1: [A2 C3 E3]:w | [F2 A2 C3]:w | [G2 B2 D3]:w | [E2 G#2 B2]:w"
LEAD_LINE = "voice lead; 1: E4:q A4:q C5:h | A4:q F4:q C5:h | B4:q G4:q D5:h | B4:w"
ARP_LINE = ("voice arp; 1: A3:s C4:s E4:s A4:s E4:s C4:s A3:s E3:s A3:s C4:s E4:s A4:s "
            "E4:s C4:s A3:s E3:s | F3:s A3:s C4:s F4:s C4:s A3:s F3:s C3:s F3:s A3:s C4:s "
            "F4:s C4:s A3:s F3:s C3:s | G3:s B3:s D4:s G4:s D4:s B3:s G3:s D3:s G3:s B3:s "
            "D4:s G4:s D4:s B3:s G3:s D3:s | E3:s G#3:s B3:s E4:s B3:s G#3:s E3:s B2:s "
            "E3:s G#3:s B3:s E4:s B3:s G#3:s E3:s B2:s")

# view name -> (--action arguments, the item selected); {bass-track} etc. are ids
VIEWS = {
    "arrange": ([], "bass-item"),
    "mixer": (["ui.mixer"], "bass-item"),
    "playback": (["ui.mixer", "ui.marker.next", "transport.toggle"], "bass-item"),
    "midi": (["ui.midi.edit"], "lead-item"),
    "fx": (['ui.fx.chain {"track": "{bass-track}"}'], "bass-item"),
    "history": (["ui.history"], "bass-item"),
    "appearance": (["ui.theme"], "bass-item"),
    "inspector": (["ui.inspector"], "bass-item"),
    "browser": (["ui.browser"], "bass-item"),
    "preferences": (["ui.preferences"], "bass-item"),
    "launcher": (["ui.clips"], "bass-item"),
    "routing": (["ui.routing"], "bass-item"),
    "render": (["ui.render"], "bass-item"),
    "music": (["ui.music.edit"], "voice-item"),
    "rack": (["ui.rack"], "voice-item"),
    "actions": (["ui.actions"], "bass-item"),
}


def slug():
    text = (ROOT / "cmake/Product.cmake").read_text()
    return re.search(r'set\(PRODUCT_SLUG\s+"([a-z0-9-]+)"\)', text)[1]


class Mcp:
    def __init__(self, argv):
        self.process = subprocess.Popen(argv, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                        stderr=subprocess.PIPE, bufsize=0)
        self.pending = bytearray()
        self.next_id = 1

    def send(self, method, params=None, notify=False):
        message = {"jsonrpc": "2.0", "method": method}
        if params is not None:
            message["params"] = params
        if not notify:
            message["id"] = self.next_id
            self.next_id += 1
        os.write(self.process.stdin.fileno(),
                 (json.dumps(message, separators=(",", ":")) + "\n").encode())
        if notify:
            return None
        while b"\n" not in self.pending:
            if not wait_pipe(self.process.stdout, 300):
                raise RuntimeError("MCP server timed out")
            chunk = os.read(self.process.stdout.fileno(), 1 << 16)
            if not chunk:
                raise RuntimeError(self.process.stderr.read().decode(errors="replace"))
            self.pending.extend(chunk)
        end = self.pending.index(b"\n")
        frame = json.loads(bytes(self.pending[:end]))
        del self.pending[: end + 1]
        return frame

    def call(self, tool, arguments):
        result = self.send("tools/call", {"name": tool, "arguments": arguments})["result"]
        if result.get("isError"):
            raise RuntimeError(f"{tool}: {json.dumps(result)[:2000]}")
        return result["structuredContent"]

    def close(self):
        try:
            self.process.stdin.close()
            self.process.wait(timeout=30)
        finally:
            if self.process.poll() is None:
                self.process.kill()
                self.process.wait(timeout=5)
            self.process.stdout.close()
            self.process.stderr.close()


def step(command, args, key=None):
    s = {"command": command, "args": args}
    if key:
        s["as"] = key
    return s


def percussion(path, shaker):
    """Two original mono loops at the session tempo. No sample pack required."""
    rate, tempo = 24000, 92
    frames = [0.0] * round(16 * 60 / tempo * rate)
    rng = random.Random(109 if shaker else 23)
    for tick in range(64):
        at = round((tick + (0.12 if tick % 2 else 0)) / 4 * 60 / tempo * rate)
        if shaker:
            level = (0.28, 0.1, 0.73, 0.34)[tick % 4] * rng.uniform(0.6, 1.15)
            decay, pitch = (0.095 if tick % 8 == 6 else 0.026), 0
        elif tick % 16 in (0, 6, 10) or tick in (31, 59, 62):
            level, decay, pitch = (0.98 if tick % 16 == 0 else 0.7), 0.105, 52
        elif tick % 8 == 4:
            level, decay, pitch = 0.65, 0.087, 182
        else:
            continue
        for k in range(min(len(frames) - at, int(rate * decay * 7))):
            t = k / rate
            noise = rng.uniform(-1, 1)
            if pitch == 52:
                signal = math.sin(math.tau * (pitch * t + 2.8 * (1 - math.exp(-80 * t))))
            elif pitch:
                signal = noise * 0.8 + 0.35 * math.sin(math.tau * pitch * t)
            else:
                signal = noise * math.sin(math.tau * 6220 * t)
            frames[at + k] += level * math.exp(-t / decay) * signal
    with wave.open(str(path), "wb") as out:
        out.setparams((1, 2, rate, 0, "NONE", ""))
        out.writeframes(struct.pack(f"<{len(frames)}h",
                                   *(round(max(-1, min(v, 1)) * 32767) for v in frames)))


# A short playable score for the code editor and a second project for views
# which would otherwise add two unused tracks to the arrangement.
VOICE = """-- A soft mallet and a slowly fading overtone
local body  = knob("Body", 0.72, 0, 1)
local ring  = knob("Ring", 0.34, 0, 1)
local tail  = knob("Decay", 0.52, 0.1, 2)

local tone  = sine(pitch) * body
local bell  = sine(pitch * 3.01) * decay(0.12) * ring
local voice = (tone + bell) * decay(tail)

local keys = instrument("Halos", voice * 0.34)

-- Let the notes overlap at the turn
local notes = { "E4", "G4", "B4", "D5", "G4", "B4", "A4" }
for i, key in ipairs(notes) do
    play(keys, (i - 1) * 0.5, key, 0.85)
end"""


def build_session(engine, plugin_dir, workdir, instruments):
    mcp = Mcp([str(engine), "--mcp", "--workdir", str(workdir), "--plugin-path", str(plugin_dir)])
    try:
        mcp.send("initialize", {"protocolVersion": "2025-06-18", "capabilities": {},
                                "clientInfo": {"name": "mockups", "version": "1"}})
        mcp.send("notifications/initialized", notify=True)
        mcp.call("tempo_set", {"points": [{"beat": 0, "bpm": 92}, {"beat": 48, "bpm": 92, "ramp": True},
                                          {"beat": 64, "bpm": 100}]})
        steps = []
        parts = {1: [], 5: [], 9: [], 13: []}
        for key, name, color, pan, bars in (("kit", "Drum room", "orange", 0, (1, 5, 9, 13)),
                                             ("air", "Shaker", "yellow", 18, (5, 9))):
            path = workdir / (key + ".wav")
            percussion(path, key == "air")
            steps += [step("track.add", {"name": name}, key),
                      step("track.set", {"track": "${%s.track}" % key, "color": color,
                                         "volume_db": -6 if key == "kit" else -15, "pan": pan})]
            for bar in bars:
                label = "Backbeat" if key == "kit" else "Shaker"
                item = f"{key}_item_{bar}"
                parts[bar].append((key, item, label))
                steps.append(step("item.add", {"track": "${%s.track}" % key, "bar": bar,
                                               "audio_file": str(path), "name": label}, item))
        steps += [
            step("track.add", {"name": "Sub bass"}, "bass"),
            step("fx.add", {"track": "${bass.track}", "plugin": SYNTH, "patch": BASS}),
            step("fx.add", {"track": "${bass.track}", "plugin": "com.suppleaudio.yarrow"}),
            step("fx.add", {"track": "${bass.track}", "plugin": "com.suppleaudio.sundew"}),
            step("track.add", {"name": "Synths", "type": "buss"}, "synths"),
        ]
        for name, patch in (("Pad", PAD), ("Lead", LEAD), ("Arp", ARP)):
            key = name.lower()
            steps += [step("track.add", {"name": {"Pad": "Silk pad", "Lead": "Lead", "Arp": "Glass arp"}[name],
                                        "parent": "${synths.track}"}, key),
                      step("fx.add", {"track": "${%s.track}" % key,
                                      "plugin": SYNTH, "patch": patch})]
        steps += [step("track.add", {"name": "Plate", "type": "buss"}, "verb"),
                  step("fx.add", {"track": "${verb.track}", "plugin": "com.suppleaudio.ghyll"}),
                  step("route.add", {"from": "${pad.track}", "to": "${verb.track}", "volume_db": -8}),
                  step("route.add", {"from": "${lead.track}", "to": "${verb.track}", "volume_db": -12})]
        for key, line, bars in (("bass", BASS_LINE, (1, 5, 13)), ("pad", PAD_CHORDS, (1, 5, 9, 13)),
                                ("arp", ARP_LINE, (1, 9, 13)), ("lead", LEAD_LINE, (9, 13))):
            for bar in bars:
                item = f"{key}_item_{bar}"
                parts[bar].append((key, item, key.capitalize()))
                steps.append(step("item.add", {"track": "${%s.track}" % key, "bar": bar,
                                               "notation": line, "name": key.capitalize()},
                                  item))
        for key, vol, pan in (("bass", -4, 0), ("pad", -14, -30), ("lead", -9, 20), ("arp", -16, 45),
                              ("synths", -2, 0), ("verb", -6, 0)):
            steps.append(step("track.set", {"track": "${%s.track}" % key, "volume_db": vol, "pan": pan}))
        for key, colour in (("bass", "red"), ("pad", "teal"), ("lead", "violet"), ("arp", "blue")):
            steps.append(step("track.set", {"track": "${%s.track}" % key, "color": colour}))
        steps += [
            step("marker.add", {"pos": 24, "name": "Build"}),
            step("marker.add", {"pos": 28, "name": "Fill"}),
            step("marker.add", {"pos": 48, "name": "Lift"}),
            step("region.add", {"start": 0, "end": 16, "name": "Intro", "color": "#50959e"}),
            step("region.add", {"start": 16, "end": 32, "name": "Verse", "color": "#667cc4"}),
            step("region.add", {"start": 32, "end": 48, "name": "Break", "color": "#bc769b"}),
            step("region.add", {"start": 48, "end": 64, "name": "Chorus", "color": "#b98957"}),
            step("env.add", {"track": "${pad.track}", "param": "volume",
                             "points": [{"bar": 1, "value": "-30 dB"}, {"bar": 5, "value": "-14 dB"},
                                        {"bar": 9, "value": "-10 dB"}, {"bar": 13, "value": "-6 dB"},
                                        {"bar": 16, "value": "-20 dB"}]}),
        ]
        result = mcp.call("batch", {"label": "Demo session", "steps": steps})
        ids = {}
        for s, r in zip(steps, result["results"]):
            if "as" in s:
                ids[s["as"]] = r
        clips = []
        for (bar, part), name in zip(parts.items(), ("Intro", "Verse", "Break", "Chorus")):
            scene = f"scene_{bar}"
            clips.append(step("scene.add", {"name": name}, scene))
            for key, item, label in part:
                clips.append(step("clip.add", {"track": ids[key]["track"], "scene": "${%s.id}" % scene,
                                               "item": ids[item]["item"]}, item))
                clips.append(step("clip.set", {"clip": "${%s.clip}" % item, "name": label}))
        mcp.call("batch", {"label": "Make scenes", "steps": clips})
        bounce = mcp.call("render_mix", {"name": "bounce", "end_beat": 32, "tail_s": 0,
                                        "normalize": {"mode": "peak", "target": -1}})
        mcp.call("batch", {"label": "Bounce", "steps": [
            step("track.add", {"name": "Resample", "index": 3}, "b"),
            step("track.set", {"track": "${b.track}", "color": "green", "volume_db": -22}),
            step("item.add", {"track": "${b.track}", "bar": 5, "audio_file": bounce["path"],
                              "name": "Room print"})]})
        mcp.call("project_save", {"path": "Nocturne.json"})
        if instruments:
            score = mcp.call("music_write", {"name": "Halos", "new_track": True,
                                             "length": 4, "source": VOICE})
            ids["voice-item"] = score["item"]
            mcp.call("batch", {"label": "Build synth", "steps": [
                step("rack.add", {"name": "Poly synth"}, "synth"),
                step("rack.preset.load", {"rack": "${synth.rack}", "name": "Init Voice"})]})
            mcp.call("project_save", {"path": "Instruments.json"})
    finally:
        mcp.close()
    return {"bass-item": ids["bass_item_1"]["item"], "lead-item": ids["lead_item_9"]["item"],
            "voice-item": ids.get("voice-item", ""), "bass-track": ids["bass"]["track"]}


def snapshot(app, plugin_dir, project, theme, view, ids, out, size, transport):
    # Isolate the presentation settings from the developer's live profile.
    home = out / "profile"
    config = home / "Library/Application Support" if sys.platform == "darwin" else home / "config"
    settings = config / slug() / "appearance.json"
    settings.parent.mkdir(exist_ok=True, parents=True)
    settings.write_text(json.dumps({"schema": "supple.appearance/2.1",
                                    "design": theme, "transport": transport}, sort_keys=True) + "\n")
    env = dict(os.environ, HOME=str(home), XDG_CONFIG_HOME=str(config), APPDATA=str(config))
    actions, selected = VIEWS[view]
    ui = {"panels": {"mixer": False, "history": False},
          "selection": {"tracks": [ids["bass-track"]], "items": [ids[selected]]},
          "arrange": {"start_seconds": 0, "pixels_per_second": 21 if view == "launcher" else 30,
                      "scroll_y": 0, "row_height": 76, "clips": {"shown": False}}}
    if view == "playback":
        # At 1600x1080 the first six tracks fit above the meters. Start at
        # the Verse region so the shaker and room print are sounding too.
        ui["arrange"]["row_height"] = 64
        ui["mixer"] = {"height": 451}
    project.with_suffix(".ui.json").write_text(json.dumps(ui, indent=2) + "\n")
    png = out / f"{theme}-{view}.png"
    frames = "132" if view == "playback" else "12"
    argv = [str(app), str(project), "--offscreen", "--size", size, "--frames", frames,
            "--snapshot", str(png), "--no-socket", "--audio", "dummy", "--theme", theme,
            "--workdir", str(project.parent),
            "--plugin-path", str(plugin_dir)]
    for a in actions:
        for key, value in ids.items():
            a = a.replace("{%s}" % key, value)
        argv += ["--action", a]
    subprocess.run(argv, check=True, timeout=180, env=env)
    return png


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--build", type=Path, default=Path("build/dev"))
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--theme", action="append", choices=("slate", "linen", "ion", "ochre"))
    parser.add_argument("--view", action="append", choices=sorted(VIEWS))
    parser.add_argument("--transport", choices=("top", "bottom"), default="top")
    parser.add_argument("--size", default="1600x1000")
    args = parser.parse_args()
    build = args.build.resolve()
    out = args.out.resolve()
    plugin_dir = build / "plugins" / "clap"
    session = out / "session"
    session.mkdir(parents=True, exist_ok=True)
    views = args.view or list(VIEWS)
    extra = {"music", "rack"}
    ids = build_session(build / "host" / "engine" / f"{slug()}-engine", plugin_dir, session,
                        not extra.isdisjoint(views))
    app = build / "daw" / "gui" / slug()
    for theme in args.theme or ["slate", "linen", "ion", "ochre"]:
        for view in views:
            project = "Instruments.json" if view in extra else "Nocturne.json"
            print(snapshot(app, plugin_dir, session / project, theme, view, ids, out, args.size,
                           args.transport))


if __name__ == "__main__":
    main()
