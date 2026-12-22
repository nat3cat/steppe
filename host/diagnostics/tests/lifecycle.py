#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (c) 2026 Supple Audio
# What a run leaves behind for each way it can end: the fixture program ends as told, and a
# second one, which starts later, makes the report.
import contextlib, json, os, pathlib, re, shutil, signal, subprocess, sys, tempfile, traceback

binary = sys.argv[1]
sanitized = len(sys.argv) > 2 and bool(sys.argv[2])
windows, mac = os.name == "nt", sys.platform == "darwin"
# Every section runs even if an earlier one failed, and all failures are reported at the end: a
# run on a platform nobody can try locally should answer as many questions as it can.
failures = []
folders = tempfile.TemporaryDirectory(prefix="diagnostics-fixtures-")


@contextlib.contextmanager
def check(name):
    try:
        yield
    except Exception:
        failures.append(name)
        print("FAILED: " + name, file=sys.stderr)
        traceback.print_exc()


def folder(name):
    return pathlib.Path(folders.name) / name / "app" / "diagnostics"


def run(mode, *arguments, name=None, **options):
    options.setdefault("input", b"")
    return subprocess.run([binary, str(folder(name or mode)), mode, *arguments],
                          capture_output=True, timeout=60, **options)


def read(name):
    # The reader a later start is: how many of each kind it lists, and the reports themselves.
    listed = subprocess.run([binary, str(folder(name)), "read"], capture_output=True, timeout=60)
    assert listed.returncode == 0, listed
    words = listed.stdout.split()
    counts = {words[i].decode(): int(words[i + 1]) for i in range(0, len(words), 2)}
    texts = [p.read_text() for p in sorted(folder(name).glob("*.json"))]
    assert len(texts) == counts["reports"] and counts["ignored"] == 0, (counts, texts)
    return counts, texts


def report_of(name):
    counts, texts = read(name)
    assert counts == {"reports": 1, "unreported": 0, "live": 0, "ignored": 0}, counts
    assert not list(folder(name).glob("*.run")), "the run file is still there"
    report = json.loads(texts[0])
    assert report["schema"] == "supple.crash-report/1.0", report
    assert report["complete"] is False
    # Nothing of the machine or the user: no path, no address, no process or thread id.
    for forbidden in ("private-project-sentinel", str(folder(name)), "\"tid\"", "\"pid\"",
                      "registers", "\"cell\"", "\"generation\"", "/Users", "/home", ".dll", ".exe"):
        assert forbidden not in texts[0], forbidden
    return report


CAUSES = {"abort": 4, "terminate": 3, "teardown": 4}
faults = ("fault", "thread-fault", "stack", "concurrent")

for mode, code in (("normal", 7), ("negative-return", 0xffffffff if windows else 255),
                   ("handled", 0)):
    with check(mode):
        ended = run(mode)
        assert ended.returncode == code, ended
        assert not list(folder(mode).iterdir()), "an orderly end left something"
with check("echo"):
    ended = run("echo", 'argument with spaces " and slash\\', input=b"private-project-sentinel\n")
    assert ended.returncode == 0 and ended.stdout == b"private-project-sentinel\n", ended
    assert not list(folder("echo").iterdir())

for mode in ("abort", "terminate", "teardown") + faults:
    with check(mode):
        ended = run(mode)
        assert ended.returncode != 0, ended
        # Nothing was there to make a report yet: the run left its record.
        assert not list(folder(mode).glob("*.json")) and len(list(folder(mode).glob("*.run"))) == 1
        report = report_of(mode)
        if sanitized:  # the sanitizer's own report is the better one
            assert report["kind"] == "unexpected_exit" and report["cause"] == 0, report
            continue
        assert report["kind"] == "crash" and report["native_fatal_status"] is True, report
        assert report["cause"] == CAUSES.get(mode, 2 if windows else 1), report
        if windows and mode in ("abort", "teardown"):  # an NT status, as every code of a report
            assert report["code"] == 0xc0000409, report
        # abort() is a signal on POSIX, with the registers it was raised with.
        registers = mode in faults or (not windows and mode in ("abort", "teardown"))
        assert report["terminal_context"] is registers, report
        thread = report["threads"][0]
        assert thread["role"] == "fault" and thread["state"] == "walked", thread
        expected = {"thread-fault": "recorder", "concurrent": "audio_background"}
        # A thread is no longer registered once its thread-local objects are gone.
        role = None if mode == "teardown" else expected.get(mode, "model")
        assert thread.get("registered") == role, thread
        assert [t["ordinal"] for t in report["threads"]] == list(range(len(report["threads"])))
        frames = thread["frames"]
        assert 2 <= len(frames) <= 128, frames
        assert not frames[0]["return"] and all(f["return"] for f in frames[1:]), frames
        inside = [f for f in frames if f["module"] is not None]
        assert inside and all(re.fullmatch("0x[0-9a-f]+", f["offset"]) for f in inside), frames
        form = "pe" if windows else "macho" if mac else "elf"
        assert all(m["format"] == form for m in report["modules"]), report["modules"]
        assert any(m["id"] for m in report["modules"]), report["modules"]
        assert report["attribution"] == {"confidence": "unknown", "plugin": None}, report

# Ends no handler sees: the record says when the run began and what it had loaded, no more.
for mode in ("killed", "exit", "hard-exit") + (("failfast",) if windows else ()):
    with check(mode):
        assert run(mode).returncode != 0
        report = report_of(mode)
        assert report["kind"] == "unexpected_exit" and report["cause"] == 0, report
        assert report["threads"] == [] and not report["terminal_context"], report
        assert any("without describing it" in u for u in report["unavailable"]), report

with check("the names of the functions are found with the program's own symbols"):
    if not sanitized and (os.environ.get("LLVM_SYMBOLIZER") or shutil.which("llvm-symbolizer")):
        run("fault", name="symbols")
        report_of("symbols")
        report, = folder("symbols").glob("*.json")
        tool = pathlib.Path(__file__).parents[3] / "tools" / "crash-symbols" / "resolve.py"
        named = subprocess.run([sys.executable, str(tool), "--symbols", binary, str(report)],
                               capture_output=True, text=True, timeout=60)
        assert named.returncode == 0 and re.search(r"#0 .*actualFault", named.stdout), named
    else:
        print("not checked: naming functions needs llvm-symbolizer and no sanitizer")

with check("frames do not depend on where the system loaded the program"):
    if not sanitized:
        def offsets(name):
            run("fault", name=name)
            report = report_of(name)
            ids = [m["id"] for m in report["modules"]]
            return [(ids[f["module"]], f["offset"]) for f in report["threads"][0]["frames"]
                    if f["module"] is not None and ids[f["module"]]]
        assert offsets("fault-once") == offsets("fault-again")

# The program's own terminate handler runs after the record is written, whether std::terminate
# was called or an exception nobody caught led to it (on Windows that exception first meets the
# top-level filter, which must leave it to the runtime).
for mode in ("prior-terminate", "prior-terminate-throw"):
    with check(mode):
        ended = run(mode)
        assert ended.returncode == 44 and b"prior terminate handler" in ended.stderr, ended
        assert report_of(mode)["cause"] == (0 if sanitized else 3)

# An exception out of a thread's body reaches std::terminate on that thread. The MSVC runtime
# keeps the terminate handler per thread: one that registered has ours; one that did not may say
# abort instead.
for mode in ("thread-throw", "raw-thread-throw", "thread-throw-registered",
             "raw-thread-throw-registered"):
    with check(mode):
        assert run(mode).returncode != 0
        cause = report_of(mode)["cause"]
        allowed = (0,) if sanitized else \
            (3, 4) if windows and not mode.endswith("registered") else (3,)
        assert cause in allowed, cause

if windows and not sanitized:
    # A top-level filter already in place must not stop ours, and still runs after it; one that
    # asks to resume the faulting code is not obeyed; and the code the runtime gives a C++
    # exception, raised by hand, is a fault like any other.
    for mode in ("prior-filter", "prior-filter-resume", "prior-filter-cpp-code"):
        with check(mode):
            ended = run(mode)
            assert ended.returncode != 0 and b"prior filter ran" in ended.stderr, ended
            assert b"resumed after the fault" not in ended.stderr, ended
            report = report_of(mode)
            assert report["cause"] == 2 and report["terminal_context"], report

with check("a run reports three deaths of bridges, and none twice"):
    deaths = [("Verb", 11), ("Verb", 11), ("Verb", 11), ("Verb", 11),  # one that dies every time
              ("Gate", 6), ("Verb", 6), ("Gate", 6),
              ("Echo", 11)]  # past the limit
    ended = run("bridges", *(str(word) for death in deaths for word in death))
    assert ended.returncode == 0, ended
    assert ended.stdout.split() == [b"report", b"none", b"none", b"none", b"report", b"report",
                                    b"none", b"none"], ended.stdout
    _, texts = read("bridges")
    said = sorted((r["plugins"][0]["name"], r["code"]) for r in map(json.loads, texts))
    assert said == [("Gate", 6), ("Verb", 6), ("Verb", 11)], said

with check("a run that is alive is not reported, and one that is killed is"):
    alive = subprocess.Popen([binary, str(folder("alive")), "echo",
                              'argument with spaces " and slash\\'], stdin=subprocess.PIPE,
                             stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    try:
        alive.stdin.write(b"x")
        alive.stdin.flush()
        assert alive.stdout.read(1) == b"x"  # it runs
        counts, _ = read("alive")
        assert counts == {"reports": 0, "unreported": 0, "live": 1, "ignored": 0}, counts
    finally:
        alive.kill()
        alive.communicate()
    assert report_of("alive")["kind"] == "unexpected_exit"

# Asked to stop, a program that does not handle that ends at once, and has not failed.
stops = [signal.CTRL_BREAK_EVENT] if windows else [signal.SIGHUP, signal.SIGINT, signal.SIGTERM]
for stop in stops:
    with check("a run that is asked to stop leaves nothing: " + stop.name):
        asked = subprocess.Popen(
            [binary, str(folder(stop.name)), "echo", 'argument with spaces " and slash\\'],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
            creationflags=subprocess.CREATE_NEW_PROCESS_GROUP if windows else 0,
            # A shell starts its background jobs with SIGINT ignored, and children inherit that.
            preexec_fn=None if windows else lambda: signal.signal(stop, signal.SIG_DFL))
        asked.stdin.write(b"x")
        asked.stdin.flush()
        assert asked.stdout.read(1) == b"x"  # it runs
        assert len(list(folder(stop.name).glob("*.run"))) == 1
        asked.send_signal(stop)
        asked.wait(timeout=60)
        asked.communicate()
        assert asked.returncode == (0xc000013a if windows else -stop), asked.returncode
        assert not list(folder(stop.name).iterdir()), "it left something"

if not windows:
    with check("a run is over when nothing it forked has its file any more"):
        held = subprocess.Popen([binary, str(folder("fork")), "fork"], stdin=subprocess.PIPE,
                                stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        helper = int(held.stdout.readline())
        try:
            assert held.wait(timeout=60) == 31
            counts, _ = read("fork")
            assert counts["live"] == 1 and counts["reports"] == 0, counts
        finally:
            held.stdin.write(b"release")
            held.stdin.close()
            held.stdout.close()
            held.stderr.close()
        while True:  # it goes on its own once released
            try:
                os.kill(helper, 0)
            except ProcessLookupError:
                break
        assert report_of("fork")["kind"] == "unexpected_exit"
    with check("a folder that cannot be used does not stop the program"):
        folder("unusable").parent.mkdir(parents=True)
        folder("unusable").write_text("a file")
        ended = run("normal", name="unusable")
        assert ended.returncode == 7 and b"crash reports are unavailable" in ended.stderr, ended

# The plug-ins the run had announced, with strings that must arrive bounded and clean, and the
# one whose entry the failing thread was in.
for mode, state, entry in (("inventory-process", "active", "process"),
                           ("inventory-state", "active", "state"),
                           ("inventory-constructor", "loading", "create"),
                           ("inventory-other", "active", "params")):
    with check(mode):
        assert run(mode).returncode != 0
        report = report_of(mode)
        retired, live = report["plugins"]
        assert [retired["id"], live["id"]] == [1, 2], report["plugins"]
        assert retired["state"] == "destroyed" and retired["name"] == "Retired Canary", retired
        assert live["state"] == state, live
        assert (live["kind"], live["origin"], live["mode"]) == ("clap", "foreign", "in_process")
        # Bounded (64 bytes) and clean: a control character became "?", the vendor was cut.
        assert live["name"] == "Canary Reverb?[31m" and live["vendor"] == "V" * 64, live
        assert live["version"] == "1.0??" and live["plugin_id"] == "com.canary.reverb", live
        assert all(n == 0 for n in report["dropped"].values()), report["dropped"]
        if sanitized:
            continue
        thread = report["threads"][0]
        assert thread["entry"] == entry, thread
        executing = [{"entry": entry, "thread": 0, "match": "thread"}]
        if mode == "inventory-other":
            other = [t["ordinal"] for t in report["threads"][1:] if t.get("entry") == "process"]
            assert len(other) == 1, report["threads"]
            executing.append({"entry": "process", "thread": other[0], "match": "other_thread"})
        assert live["executing"] == executing and "executing" not in retired, live
        # The binary the plug-in came from is the one the fault is in.
        module = report["modules"][thread["frames"][0]["module"]]
        assert live["build"] == module, (live, module)
        assert report["attribution"] == {"confidence": "fault_in_image", "plugin": 2}, report

# The last commands, through a real dispatcher: by name, never with an argument.
before = [("fixture.fine", "ui", "ended"), ("fixture.note-secret", "script", "ended")]
for mode, after in (("commands-real", [("fixture.crash", "agent", "begun")]),
                    ("commands-batch", [("batch", "rpc", "begun"), ("fixture.fine", "rpc", "ended"),
                                        ("fixture.crash", "rpc", "begun")]),
                    ("commands-other", [])):
    with check(mode):
        assert run(mode).returncode != 0
        report = report_of(mode)
        if sanitized:
            continue
        commands = report["commands"]
        assert [(c["name"], c["origin"], c["state"]) for c in commands] == before + after, commands
        assert [c["seq"] for c in commands] == sorted(c["seq"] for c in commands), commands
        # No plug-in is involved: what the model had been doing is all there is to go on.
        assert report["attribution"] == {"confidence": "recent_command", "plugin": None}, report
        assert report["dropped"]["commands"] == (1 if mode == "commands-other" else 0), report
        assert "canary" not in json.dumps(report) and "no-such-command" not in json.dumps(report)

folders.cleanup()
if failures:
    print("%d section(s) failed: %s" % (len(failures), ", ".join(failures)), file=sys.stderr)
    sys.exit(1)
print("diagnostics lifecycle passed")
