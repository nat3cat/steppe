# Fuzzing and soak tests

Three things live here: libFuzzer targets for the parsers and the command
catalogue, the shared generator behind the command-input tests, and the replay
files of the engine's plan-swap soak.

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
