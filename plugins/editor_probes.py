# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Exercise the native editors in their host windows."""

import os
from pathlib import Path
import re
import subprocess
import sys

plugins = Path(__file__).resolve().parent
tools = plugins / "common" / "tools"
overlap = plugins / "template" / "framework" / "test" / "x11_overlap_test.sh"


def run(args):
    # CMake's execute_process launches Windows children hidden, overriding
    # the first ShowWindow in the probe. Start the actual host directly.
    result = subprocess.run(args)
    if result.returncode:
        sys.exit(result.returncode)


def mac_editor(probe, plugin, name, full):
    if full:
        run(["bash", tools / "clap_probe_mac.sh", name, plugin, probe])
        return

    # Reopen on a fresh parent, then resize it. The Cocoa host independently
    # checks the realized native view against the size reported by CLAP.
    result = subprocess.run([probe, plugin, "400", "--reopen", "--resize"],
                            stdout=subprocess.PIPE, text=True, timeout=120)
    print(result.stdout, end="")
    if result.returncode:
        sys.exit(result.returncode)
    for check in (r"^gui: create=1 parent=1 show=1", r"^reopen: create=1 parent=1 show=1",
                  r"^realized: .* matches=1$", r"^resize: .* set_size=1$",
                  r"^resized: .* matches=1$", r"\((audio|note) path is live\)"):
        if not re.search(check, result.stdout, re.MULTILINE):
            sys.exit(f"{name}: missing probe result {check}")


if sys.platform != "darwin" and os.environ.get("SUPPLE_EDITOR_PROBE_TEST") != "1":
    print("editor probes skipped: set SUPPLE_EDITOR_PROBE_TEST=1 to use this screen")
    sys.exit(77)

probe, plugin, name, extra = sys.argv[1:]
full = extra == "ON" or os.environ.get("SUPPLE_TESTS_FULL") == "1"
if sys.platform == "darwin":
    mac_editor(probe, plugin, name, full)
else:
    run([probe, plugin, name + "-probe.ppm"])
    if full and sys.platform == "win32":
        run([probe, plugin, name + "-no-timer.ppm", "--no-host-timer"])
    elif full:
        run(["bash", overlap, probe, plugin, name + "-overlap"])
