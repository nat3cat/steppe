# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Supple Audio
"""The shared runner behind each stock plugin's plugin.<name>.response test.

Each check module beside this file (<name>.py) measures the built plugin
through the sandbox's dsp.test, and analyze on what dsp.test saved, and
states what the product must do. This file runs the sandbox in a private
home, so no user preset, setting or plug-in folder leaks into a result,
and keeps the score: every check prints what it read, a failed check does
not stop the others, and any failure fails the test. Checks are plain
comparisons rather than assert statements, so they also hold under
`python -O`.
"""

import importlib.util
import json
import math
import os
import struct
import subprocess
import sys
import tempfile
import traceback
from pathlib import Path

from light import luminance

HERE = Path(__file__).resolve().parent
PLUGINS = HERE.parent.parent  # plugins/: the products' own folders and samples

SILENT_DBFS = -150.0  # a peak at or under this is silence
SLACK = 1e-9  # readings are decimals; keep a bound that lands exactly on one


def hz_window(hz):
    """The pitch window around a nominal frequency in whole hertz: 0.3 %
    (about 5 cents) either side, widened outwards to whole hertz, as these
    checks have always read it (A4 at 440 allows 438 to 442 Hz)."""
    return math.floor(hz * 0.997), math.floor(hz * 1.003) + 1


def note(key, velocity=0.8, start=0.0, length=0.05):
    """One note for dsp.test's notes list."""
    return {"key": key, "velocity": velocity, "start_s": start, "length_s": length}


def show(value):
    """A patch or value as one compact line, for what a check names."""
    return value if isinstance(value, str) else json.dumps(value, separators=(",", ":"))


class SetupError(Exception):
    """The sandbox could not measure at all; nothing after it means anything."""


class Result(dict):
    """dsp.test's result, with its readings by short name."""

    ALIASES = {"gain": "gain_db", "thd": "thd_percent", "peak": "peak_dbfs", "rms": "rms_dbfs",
               "release": "release_ms", "pitch": "pitch_hz"}

    @property
    def sig(self):
        return self["signals"][0]

    def read(self, what, signal=0):
        """A signal's measurement (gain, thd, peak, rms, release, pitch, or its
        own name), else the plugin's meter of that name."""
        values = self["signals"][signal]
        key = self.ALIASES.get(what, what)
        return values[key] if key in values else values["meters"][what]


class Sandbox:
    """The sandbox CLI run in a private home under `work`."""

    def __init__(self, exe, work):
        self.exe = str(exe)
        self.work = Path(work)
        home = self.work / "home"
        home.mkdir(parents=True)
        env = dict(os.environ)
        # Plug-in folders named by the environment are searched first: drop
        # them, as every per-user folder now lies inside the private home.
        for name in ("CLAP_PATH", "VST3_PATH"):
            env.pop(name, None)
        env.update(HOME=str(home), USERPROFILE=str(home), APPDATA=str(home / "config"),
                   LOCALAPPDATA=str(home / "local"), XDG_CONFIG_HOME=str(home / "config"),
                   XDG_DATA_HOME=str(home / "data"), XDG_CACHE_HOME=str(home / "cache"))
        self.env = env
        self.runs = 0
        self.last = None

    def exec(self, invocation, workdir="workdir"):
        text = json.dumps(invocation)
        self.runs += 1
        done = subprocess.run([self.exe, "exec", text, "--workdir", str(self.work / workdir)],
                              env=self.env, capture_output=True, text=True, encoding="utf-8")
        self.last = (text, done.stdout)
        if done.returncode != 0:
            raise SetupError(f"sandbox exec failed ({done.returncode}) for:\n{text}\n"
                             f"stdout:\n{done.stdout}\nstderr:\n{done.stderr}")
        try:
            return json.loads(done.stdout)
        except ValueError as error:
            raise SetupError(f"sandbox exec printed no JSON ({error}) for:\n{text}\n{done.stdout}") from None


class Response:
    """What a check module works with: measurements, and the checks on them."""

    show = staticmethod(show)

    def __init__(self, sandbox, plugin):
        self.sandbox = sandbox
        self.plugin = str(plugin)
        self.checks = 0
        self.failures = []
        self._measured = {}

    # --- measuring -------------------------------------------------------

    def dsp(self, *, clean=False, allow=(), **args):
        """dsp.test of the plugin with `args`. With `clean`, any problem it
        reports fails the test, but those starting with a prefix in `allow`.
        The same arguments are measured once."""
        key = json.dumps(args, sort_keys=True)
        if key not in self._measured:
            invocation = {"command": "dsp.test", "args": {"plugin": self.plugin, **args}}
            # dsp.test saves under one name per plugin and signal: a folder
            # of its own keeps each saved render for a later analyze.
            workdir = f"saved/{len(self._measured)}" if args.get("save") else "workdir"
            self._measured[key] = Result(self.sandbox.exec(invocation, workdir))
        result = self._measured[key]
        if clean:
            found = [p for p in result.get("problems", []) if not p.startswith(tuple(allow))]
            self.ok(f"dsp.test {show(args)}: no problems", not found, show(found))
        return result

    def preview(self, pointer, **args):
        """Play an interaction through the built editor and return its parameter edits."""
        result = self.sandbox.exec({"command": "dsp.preview",
                                    "args": {"plugin": self.plugin, "seconds": 0,
                                             "pointer": pointer, **args}})
        self.ok("editor ran without errors", not result["problems"], show(result["problems"]))
        mean, peak = luminance(result["path"])
        self.ok("dark editor, including local panels", mean < 0.15 and peak < 0.60,
                f"{mean:.1%} average, {peak:.1%} in the brightest 56 px square")
        return result.get("edits", {}).get("params", {})

    def analyze(self, saved):
        """The analysis report of each saved result (a dict or list of
        dsp.test results with save on), in one sandbox run."""
        keys = list(saved) if isinstance(saved, dict) else list(range(len(saved)))
        steps = [{"command": "analyze", "args": {"source": saved[k].sig["path"]}} for k in keys]
        reports = []
        for start in range(0, len(steps), 32):  # well inside Windows' command-line length
            batch = self.sandbox.exec({"batch": {"steps": steps[start:start + 32]}})
            reports += [r["report"] for r in batch["results"]]
        out = dict(zip(keys, reports))
        return out if isinstance(saved, dict) else [out[k] for k in keys]

    def chain(self, params, render, workdir="workdir"):
        """The plugin loaded alone, these params merged, and one render with
        `render`'s args: the render's result."""
        return self._render({"params": params}, None, render, workdir)

    def _render(self, patch, preset, render, workdir="workdir"):
        step = {"command": "patch.merge", "args": {"instance": "${p.instance}", "patch": patch}}
        if preset is not None:
            step = {"command": "preset.load", "args": {"instance": "${p.instance}",
                                                       "source": "factory", "name": preset}}
        steps = [{"command": "plugin.load", "args": {"plugin": self.plugin}, "as": "p"},
                 step, {"command": "render", "args": render}]
        return self.sandbox.exec({"batch": {"steps": steps}}, workdir)["results"][2]

    def midi(self, events, params=None, *, preset=None, patch=None, ppq=500, **render):
        """Play absolute (tick, status, data...) channel messages through the host.
        The default division makes a tick one millisecond at 120 beats per minute.
        """
        track = bytearray((0, 0xff, 0x51, 3, 7, 0xa1, 0x20))
        previous = 0
        for tick, *message in events:
            delta = tick - previous
            if delta < 0 or delta >= 1 << 28:
                raise ValueError(f"Invalid delta at tick {tick}")
            encoded = [delta & 127]
            while delta >= 128:
                delta >>= 7
                encoded.append(128 | (delta & 127))
            track.extend(reversed(encoded))
            track.extend(message)
            previous = tick
        track.extend((0, 0xff, 0x2f, 0))
        path = self.sandbox.work / "performance.mid"
        path.write_bytes(struct.pack(">4sIHHH4sI", b"MThd", 6, 0, 1, ppq, b"MTrk", len(track)) + track)
        args = dict(render, midi_file=str(path))
        if sum(x is not None for x in (params, preset, patch)) > 1:
            raise ValueError("Choose a factory preset, a patch or explicit parameters")
        return self._render(patch if patch is not None else {"params": params or {}}, preset, args)

    # --- checking --------------------------------------------------------

    def ok(self, what, passed, detail=""):
        """Record one check; `detail` says what was read."""
        self.checks += 1
        line = f"{what}: {detail}" if detail != "" else what
        if passed:
            print(f"ok    {line}")
        else:
            print(f"FAIL  {line}")
            self.failures.append(line)
        return passed

    def near(self, what, got, want, tolerance):
        return self.ok(what, abs(got - want) <= tolerance + SLACK, f"{got} (want {want} ± {tolerance})")

    def within(self, what, got, low, high):
        return self.ok(what, low - SLACK <= got <= high + SLACK, f"{got} (want {low} to {high})")

    def most(self, what, got, high):
        return self.ok(what, got <= high + SLACK, f"{got} (want at most {high})")

    def least(self, what, got, low):
        return self.ok(what, got >= low - SLACK, f"{got} (want at least {low})")

    def silent(self, what, peak):
        return self.ok(what, peak <= SILENT_DBFS, f"peak {peak} dBFS (want silence, {SILENT_DBFS} or under)")

    def rising(self, what, values):
        """Each value more than the one before (a dict in its order)."""
        seq = list(values.values())
        return self.ok(what, all(b > a for a, b in zip(seq, seq[1:])),
                       ", ".join(f"{k}: {v}" for k, v in values.items()) + " (want rising)")

    def under(self, what, got, high):
        return self.ok(what, got < high, f"{got} (want under {high})")

    def over(self, what, got, low):
        return self.ok(what, got > low, f"{got} (want over {low})")

    def pitch(self, what, hz, nominal):
        """A pitch heard in `hz_window(nominal)`."""
        low, high = hz_window(nominal)
        return self.ok(what, low <= hz < high, f"{hz} Hz (want {nominal}: {low} to under {high})")

    def readings(self, base, cases):
        """A table of cases on one measurement shape: each case is (params,
        reading, want, tolerance), where `want` may be "silence" (a peak at
        or under SILENT_DBFS) and `params` merges into dsp.test's patch.
        A case's params may be a tuple (params, extra dsp.test args)."""
        for params, reading, want, tolerance in cases:
            extra = {}
            if isinstance(params, tuple):
                params, extra = params
            r = self.dsp(**{**base, **extra, "patch": {"params": params}})
            name = f"{show(params)} {show(extra)}" if extra else show(params)
            if want == "silence":
                self.silent(name, r.sig["peak_dbfs"])
            else:
                self.near(f"{name}: {reading}", r.read(reading), want, tolerance)


def main(argv=None):
    import argparse

    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("name", help="the plugin's folder name (cirrus, rill, ...)")
    parser.add_argument("--sandbox", required=True, help="the built <slug>-sandbox")
    parser.add_argument("--plugin", required=True, help="the built <Artifact>.clap")
    parser.add_argument("--work", required=True, help="parent folder for a private test directory")
    parser.add_argument("--editors", action="store_true", help="also run editor checks when present")
    args = parser.parse_args(argv)

    if not args.name.isalpha():
        parser.error("expected a plugin name")
    source = HERE / f"{args.name}.py"
    spec = importlib.util.spec_from_file_location(f"response_{args.name}", source)
    if spec is None or not source.is_file():
        print(f"no checks for {args.name}: {source} is missing", file=sys.stderr)
        return 2
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)

    work = Path(args.work).absolute()
    work.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=work) as folder:
        return measure(args, module, Path(folder))


def measure(args, module, work):
    sys.stdout.reconfigure(line_buffering=True)  # in order with an error's traceback
    sandbox = Sandbox(args.sandbox, work)
    response = Response(sandbox, Path(args.plugin).absolute())
    print(f"{args.name}: {(module.__doc__ or '').strip()}\n")
    try:
        module.check(response)
        if args.editors and hasattr(module, "editor"):
            response.preview([])
            module.editor(response)
    except SetupError as error:
        print(f"\nERROR {error}")
        return 1
    except Exception:  # a reading missing from a result, say: show the result
        traceback.print_exc(file=sys.stdout)
        if sandbox.last:
            print("the last sandbox run was:\n{}\nwhich printed:\n{}".format(*sandbox.last))
        return 1
    print(f"\n{response.checks} checks, {len(response.failures)} failed, {sandbox.runs} sandbox runs")
    for line in response.failures:
        print(f"FAILED {line}")
    return 1 if response.failures or response.checks == 0 else 0
