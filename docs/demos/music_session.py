# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Supple Audio
"""Build a portable session over MCP, close the engine and check it in a fresh one."""
from __future__ import annotations

import argparse
from contextlib import contextmanager
from pathlib import Path
import os
import sys
import tempfile

HERE = Path(__file__).resolve().parent
sys.dont_write_bytecode = True
sys.path.insert(0, str(HERE.parents[1] / "tests/integration"))
from mcp_stdio import Connection, mirrored, spawn
from processes import remove_tree, stop


@contextmanager
def temporary(parent=None):
    # The helper retries cleanup on Windows while a child releases its files.
    path = Path(tempfile.mkdtemp(dir=parent))
    try:
        yield path
    finally:
        remove_tree(path)


@contextmanager
def session(engine: Path, path: Path, *, create: bool, plugin_path: Path | None = None):
    with temporary() as folder:
        env = os.environ.copy()
        for key in ("HOME", "USERPROFILE", "LOCALAPPDATA", "APPDATA", "XDG_CONFIG_HOME",
                    "XDG_DATA_HOME", "XDG_STATE_HOME", "XDG_CACHE_HOME", "XDG_RUNTIME_DIR"):
            directory = folder / key
            directory.mkdir(mode=0o700)
            env[key] = str(directory)
        args = [engine, "--mcp", "--workdir", folder]
        if plugin_path is not None:
            args.extend(["--plugin-path", plugin_path])
        server = spawn(args, env=env)
        try:
            client = Connection(server, 240)
            client.initialize(path.stem)
            client.tool("project_save" if create else "project_open", {"path": str(path)})

            def command(name, /, **args):
                method = "query" if name == "music.get" else "exec"
                result = mirrored(client.tool(method, dict(command=name, args=args)))
                return result.get("result", result)

            yield command
            client.close()
        finally:
            stop(server, timeout=5, graceful=False)


def script_player(engine: Path) -> Path:
    """Keep plug-in discovery in the demo engine's own build tree."""
    for parent in engine.parents:
        player = parent / "plugins/clap/Script Player.clap"
        if player.exists():
            return player
    raise FileNotFoundError("Build Script Player alongside the engine first")


def build_demo(slug, write_and_check, description):
    parser = argparse.ArgumentParser(description=description)
    parser.add_argument("engine", type=Path, help="path to the headless engine")
    parser.add_argument("output", nargs="?", type=Path, help="new project folder")
    args = parser.parse_args()
    engine = args.engine.resolve(strict=True)

    def build(folder: Path):
        write_and_check(engine, folder / f"{slug}.json")

    if args.output:
        output = args.output.absolute()
        if output.exists():
            parser.error(f"choose a new folder, {output} already exists")
        output.parent.mkdir(parents=True, exist_ok=True)
        # Verify the entire session before publishing it. A failed run can be retried.
        with temporary(output.parent) as folder:
            build(folder)
            if output.exists():
                parser.error(f"choose a new folder, {output} already exists")
            folder.rename(output)
        print(output / f"{slug}.json")
        for audio in sorted(output.glob("*.wav")):
            print(audio)
    else:
        with temporary() as folder:
            build(folder)
