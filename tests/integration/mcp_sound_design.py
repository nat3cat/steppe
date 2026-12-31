#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""An agent shapes a sound in the sandbox: describe, patch, render, measure, compare and
optimize Sundog, straight from the sandbox and again through the socket proxy.

  mcp_sound_design.py <sandbox> <proxy> <Sundog.clap>
"""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

from mcp_stdio import session, wait_for_socket
from processes import stop

PAD = {
    "schema": "supple.sundog-patch/1.0",
    "name": "Pad",
    "params": {
        "mode": "low_pass", "cutoff": "900 Hz", "depth": "+0 oct",
        "attack": "80 ms", "release": "200 ms",
        "rise": "100 ms", "fall": "400 ms", "hold": "0 %",
    },
}
BRIGHTER = {
    "params": {"cutoff": "1.4 kHz", "depth": "+2 oct"},
    "routes": {"velocity>cutoff": {"amount": "+1 oct"}},
}
PHRASE = {"seconds": 2.0, "tail_s": 0.3}
NOTES = "1: C3:h E3:q G3:q"
PROFILE = {
    "schema": "supple.analysis-profile/1.0",
    "targets": {"spectral.centroid_hz.median": {"target": 1500, "tolerance": 100}},
}


def design(mcp, synth):
    assert "patch.merge" in json.dumps(mcp.call("describe", {"command": "patch.merge"}))
    loaded = mcp.call("plugin_load", {"plugin": str(synth)})
    instance = loaded["instance"]
    assert loaded["semantic"], loaded
    details = mcp.call("plugin_describe", {"instance": instance, "detail": "summary"})
    assert details["patch_type"] == PAD["schema"] and "cutoff" in json.dumps(details), details

    def render(name):
        made = mcp.call("render", {"notation": NOTES, "name": name, "analyze": "summary", **PHRASE})
        assert Path(made["path"]).is_file() and made["peak_dbfs"] > -100 and made["analysis"], made
        return made["render"]

    def merge(patch):
        return mcp.call("patch_merge", {"instance": instance, "patch": patch})

    assert mcp.call("patch_set", {"instance": instance, "patch": PAD})["description"]
    first = render("pad")
    assert merge(BRIGHTER)["changed"]
    second = render("brighter")
    compared = mcp.call("compare", {"reference": first, "test": second})
    assert compared["ltas_rms_db"] > 0, compared

    job = mcp.call("optimize_start", {
        "instance": instance, "params": ["cutoff"], "target": {"profile": PROFILE},
        "phrase": NOTES, "evaluations": 20, "max_seconds": 120, "seed": 2, **PHRASE})["job"]
    done = mcp.exec("job.wait", {"job": job, "timeout_s": 120})
    assert done["status"] == "done", done
    result = done["result"]
    assert result["loss"]["best"] <= result["loss"]["initial"] and result["applied"] is False, result
    merge(result["patch"])
    third = render("optimized")
    assert len({first, second, third}) == 3
    measured = mcp.call("analyze", {"source": third, "detail": "standard"})["report"]
    assert abs(measured["spectral"]["centroid_hz"]["median"] - 1500) <= 100, measured


def main():
    sandbox, proxy, synth = map(Path, sys.argv[1:])
    with tempfile.TemporaryDirectory(prefix="supple-sound-") as root:
        options = ["--workdir", root, "--plugin-path", synth.parent]
        with session([sandbox, "--mcp", *options], "sound-design", timeout=240) as mcp:
            design(mcp, synth)
        socket = Path(root) / "control.sock"
        server = subprocess.Popen([sandbox, "serve", "--socket", socket, *options],
                                  stdout=subprocess.DEVNULL, stderr=subprocess.PIPE)
        try:
            wait_for_socket(server, socket, 400, "socket server")
            with session([proxy, "--socket", socket], "sound-design", timeout=240) as mcp:
                design(mcp, synth)
        finally:
            stop(server)
        if os.name != "nt":  # Windows ends the server without its cleanup
            assert not socket.exists(), "the socket server left its socket"
    print("MCP sound design: the same session over stdio and the socket proxy")


if __name__ == "__main__":
    main()
