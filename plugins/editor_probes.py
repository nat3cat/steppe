# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""Run an editor on the CI display, or opt in locally with SUPPLE_EDITOR_PROBE_TEST=1."""

import os
from pathlib import Path
import subprocess
import sys


def run(args):
    # CMake's execute_process launches Windows children hidden, overriding
    # the first ShowWindow in the probe. Start the actual host directly.
    result = subprocess.run(args)
    if result.returncode:
        sys.exit(result.returncode)


if os.environ.get("SUPPLE_EDITOR_PROBE_TEST") != "1":
    print("editor probes skipped: set SUPPLE_EDITOR_PROBE_TEST=1 to use this screen")
    sys.exit(77)

if sys.argv[1] == "stock":
    probe, plugin, name, extra = sys.argv[2:]
    run([probe, plugin, name + "-probe.ppm"])
    if extra == "ON" or os.environ.get("SUPPLE_TESTS_FULL") == "1":
        if sys.platform == "win32":
            run([probe, plugin, name + "-no-timer.ppm", "--no-host-timer"])
        else:
            overlap = Path(__file__).parent / "template/framework/test/x11_overlap_test.sh"
            run(["bash", overlap, probe, plugin, name + "-overlap"])
else:
    # The standalone player owns its own CTest tree.
    run(sys.argv[1:])
