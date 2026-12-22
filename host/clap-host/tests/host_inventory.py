#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Supple Audio
# The crash reports of a program that hosts plug-ins, from the real host and the real bridge:
# which plug-ins they list and which one they point at.
#   host_inventory.py <fixture> <reader> [sanitizer]
# <reader> is the diagnostics fixture, whose `read` mode is the reader a later start is.
import json, pathlib, subprocess, sys, tempfile, time, traceback
from concurrent.futures import ThreadPoolExecutor

binary, reader = sys.argv[1:3]
sanitized = len(sys.argv) > 3 and bool(sys.argv[3])
posix = sys.platform != "win32"
CRASH, GAIN = "com.suppleaudio.test.crash", "com.suppleaudio.test.gain"
# A bad address is SIGSEGV or, on some systems, SIGBUS. A Windows status is an NT status.
FAULTS = (10, 11) if posix else (0xc0000005, 0xc0000005 - 2**32)


def run(*arguments):
    # The reports a run leaves: its own, and those of its bridges by incident.
    with tempfile.TemporaryDirectory(prefix="host-inventory-") as folder:
        root = pathlib.Path(folder) / "app" / "diagnostics"
        ended = subprocess.run([binary, str(root), *map(str, arguments)], capture_output=True,
                               timeout=180)
        assert ended.returncode != 0, ended  # it faults at the end
        while True:  # a bridge outlives its host for a moment
            listed = subprocess.run([reader, str(root), "read"], capture_output=True, timeout=60)
            words = listed.stdout.split()
            counts = dict(zip(words[::2], map(int, words[1::2])))
            if counts[b"live"] == 0:
                break
            time.sleep(0.01)
        assert counts[b"unreported"] == 0 and counts[b"ignored"] == 0, counts
        texts = [p.read_text() for p in root.glob("*.json")]
        assert not list(root.glob("*.run"))
        for text in texts:  # no path of a plug-in, and no address of one
            assert "test-fixtures" not in text and str(pathlib.Path(binary).parent) not in text
        reports = [json.loads(text) for text in texts]
        own = [r for r in reports if r["role"] == "fixture"]
        assert len(own) == 1, (reports, ended.stderr)
        named = [line.split()[3] for line in ended.stdout.decode().splitlines()]
        return own[0], {r["incident"]: r for r in reports if r["role"] == "bridge"}, named


def plugins(report, plugin_id):
    return [p for p in report["plugins"] if p.get("plugin_id") == plugin_id]


def loaded():
    report, bridges, _ = run("loaded")
    assert not bridges
    live = [p for p in report["plugins"] if p["state"] != "destroyed"]
    # The library both instances came from, and the two alive at the fault: one activated, one only
    # created. The one made and dropped is listed as destroyed.
    assert sorted((p["kind"], p["state"], p.get("plugin_id")) for p in live) == [
        ("clap", "active", GAIN), ("clap", "inactive", CRASH), ("clap_library", "active", None)
    ], live
    assert any(p["state"] == "destroyed" for p in plugins(report, GAIN)), report["plugins"]
    for p in report["plugins"]:
        assert p["origin"] == "foreign" and p["mode"] == "in_process", p
        assert p["kind"] != "clap" or (p.get("name") and p.get("vendor")), p
    assert len({p["build"]["id"] for p in live}) == 1, live
    assert all(n == 0 for n in report["dropped"].values()), report["dropped"]
    if not sanitized:
        # The fault is in the program, not in a plug-in, and no thread is inside one.
        assert report["attribution"] == {"confidence": "unknown", "plugin": None}, report
        assert live[0]["build"] not in report["modules"], report["modules"]


def killed():
    # A host that dies takes its bridges with it: no word of them but in its own report.
    report, bridges, _ = run("killed")
    assert not bridges, bridges
    member, = plugins(report, GAIN)
    assert member["mode"] == "bridged" and member["bridge"] == 1 and "build" not in member, member


def hung():
    # The host ends a bridge that hangs: its own doing, and no report.
    _, bridges, named = run("bridged", 2)
    assert not bridges and named == ["none"], (bridges, named)


# Every way a plug-in can end its bridge: the mode, how certain the report is, the role of the
# thread it failed on, the entry it was in, and the native status. abort() and std::terminate
# end a Windows bridge with a fast-fail's status, a stack overflow with its own.
FAST_FAIL = (0xc0000409, 0xc0000409 - 2**32)
ENDS = [(4, "fault_in_image", "bridge_audio", "process", FAULTS),
        (8, "fault_in_image", None, None, FAULTS),  # a thread of the plug-in's own
        (5, "fault_in_image", "bridge_control", "destroy", FAULTS),
        (1, "active_token", "bridge_audio", "process", (11,) if posix else FAULTS),  # raise()
        (6, "active_token", "bridge_audio", "process", (6,) if posix else FAST_FAIL),  # abort()
        (9, "active_token", "bridge_audio", "process", (6,) if posix else FAST_FAIL),  # terminate
        # A stack overflow. The guard page may be hit in the system's stack probe, called from the
        # plug-in, on macOS and Windows.
        (7, None, "bridge_audio", None,
         FAULTS if posix else (0xc00000fd, 0xc00000fd - 2**32))]


def bridged(end):
    mode, level, registered, entry, codes = end
    report, bridges, named = run("bridged", mode)
    (incident, bridge), = bridges.items()
    if mode != 5:
        assert named == [incident], (named, incident)  # the host can name the report
    label = (mode, bridge)
    assert bridge["kind"] == "bridge_exit" and bridge["capture"] == "bridge" and bridge["native_fatal_status"] is True, label
    assert bridge["commands"] == [] and bridge["complete"] is False, label
    thread = bridge["threads"][0]
    assert thread["role"] == "fault" and thread["state"] == "walked" and thread["frames"], label
    assert thread.get("registered") == registered, label
    if entry:
        assert thread.get("entry") == entry, label
    member, = [p for p in plugins(bridge, CRASH) if p["state"] != "destroyed"]
    assert member["mode"] == "in_process", label  # where the bridge stands
    assert bridge["attribution"]["plugin"] == member["id"], label
    if level is None:
        assert bridge["attribution"]["confidence"] in ("fault_in_image", "active_token"), label
        level = bridge["attribution"]["confidence"]
    assert bridge["attribution"]["confidence"] == level, label
    module = thread["frames"][0]["module"]
    inside = module is not None and bridge["modules"][module] == member["build"]
    assert inside == (level == "fault_in_image"), label
    assert bridge["code"] in codes, label
    if mode != 7:
        assert member["executing"][0]["entry"] == (entry or "process"), label
        assert member["executing"][0]["match"] == ("thread" if entry else "other_thread"), label
    # The host's own report has the plug-in too, as one of the bridge's.
    assert plugins(report, CRASH)[0]["bridge"] == 1, report["plugins"]


def shared():
    # Two plug-ins of one binary share a bridge: the one that failed is named, not the other.
    _, bridges, _ = run("shared")
    (_, bridge), = bridges.items()
    crash, gain = plugins(bridge, CRASH)[-1], plugins(bridge, GAIN)[-1]
    assert crash["build"] == gain["build"] and not gain.get("executing"), bridge["plugins"]
    assert bridge["attribution"] == {"confidence": "fault_in_image", "plugin": crash["id"]}, bridge


def repeated():
    # A plug-in that dies again and again says the same each time: one report is enough. It does
    # not keep another death from having its own.
    _, bridges, named = run("bridged", 4, 4, 4, 4, 6)
    assert named[1:4] == ["none"] * 3 and set(named[::4]) == set(bridges), (named, list(bridges))
    assert len(bridges) == 2, named


with ThreadPoolExecutor(3) as pool:
    checks = [pool.submit(loaded), pool.submit(killed), pool.submit(hung)]
    if not sanitized:  # a sanitizer ends a failing bridge with its own exit
        checks += [pool.submit(bridged, end) for end in ENDS]
        checks += [pool.submit(shared), pool.submit(repeated)]
failures = [error for error in (check.exception() for check in checks) if error]
for error in failures:
    traceback.print_exception(error)
if failures:
    sys.exit(f"{len(failures)} of {len(checks)} checks failed")
print("host inventory passed")
