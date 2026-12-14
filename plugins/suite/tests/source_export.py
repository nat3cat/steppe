# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Compare factory patches and audio from the player and both dsp.export formats."""

import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

SUITE = Path(__file__).resolve().parents[1]
EXAMPLES = SUITE / "examples"
THIRD_PARTY = SUITE.parents[1] / "third_party"


def run(*cmd, env=None):
    result = subprocess.run(cmd, capture_output=True, env=env)
    if result.returncode:
        sys.stderr.buffer.write(result.stdout + result.stderr)
        result.check_returncode()
    return result.stdout.decode("utf-8", errors="replace")


def build_project(args, root, case, name):
    export = root / "project"
    output = run(args.cmake, f"-DFROM={args.kit.as_posix()}", "-P", export / "suite/tools/update_suite.cmake")
    if "suite " not in output or " -> " not in output:
        raise ValueError(f"suite not updated: {output}")

    # Reconfigure the same temporary build for each complete export. Preserve
    # timestamps only for identical files so Ninja can reuse framework objects.
    # Force a fresh module even when two examples export the same name.
    project, build = args.work / "project", args.work / "build"
    reuse = project.exists()
    if reuse:
        for new in export.rglob("*"):
            if new.is_file():
                old = project / new.relative_to(export)
                if old.is_file() and old.read_bytes() == new.read_bytes():
                    old.replace(new)
                else:
                    new.touch()
        shutil.rmtree(project)
        shutil.rmtree(build / "plugins")
    export.rename(project)

    options = dict(CMAKE_BUILD_TYPE=args.config, CMAKE_C_COMPILER=args.cc, CMAKE_CXX_COMPILER=args.cxx,
                   CMAKE_TOOLCHAIN_FILE=args.toolchain, CMAKE_OSX_DEPLOYMENT_TARGET=args.deployment,
                   CMAKE_OSX_ARCHITECTURES=args.architectures, SUPPLE_BUILD_VST3="OFF",
                   FETCHCONTENT_FULLY_DISCONNECTED="ON", AUDIOUNIT_SDK_ROOT=THIRD_PARTY / "AudioUnitSDK-1.1.0")
    for dep in ("clap", "clap-wrapper", "pugl", "nanovg", "nanosvg", "nanovg_metal", "dr_libs"):
        options["FETCHCONTENT_SOURCE_DIR_" + dep.upper()] = THIRD_PARTY / dep / ("include" if dep == "dr_libs" else "")
    if os.name == "nt":
        options["CMAKE_LIBRARY_OUTPUT_DIRECTORY_" + args.config.upper()] = build / "plugins"
        # Parallel vcpkg post-link copies would collide. Exports use no vcpkg libraries.
        options["VCPKG_APPLOCAL_DEPS"] = "OFF"
    run(args.cmake, "-S", project, "-B", build, "-G", "Ninja",
        *(f"-D{k}={v.as_posix() if isinstance(v, Path) else v}" for k, v in options.items() if v))
    run(args.cmake, "--build", build, "--parallel", args.jobs)
    if os.name == "nt":
        for dll in ("opengl32.dll", "libglapi.dll", "libgallium_wgl.dll"):
            src = args.conformance.parent / dll
            if src.exists():
                for directory in {p.parent for p in build.rglob("*.exe")}:
                    shutil.copyfile(src, directory / dll)

    # An empty sampler is silent. The render below gives it a real sample.
    skip = ["^host-smoke-"] if case == "sampler" else []
    if reuse:
        # These exercise the same framework in every export. Still package,
        # load and check each product, including its dependency patches.
        skip.append("^(bin2c|sanitizer-config|new-product|patched-source|framework-update|"
                    "dsp-tests|probe-audio-tests)$")
    if os.environ.get("SUPPLE_EDITOR_PROBE_TEST") != "1":
        skip.append(args.on_screen)
    run(args.ctest, "--test-dir", build, "--output-on-failure", "-j", args.jobs,
        *(["-E", "|".join(skip)] if skip else []))
    return build / "plugins" / (name + ".clap")


def install(script, work):
    folder = work / "scripts" / script.stem
    folder.mkdir(parents=True)
    shutil.copyfile(script, folder / script.name)


def patches(execute, plugin, path):
    names = [p["name"] for p in execute("preset.list", path, plugin=plugin, source="factory")["presets"]]
    steps = [{"command": "plugin.load", "args": {"plugin": plugin}, "as": "p"}]
    for name in names:
        steps.extend([{"command": "preset.load", "args": {"instance": "${p.instance}", "name": name, "source": "factory"}},
                      {"command": "patch.get", "args": {"instance": "${p.instance}", "detail": "full"}}])
    results = execute("batch", path, steps=steps)["results"]
    return names, [step["patch"] for step in results[2::2]]


def render_args(execute, root, case, instrument, player):
    params = {"tilt": 4.5, "pivot": 700, "output": -2} if case == "library-tilt" else {}
    patch = {"params": params}
    if case in ("sampler", "reverb"):
        fixtures = root / "fixtures"
        install(EXAMPLES / "gain.cpp", fixtures)
        if case == "sampler":
            signal, key, params = "sine", "sample", {"root": 60, "release": 20, "level": -6}
        else:
            signal, key, params = "impulse", "room", {"mix": 100, "predelay": 0}
        asset = execute("dsp.test", player, fixtures, script="gain", signals=[signal],
                        frequency_hz=220, seconds=0.5, save=True)["signals"][0]["path"]
        patch = {"params": params, "properties": {key: asset}}
    args = dict(save=True, seconds=1, signals=["sine", "sweep", "impulse", "noise", "silence"], patch=patch)
    if instrument:
        args.update(signals=["notes", "silence"], notes=[
            dict(key=60, velocity=0.8, start_s=0.013, length_s=0.4),
            dict(key=67, velocity=0.6, start_s=0.303, length_s=0.4)])
    if case == "compressor":
        args.update(level_db=-30, sidechain=dict(signal="sine", level_db=-6, start_s=0.25, length_s=0.5))
    return args


def audio(result, case, signals):
    if [s["signal"] for s in result["signals"]] != signals:
        raise ValueError(f"{case}: unexpected signals in {result}")
    for item in result["signals"]:
        name, path = item["signal"], item["path"]
        wav = Path(path).read_bytes()
        # The canonical 48 kHz stereo float32 header and at least one second of complete frames.
        layout = bytes.fromhex("57415645666d7420100000000300020080bb000000dc05000800200064617461")
        size = len(wav) - 44
        if (wav[:4] != b"RIFF" or wav[8:40] != layout or int.from_bytes(wav[40:44], "little") != size
                or size % 8 or size < 48000 * 8):
            raise ValueError(f"{path}: invalid or truncated render")
        if (case, name) in (("sampler", "notes"), ("reverb", "impulse")) and item["peak_dbfs"] < -100:
            raise ValueError(f"{path}: loaded audio file is inaudible")
        if case == "compressor" and name == "sine" and item["sidechain"]["gain_change_db"] > -3:
            raise ValueError(f"{path}: timed key did not duck the main sine")
        yield wav


def check(args, case, script):
    root = args.work / case
    work, home = root / "workdir", root / "home"
    home.mkdir(parents=True)
    env = dict(os.environ, HOME=str(home), USERPROFILE=str(home),
               APPDATA=str(home / "config"), LOCALAPPDATA=str(home / "local"))
    install(script, work)

    def execute(command, path=None, folder_path=work, **kwargs):
        request = json.dumps(dict(command=command, args=kwargs))
        option = ["--plugin-path", path] if path else []
        return json.loads(run(args.sandbox, "exec", request, "--workdir", folder_path, *option, env=env))

    name = script.stem
    instrument = execute("dsp.check", name=name)["plugin"]["kind"] == "instrument"
    source = execute("dsp.export", script=name, format="source", folder=str(root / "project"))
    plugin = source["id"]
    binary = execute("dsp.export", args.player, script=name, folder=str(root / "player-export"))["path"]
    if sys.platform == "darwin":
        run("/usr/bin/codesign", "--verify", "--strict", binary)
    exports = {"binary": binary}
    # Exercise distinct native interfaces by default. The full set builds a
    # standalone project for every example, including the second tilt script.
    if case in ("library-tilt", "sampler", "reverb", "compressor") or os.environ.get("SUPPLE_TESTS_FULL") == "1":
        exports["native"] = build_project(args, root, case, source["name"])

    expected = patches(execute, plugin, args.player)
    if name == "tilt":
        names, values = expected
        if names != ["Flat", "Warm", "Air"] or values[1]["params"] != {"tilt": -3, "pivot": 800, "output": 0}:
            raise ValueError(f"{case}: bad factory patches {expected}")
    options = render_args(execute, root, case, instrument, args.player)
    reference = list(audio(execute("dsp.test", args.player, script=name, **options), case, options["signals"]))
    for mode, path in exports.items():
        run(args.conformance, path, plugin, env=dict(env, SUPPLE_SCRIPT_LIBRARY=str(work / "scripts")))
        if patches(execute, plugin, path) != expected:
            raise ValueError(f"{case}: {mode} factory patches differ from the player's")
        rendered = execute("dsp.test", path, root / mode, plugin=plugin, **options)
        for signal, original, exported in zip(options["signals"], reference, audio(rendered, case, options["signals"])):
            if original != exported:
                raise ValueError(f"{case}: {mode} {signal} differs from player")
    print(f"{case}: matched {', '.join(exports)}", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ("cmake", "ctest", "cc", "cxx", "config", "on_screen", "jobs", "toolchain", "architectures", "deployment"):
        parser.add_argument("--" + key, required=True)
    for key in ("sandbox", "conformance", "work", "player", "kit"):
        parser.add_argument("--" + key, required=True, type=Path)
    options = parser.parse_args()
    scripts = sorted(EXAMPLES.glob("*.cpp"))
    if not scripts:
        raise ValueError(f"No scripts in {EXAMPLES}")
    options.work.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=options.work.resolve()) as folder:
        options.work = Path(folder)
        for example in scripts:
            check(options, example.stem, example)
        check(options, "library-tilt", SUITE / "player/test/library/tilt/tilt.cpp")
