# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Supple Audio
"""Play the rack, then answer it with a score built from its own gestures."""
from __future__ import annotations

import hashlib
from pathlib import Path
import shutil
import sys

HERE = Path(__file__).resolve().parent
sys.dont_write_bytecode = True
sys.path.insert(0, str(HERE.parent))
from music_session import build_demo, session


def make(engine, path):
    with session(engine, path, create=True) as run:
        run("tempo.set", points=[dict(beat=0, bpm=108)])
        rack = run("rack.add", name="Ripple Loom")
        wheel = run("module.write", name="shuttles", source=(HERE / "wheel.cpp").read_text())
        if not wheel["ok"]:
            raise AssertionError(wheel)
        source = (HERE / "reed.lua").read_text()
        wheel_id = run("module.add", rack=rack["rack"], type="local.ripple.shuttles")["module"]
        checked = run("music.module", source=source, dry_run=True)
        if checked["installed"]:
            raise AssertionError(checked)
        bend = run("music.module", source=source)
        shape = run("module.add", rack=rack["rack"], type=bend["id"])["module"]
        bend_in = shape + "." + bend["ports"]["inputs"][0]["key"]
        light = shape + "." + bend["ports"]["output"]["key"]
        run("cable.add", **{"from": wheel_id + ".light", "to": bend_in})
        voice = run("music.instrument", source=source, instrument="Reed",
                    target="rack", rack=rack["rack"])
        ports = voice["ports"]
        for src, dst in [("pitch", "pitch"), ("gate", "gate"), ("touch", "velocity")]:
            run("cable.add", **{"from": f"{wheel_id}.{src}", "to": ports["inputs"][dst]})
        for side in "lr":
            run("cable.add", **{"from": ports["outputs"]["out_" + side],
                                "to": rack["out"] + "." + side})
        run("cable.add", **{"from": light, "to": voice["knobs"]["Light"],
                            "amount": .45})
        events = run("rack.capture", link=True, rack=rack["rack"], pitch=wheel_id + ".pitch",
                     gate=wheel_id + ".gate", velocity=wheel_id + ".touch", beats=16,
                     track=run("track.add", name="Pattern")["track"])
        if events["notes"] != 34:
            raise AssertionError(events)
        # Keep control voltage out of the monitor mix.
        control = run("track.add", name="Light (control voltage)")["track"]
        run("track.set", track=control, mute=True)
        curve = run("rack.capture", link=True, rack=rack["rack"], port=light,
                    beats=16, track=control)
        answer = (HERE / "answer.lua").read_text()
        run("music.write", name="Weft", length=16, position=0, source=answer,
            track=run("track.add", name="Weft")["track"], part=events["item"], input=curve["item"])
        check_links(run)
        before = mix(run, path.parent / "Ripple Loom.wav")
        run("project.save")
        plan = run("project.collect")
        if not plan["portable"]:
            raise AssertionError(plan)
        run("project.collect", dry_run=False, expect_hash=plan["plan_hash"])
    with session(engine, path, create=False) as run:
        plan = run("music.bring")
        run("music.bring", dry_run=False, expect_hash=plan["plan_hash"])
        check_links(run)
        if mix(run) != before:
            raise AssertionError("The collected project sounds different")


def check_links(run):
    links = run("rack.capture.links")["links"]
    if len(links) != 2 or any(link["status"] != "current" for link in links):
        raise AssertionError(links)
    readers = {(reader["via"], reader["status"]) for link in links
               for reader in link["consumers"] if reader["via"].startswith("music_")}
    if readers != {("music_part", "current"), ("music_input", "current")}:
        raise AssertionError(readers)


def mix(run, copy_to=None):
    out = run("render.mix", name="Ripple", format="wav", bit_depth=32, analyze="summary",
              bounds="custom", start_beat=0, end_beat=16, tail_s=0)
    if copy_to:
        print(out["analysis"]["summary"])
        shutil.copyfile(out["path"], copy_to)
    return hashlib.sha256(Path(out["path"]).read_bytes()).hexdigest()


if __name__ == "__main__":
    build_demo("Ripple Loom", make, __doc__)
