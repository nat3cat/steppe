# Fuzzing and soak tests

Here are libFuzzer targets for the parsers and the command catalogue, the shared
generator behind the command-input tests, and the replay files of the engine's
plan-swap soak. The random songs are in `host/engine/tests/playback/`.

## Fuzz targets

Linux with Clang only. The `fuzz` preset instruments every library for coverage
and adds ASan and UBSan.

```sh
cmake --workflow --preset fuzz          # build all five, replay the seeds
build/fuzz/tests/fuzz/project.fuzz -max_total_time=600 build/fuzz/tests/fuzz/project
```

| target | feeds bytes to |
|---|---|
| `core-json.fuzz` | the JSON parser and writer |
| `command-bus.fuzz` | a dispatcher with one toy command |
| `notation.fuzz` | the notation compiler |
| `project.fuzz` | what `project.open` does: parse, validate, restore branches, walk undo and redo, merge |
| `history.fuzz` | real commands on a fresh engine: edits, batches, undo, branches, then save and reopen |

A campaign writes new inputs into the build tree's copy of the seeds. Set
`ASAN_OPTIONS=detect_leaks=0:alloc_dealloc_mismatch=0`: libstdc++'s
`std::stable_sort` mixes `operator new` and `free` in its temporary buffer.
Add a minimised crash to the matching seed directory with the fix.

## Command inputs

`engine-command-inputs.tests` and the "registered sandbox argument mutations"
case in `sandbox.tests` mutate every registered command's arguments from a fixed
seed (`command_inputs.h`). A rejected input must return a structured error and
leave the project unchanged, also while playing and recording. A failure prints
the seed, the command and the full arguments.

## Plan-swap soak

`engine-plan-soak.tests` edits a project through the command bus while a dummy
device plays it, in both executors, from a seeded random schedule. After each
edit it compares a window of live audio with a private offline render, checks
that old plans, plug-ins and modules are retired, and at the end that a swap
which changes nothing is inaudible, that save and reopen render the same bits,
and that undo restores the original project. No verdict depends on timing: a
hung handshake aborts with exit code 124 instead.

| variable | meaning |
|---|---|
| `SUPPLE_SOAK_SECONDS` | keep running new seeds for this long (default: two seeds) |
| `SUPPLE_SOAK_SEED`, `SUPPLE_SOAK_STEPS`, `SUPPLE_SOAK_EXECUTOR` | repeat one run; the executor is `callback`, `ahead` or `both` |
| `SUPPLE_SOAK_REPLAY` | replay a journal; every run prints the path of its own |
| `SUPPLE_SOAK_CONTINUE=1` | go on after a failed check; the exit code still reports it |
| `SUPPLE_SOAK_KEEP_TRACE=1` | keep the journals of passing runs too |

To shrink a failure, lower the steps, then delete unrelated rows from the journal
while keeping ID dependencies. Each file in `plan-soak-corpus/` is a test of its
own, `engine-plan-soak.replay.<name>`:

- `retirement-checkpoint` and `bypass-checkpoint` pin the harness's own readiness
  rules: both plans acknowledged before collection, and a bypass fade drained
  before comparing.
- `transient-window` compares between two edits that cancel out, which a check
  of the final state alone would miss.
- `rack-level` and `rack-level-ahead` change a rack knob: modules restart at a
  locate, as plug-ins do.

## Random songs

The other case of `engine-plan-soak.tests` writes a song from a seed
(`random_song.cpp`): tracks with audio, MIDI, clips, racks, sends, late and resting
effects, curves, modulation, a frozen track, a playrate. It then plays the song and,
at frames drawn from the seed too, edits, undoes, seeks, stops, loops, launches and
presses keys. The device is driven block by block, so a seed always does the same.
What must be equal is compared bit for bit:

- renders in blocks of different sizes, also in a loop, and with every plug-in's
  latency taken away
- the callback, and the renderer with one and with two workers
- the same run with plans between the edits that change nothing
- what plays from a start, or once an edit has settled, and a render from there
- after a stop, silence

A rack whose cable takes a plug-in's output back into it holds the roundings of all that
it has heard: there a millionth of the loudest may differ, and where nothing is taken
away on the way round only what plays from the start is compared.

With the fades on, no two frames may be further apart than the song before or
after the edit, and a fade of its level, make them.

| variable | meaning |
|---|---|
| `SUPPLE_SONGS_SEED`, `SUPPLE_SONGS_COUNT` | the first seed, and how many (default: 1 and 4) |
| `SUPPLE_SONGS_CONTINUE=1` | print failures and go on |
| `SUPPLE_SONGS_SHRINK=1` | leave out all that a failure doesn't need, and print what remains |
| `SUPPLE_SONGS_REPLAY` | play such a list again from a file: its first line has the block sizes, each other one a row |
| `SUPPLE_SONGS_HEAR=<from>-<to>/<step>` | print these frames of every run |
| `SUPPLE_SONGS_SUMS=1` | print a sum of what each run played: two builds with the same sums play these songs alike, to the bit |
| `SUPPLE_SONGS_REFUSED=1` | count the commands that were refused, by reason |

```sh
SUPPLE_SONGS_SEED=1000 SUPPLE_SONGS_COUNT=500 SUPPLE_SONGS_CONTINUE=1 \
  build/dev/host/engine/engine-plan-soak.tests -tc="random songs*"
```
