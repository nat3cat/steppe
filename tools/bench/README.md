# Capacity benchmark

How many tracks play without an xrun, in Steppe (`b1`) and in REAPER with the
same plug-ins, patches and notes (`b2`). Results worth keeping go into
[docs/benchmarks.md](../../docs/benchmarks.md) by hand.

The session is `host/engine/bench/session.json`: N tracks of a Marram pad →
Yarrow → Sundew, one armed and monitored stereo input with the same chain, and
Sundew on the master. The benchmark keeps this workload fixed for comparisons.
Its three [session readers](../../docs/specs/session-readers.md) build in
`build/<preset>/plugins/sessions/`.
`b2` exports the notes and the plug-ins' saved states and
builds the REAPER project through ReaScript.

## Measure

On an idle machine, with a device. Each command finds the largest passing N and
confirms it with a second run; the time is per trial.

```sh
cmake --preset release
cmake --build --preset release --target engine-bench plugin-marram plugin-yarrow plugin-sundew
export SUPPLE_AUDIO_DEVICE_TEST=1
python3 tools/bench/run.py b1 --engine build/release/host/engine/engine-bench \
  --device jack --search --anticipative both --seconds 300 --max-tracks 256
python3 tools/bench/run.py b2 --engine build/release/host/engine/engine-bench \
  --device jack --search --seconds 300 --max-tracks 256
```

The search doubles N until a run fails, then bisects. If `--max-tracks` passes,
the answer is "at least that many". Both hosts ask for 48 kHz and `--block`
frames (64, or 128) as an ordinary client; a different grant ends the search.
`b2` monitors the real input, so keep it silent.

A run fails on an xrun or an anticipation miss, and is void after a lost server,
a missing signal, a warning or overflowing sample storage.

## Without a device

```sh
python3 tools/bench/run.py b1 --engine build/dev/host/engine/engine-bench --seconds .2 --tracks 2
python3 tools/bench/run.py b2 --engine build/dev/host/engine/engine-bench --tracks 2
```

`b1` then uses a paced stand-in thread and `b2` an offline render. They show that
the tools work; they are not capacity figures.

## Options for `b1`

| option | effect |
|---|---|
| `--plugin-file F --plugin-id ID` | tracks play a noise and tone burst through one effect; `--fx-per-track`, `--live on` |
| `--workers N` | helpers per pool; -1 decides, 0 uses only the calling thread |
| `--hybrid-scheduling off` | leave CPU placement to the system ([ADR-0024](../../docs/decisions/0024-live-multiprocessing.md)) |
| `--background auto\|normal\|fifo`, `--background-priority P` | scheduling of the renderer and its pool ([ADR-0012](../../docs/decisions/0012-anticipative-processing.md)) |
| `--callback-priority P` | give the paced callback a real-time priority, as JACK's has |
| `--isolation in_process\|shared_bridge\|dedicated` | where the plug-ins run |
| `--metrics off`, `--sample-capacity N` | drop the timing probes, or give them more room |

## Output

Each invocation gets its own `build/bench/<time>-<id>/` with logs, projects and
`report.json`: every trial, the machine's kernel, governor and revision, and
hashes of what ran. A one-line summary is appended to `build/bench/b1.md` or
`b2.md` (`--report` changes that).

Per trial, times are microseconds and quantiles use the nearest rank.

- `callback`, `render_job`: how long the device callback and one job of the
  renderer took; `over_budget` counts blocks longer than their deadline.
- `ring_low_water_frames`: the least audio rendered ahead when the callback
  came for it.
- `bridge_timing`, `audio_page_faults`, `cpu_idle_latency`, `scheduling`,
  `cpu_placement`: as `engine.status` reports them.
- `threads` (Linux): CPU time, waiting time and switches of each real-time
  thread, from `/proc`. With `kernel.sched_schedstats=1` also the longest wait;
  `wait_stale` marks a thread whose counter was not reset.

`engine.tests.test_bench` and `engine.bench-tooling` test the session builder,
the search, the report and the generated Lua without a device or REAPER.
