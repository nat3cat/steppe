# Music parallel offline render

`music::render()` may render a score's notes on helper threads and add them
to the output on the calling thread. The result is bit for bit the
single-thread result; only wall-clock time and peak memory change.

Code: `renderParallel()` and `render()` in `libs/music/src/render.cpp`; the
test hook `detail::ParallelRenderTest` in `libs/music/src/plan.h`. Tests:
`libs/music/tests/test_music.cpp` (`a long score …`, `forced helper
threads …`).

Live playback, `renderEvent()`, inspection and the effects pass (echo and
room) are unchanged and always single-threaded.

## When the helper path runs

| Constant | Value | Meaning |
| --- | --- | --- |
| `kParallelWork` | 24,000,000 | Minimum `score.work` (about 40 ms on one core). Below it thread start-up is not worth paying. |
| `kWorkPerHelper` | 12,000,000 | Work per requested helper: a render asks for `work / kWorkPerHelper` helpers. |
| `kMaxHelpers` | 8 | Most helpers one render asks for, and the most the process lends at once. |
| process limit | `min(8, cpus − 2)` | Helpers across every concurrent render in the process (`availableCpus()`); 0 on 1–2 CPUs. |

A render takes the helper path only when the score has more than one note,
its work reaches `kParallelWork`, and it can reserve **at least two**
helpers from the process-wide limit. The reservation is a single atomic
counter shared by all renders, so several background jobs never take more
helpers than the limit; a render that gets fewer than two falls back to one
thread instead of waiting. On machines with three or fewer CPUs production
renders therefore stay single-threaded. If no helper thread can be started
(`std::system_error`), the render falls back to one thread before touching
the output.

Why `cpus − 2`: the calling thread does the mixdown and keeps polling
cancellation, and one more core is left for the engine and interface.

## How it stays deterministic

Each helper owns a `Player` and claims notes in event order. A note renders
alone from frame zero into private scratch (`Rendered`: dry, and a send
buffer when the score has a separate send bus). Each sample there is
exactly the float the single-thread path would add to the output, so the
calling thread adding notes strictly in event order reproduces the
single-thread sums, including float rounding of overlapping notes.

Failures are reported in event order too: a note's error, cancellation or
exception waits in its slot until its turn, so an earlier note's failure
wins even if a later note failed first in time.

## Bounds

- **Scratch memory.** Notes rendered ahead of their turn (the ready queue)
  may hold at most `max(64 MiB, output bytes)`, where output bytes are
  `frames × channels × 4` and channels are 2, or 4 with a separate send.
  At the Interactive limit this is 192 MB with sends. Background and Extended
  cap the queue at 256 MiB. A helper
  waits for the mixdown before claiming a note that would exceed the
  budget. A note larger than the budget makes the score render serially.
- **Allocations.** One `Rendered` per note, and each channel allocated once,
  zeroed, at the note's length. No temporary channel vectors are copied.
- **Threads.** Helpers are started per render and joined before `render()`
  returns, on every path (success, error, exception, cancellation).

## Cancellation

The caller's `cancelled` callback runs only on the calling thread and never
while the ready queue's mutex is held, so it may take its own locks or
block without stalling helpers. It is polled:

- before every note is added, even when that note is already in the ready
  queue, so a fast helper pool cannot carry the mixdown past a cancellation;
- every 2 ms (`kCancelPoll`) while waiting for the next note;
- every 65,536 frames (`kMixChunk`) while adding a long note.

On cancellation the render returns `job.cancelled`, helpers stop within one
block (256 frames) of their current note, and every queued note is freed
before `render()` returns. The output is discarded.

## Tradeoffs

- **Peak memory for speed.** Up to the scratch budget is held in addition
  to the output. A lower budget would serialise long notes sooner.
- **Mixdown on one thread.** Adding in event order is what keeps the result
  identical; it costs one extra pass over each note's samples, which is
  small next to rendering it.
- **Conservative CPU share.** Leaving two cores and requiring two helpers
  keeps small machines on the proven single-thread path at the cost of
  using fewer cores there.
- **Polling, not waking.** The callback is a plain function, so the waiting
  thread polls it every 2 ms rather than being woken by it.

## Testing

`detail::ParallelRenderTest` (tests only, one at a time, outside any
render) replaces the CPU-based limit and the work thresholds: while alive,
a render on the calling thread of two or more notes whose work is at least `minWork` asks for
`helpers` helpers (0 keeps one thread; capped at 8), still through the
process-wide reservation. It counts renders that took the helper path and
notes finished by helpers, so tests can assert the worker path ran — even
on a 2-core CI machine — and can fill the ready queue before cancelling.
Production code never creates one; with none alive the thresholds and the
CPU limit above apply unchanged.
