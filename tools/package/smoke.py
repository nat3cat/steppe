#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Smoke the packaged installation in an isolated user environment."""
import argparse
import json
import os
import plistlib
from pathlib import Path
import subprocess
import sys
import tempfile
from common import ROOT

sys.path.insert(0, str(ROOT / "tests/integration"))
from mcp_stdio import session  # noqa: E402


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("installed", type=Path)
    parser.add_argument("--build-dir", type=Path, required=True)
    args = parser.parse_args()
    product = json.loads((args.build_dir / "package/product.json").read_text())
    root = args.installed.resolve()
    slug = product["slug"]
    if sys.platform == "darwin":
        binary_dir = root / "Contents/MacOS"
        data = root / "Contents/Resources"
        plugins = root / "Contents/PlugIns/CLAP"
    elif os.name == "nt":
        binary_dir, data, plugins = root, root, root / "plugins/clap"
    else:
        binary_dir = root / "bin"
        data = root / "share" / slug
        plugins = root / "lib" / slug / "plugins"
    ext = ".exe" if os.name == "nt" else ""
    with tempfile.TemporaryDirectory(prefix="smoke-") as temp:
        user = Path(temp)
        env = dict(os.environ, HOME=temp, XDG_CONFIG_HOME=str(user / "config"),
                   XDG_CACHE_HOME=str(user / "cache"), XDG_DATA_HOME=str(user / "data"),
                   CLAP_PATH="", VST3_PATH="", SUPPLE_SCRIPT_LIBRARY="", ASAN_OPTIONS="detect_leaks=0")
        if os.name == "nt":
            env.update(USERPROFILE=temp, LOCALAPPDATA=str(user / "local"), APPDATA=str(user / "roaming"))
        def execute(suffix, *command, expected=0, cwd=temp):
            result = subprocess.run([str(binary_dir / f"{slug}{suffix}{ext}"), *command],
                                    env=env, cwd=cwd, capture_output=True, text=True, timeout=120)
            if result.returncode != expected:
                raise RuntimeError(f"{suffix}: exit {result.returncode}\n{result.stdout}\n{result.stderr}")
            return result
        help_result = execute("", "--help", expected=2)
        assert "usage:" in help_result.stderr.lower(), "GUI CLI output was lost"
        snapshot = user / "snapshot.png"
        # From the filesystem root, as Finder starts apps (read-only on macOS).
        execute("", "--offscreen", "--no-socket", "--audio", "dummy", "--frames", "5",
                "--snapshot", str(snapshot), cwd=user.anchor)
        assert snapshot.stat().st_size > 100, "GUI snapshot missing"
        # The floating windows load the installed fonts themselves.
        windows = [("ui.routing", "routing"), ("ui.rack", "rack")]
        execute("", "--offscreen", "--no-socket", "--audio", "none", "--frames", "2",
                *(a for action, _ in windows for a in ("--action", action)),
                "--snapshot", str(snapshot), cwd=user.anchor)
        for _, name in windows:
            assert (user / f"snapshot.{name}.png").stat().st_size > 100, f"{name} window missing"
        # No --plugin-path: this verifies installed stockPluginDir lookup.
        result = execute("-engine", "exec", '{"command":"plugin.list","args":{}}',
                         "--workdir", temp)
        listing = json.loads(result.stdout)
        discovered = {Path(plugin["path"]).resolve() for plugin in listing["plugins"]}
        player = plugins.parent / ("Player" if sys.platform == "darwin" else "player") / "Script Player.clap"
        assert player.exists(), "private Script Player missing"
        readers = plugins.parent / ("Sessions" if sys.platform == "darwin" else "sessions")
        assert (readers / "Yarrow.clap").exists(), "private session readers missing"
        assert all(path.parent != readers.resolve() for path in discovered), "readers in browser"
        for plugin in [*plugins.glob("*.clap"), *readers.glob("*.clap"), player]:
            if sys.platform == "darwin":
                with (plugin / "Contents/Info.plist").open("rb") as stream:
                    executable = plistlib.load(stream)["CFBundleExecutable"]
                assert os.access(plugin / "Contents/MacOS" / executable, os.X_OK), "CLAP bundle lost executable permissions"
                for notice in ("LICENSE.txt", "NOTICES.txt"):
                    assert (plugin / "Contents/Resources" / notice).is_file(), "CLAP bundle lost embedded notices"
            if plugin.parent == plugins:
                assert plugin.resolve() in discovered, f"{plugin.name} not discovered from the packaged location"
        assert len(list(plugins.glob("*.clap"))) == product["stock_plugins"]
        public = [p for p in listing["plugins"] if Path(p["path"]).resolve().parent == plugins.resolve()]
        assert len({p["id"] for p in public}) == product["stock_plugins"]
        assert not any(p.get("shadowed") for p in public), "stock module lost path priority"
        # With an empty library Script Player has nothing to list. Create
        # a real voice, close the engine, then hear its MIDI through the
        # installed player. No development plug-in path is supplied.
        project = user / "key.json"

        def in_song(command, save=False, **args):
            request = json.dumps({"command": command, "args": args})
            result = execute("-engine", "exec", request, "--workdir", temp,
                             "--project", str(project), *(["--save"] if save else []))
            return json.loads(result.stdout)

        source = 'local v=instrument("Test key",sine(pitch)*adsr(.01,.1,.8,.1)) play(v,0,60,1)'
        voice = in_song("music.instrument", save=True, source=source, length=2,
                        target="track", copy_notes=True, job=False)
        assert voice["listed"] and voice["notes"] == 1, voice
        sound = in_song("midi.preview", item=voice["item"], notes=[0],
                        preview=False, include_audio=False, job=False)
        assert .1 < sound["peak"] < .5 and Path(sound["path"]).is_file(), sound
        exported = in_song("dsp.export", script=voice["script"], folder=str(user / "export"))
        assert Path(exported["player"]).resolve() == player.resolve(), exported
        assert Path(exported["path"]).exists() and Path(exported["notices"]).stat().st_size > 100
        if sys.platform.startswith("linux"):
            assert "GCC runtime library notices" in Path(exported["notices"]).read_text()
        # A client can connect before the app starts. The installed proxy must
        # find the app alongside it when offering a command to start it.
        proxy = binary_dir / f"{slug}-mcp{ext}"
        with session([proxy, "--instance", user.name], "package-smoke", env=env) as mcp:
            tools = mcp.request("tools/list")["result"]["tools"]
            assert {"exec", "session_describe"} <= {t["name"] for t in tools}
            error = mcp.refused("session.describe", {}, "mcp.app_not_running")
            assert "--instance" in error["hint"] and user.name in error["hint"], error
        assert (binary_dir / f"{slug}-bridge{ext}").is_file()
        skill = data / "skill"
        assert (skill / "SKILL.md").is_file()
        example = "../examples/house-on-the-water/water-piano.instrument"
        assert example in (skill / "guides/music-code-examples.md").read_text(encoding="utf-8")
        water = in_song("music.check", voice_file=str((skill / "guides" / example).resolve()))
        assert water["instruments"] == ["Water Piano"], water
        assert (data / "fonts/Inter-Regular.ttf").is_file()
        # Neither the source FLAC nor a development plug-in folder is on
        # the search path. Reopen both processors before printing the note.
        project = user / "stock.json"
        track = in_song("track.add", save=True, name="Glass")["track"]
        in_song("fx.add", save=True, track=track, plugin=product["vendor_id"] + ".moraine",
                patch={"properties": {"source": "factory:firn.flac"}})
        in_song("item.add", save=True, track=track, position=0, notation="1: C4:w")
        in_song("fx.add", save=True, track="tr_0", plugin=product["vendor_id"] + ".cornice",
                patch={"params": {"drive": 30}})
        master = in_song("render.mix", start_beat=0, end_beat=1, tail_s=0, job=False)
        # Even at full Drive the crest of this note rounds off below the ceiling.
        assert master["output_latency"] == 1 and not master.get("warnings"), master
        assert -1.45 < master["peak_dbfs"] < -1.2, master
        # Load a saved instrument and filter by permanent ID from another
        # process. The private folder is never an explicit scan path here.
        project = user / "session.json"
        track = in_song("track.add", save=True, name="Keys")["track"]
        in_song("fx.add", save=True, track=track, plugin=product["vendor_id"] + ".spruce")
        in_song("fx.add", save=True, track=track, plugin=product["vendor_id"] + ".yarrow",
                patch={"params": {"band3.enabled": True, "band3.gain": -4}})
        item = in_song("item.add", save=True, track=track, position=0, notation="1: C4:q E4:q G4:h")
        note = in_song("midi.preview", item=item["item"], notes=[0],
                       preview=False, include_audio=False, job=False)
        assert note["peak"] > .001, note
    print(f"Packaged smoke: GUI help/snapshot, {product['stock_plugins']} plugins, MCP before launch, "
          "helpers, skill, fonts, factory audio, master, session readers and instrument export passed")


if __name__ == "__main__":
    main()
