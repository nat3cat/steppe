# Music delay

`delay(signal, seconds [, feedback [, maxSeconds]])`, or
`delay(signal, seconds, {feedback = g, max = m})`, in music code: a delay
line with optional feedback, built from the checked component machinery
(`docs/specs/music-components.md`, ADR-0152). It adds no operation, no plan
field and no generated-script code of its own.

Code: `libs/music/src/signal_delay.h` (included and registered by
`libs/music/src/component_lua.cpp`). Tests:
`libs/music/tests/test_signal_delay.cpp`.

## Call

| Argument | Kind | Meaning |
| --- | --- | --- |
| `signal` | signal or number | What is delayed. |
| `seconds` | signal or number | How far back to read, in seconds. |
| `feedback` | signal or number, optional | Gain of the output fed back into the line; default 0. `nil` means 0. |
| `maxSeconds` | number, optional | The longest delay the line holds. `nil` means not given. |

The third argument may instead be a table of named options: `feedback`
(the same as the positional `feedback`) and `max` (the same as
`maxSeconds`), either left out freely. `delay(x, .5, {feedback = .4, max = 1})`
is `delay(x, .5, .4, 1)`. A table together with a fourth argument, or after
a positional feedback, or an unknown option, is `music.arguments`; a bad
value names the option (`bad option 'max' to 'delay'`).

The result is a signal: the delayed (wet) signal only. Mix the dry signal
yourself, e.g. `x + .4 * delay(x, .25, .3)`.

## Lowering

Each call becomes one use of a built-in component whose text is generated
from the chosen maximum `M` alone:

```cpp
struct Delay : Processor {
    double process(double signal, double seconds, double feedback) {
        return delay(signal, seconds, M, feedback);
    }
};
```

`M` is printed the way the component parser prints numbers (shortest
round-trip, general format, always with `.`, `e` or `E`), so the text is
already canonical: it reparses to itself. Nothing else the program supplies
reaches the text.

The text goes through the same `admit()` as `component [[...]]`:

- Equal maxima are one component, checked once per program; later calls
  find it by text and never reparse.
- Distinct maxima each count as a distinct component toward the program's
  16 (`kMaxComponents`), and their bytes toward the component-text budget.
  Exceeding either is `music.limit` with a hint to share one `maxSeconds`.

The call then builds the same `Op::Component` node a declared component's
call builds (operands `signal`, `seconds`, `feedback`, the component index
and `componentWork()`) and passes it to `pushOperation`. Stereo operands
therefore run one delay per side, the trace shows one `component` stage
labelled `Delay` with inlets `signal`, `seconds` and `feedback` and the
canonical text as its source, and a portable voice declares the `Delay`
component with `component [[...]]` like any other, so the voice source
rebuilds without `delay()` itself.

## Maximum

`maxSeconds`, when given, must be a finite number above 0 and at most 2
(`Component::kMaxDelaySeconds`, equal to `kDelayLineSeconds`). Otherwise:

1. If `seconds` is a number above 0, it is its own maximum.
2. Otherwise (a signal, 0 or a negative number) the maximum is 0.05
   (`kSignalDelayDefaultMax`).

A number `seconds` must be finite, and must not exceed the maximum: above
2 without `maxSeconds`, or above a given `maxSeconds`, is refused.

The same 2 s bounds a `maxSeconds` literal in a declared component
(`component [[...]]`). Maxima up to 0.25 s write the same component text
as the first release did.

## Sound

Per sample, from the component's `delay()` and the delay memory it is given
(`libs/music/src/delay_pool.h`):

- `d = max(min(seconds * rate, M * rate), 0)`, or 0 when not finite; the
  memory reads at least one sample back and at most `M * rate`, rounded up.
- The read is linear interpolation between the two neighbouring samples,
  `d` samples ago, taken before this sample is pushed.
- The value pushed is `signal + clamp(feedback, -0.999, 0.999) * read`
  (`Component::kMaxFeedback`), or 0 when that is not finite.
- The output is the read value.

So an impulse into `delay(x, n / rate, g)` comes out at samples `n`, `2n`,
`3n`, ... with gains 1, `g`, `g^2`, ... exactly, and any feedback gain
decays.

## Errors

All at the call's line, path `/source`, with a hint:

| Case | Code |
| --- | --- |
| Fewer than 2 or more than 4 arguments | `music.arguments` |
| `maxSeconds` (or `max`) not a number, not finite, ≤ 0 or > 2 | `music.arguments` |
| Number `seconds` not finite, above a given `maxSeconds`, or above 2 without one | `music.arguments` |
| An options table mixed with positional values, or an unknown option | `music.arguments` |
| `signal`, `seconds` or `feedback` not a signal or number | `music.arguments` |
| A buffer operand (buffers are data; delay runs in a voice) | `music.buffer` |
| Too many distinct maxima or too much component text | `music.limit` |

The `music.limit` hint for distinct maxima asks for a few shared values
(e.g. 0.05, 0.5 or 2): a voice holds 8 s of delay in all (below).

## Limits

Code: `libs/music/src/delay_pool.h` (`checkDelayLayout`). Tests:
`libs/music/tests/test_delay_pool.cpp`,
`libs/music/tests/test_component_voice.cpp`.

| Bound | Value | Where |
| --- | --- | --- |
| One line (`maxSeconds`, a component's literal) | 2 s | `kDelayLineSeconds`, `Component::kMaxDelaySeconds` |
| Lines in one voice | 64 | `kDelayMaxStages` |
| One voice's lines together | 8 s | `kDelayVoiceSeconds` |
| One component run over a buffer | 16 s (its 8 lines of 2 s) | `kDelayBufferSeconds` |
| Distinct delay components per program | 16 | `kMaxComponents` |

A layout's total is counted in samples at 384 kHz (`kDelayCapRate`):
`sum(ceil(maxSeconds * 384000))` must not exceed `8 * 384000` (16 for a
buffer), so admission never depends on the rate a voice later runs at.
Four lines of exactly 2 s fit; one more sample does not. Every delay call,
every use of a component that delays and each stereo side has lanes of its
own, so `delay(stereo(a, b), 2) + delay(stereo(a, b), 1.9, {max = 2})` (8 s)
fits while a fifth line does not.

A voice is refused with `music.limit` when it is built
(`Builder::voice` in `libs/music/src/score.cpp`, via `checkVoiceDelays`),
before any delay memory exists. The error has path `/source` and the line
of the delay that tips the layout over: walking the voice's component
nodes in layout order, the first after which the lanes so far are
refused (the line of the building call when that node has none). The
message names the stage over 2 s, the stage count, or the seconds held
together; the hint says the maxima add up per call, use and stereo side
and how to fit them. The voice rule covers scores, signals rendered with
`buffer.render` and live instruments alike.

A component run over buffers (`c(b, ...)`) has no other lanes beside its
own, so it may use all eight of its 2 s lines (16 s); the same component
used in a voice is held to the voice's 8 s.

## Storage and reset

### Offline

Scores, captured signals and processors over buffers keep one note's lines
in a `DelayNote` per player: `sum(ceil(maxSeconds * rate) + 1)` doubles
(at most about 8 s × rate, 24.6 MB at 384 kHz, 49 MB at 768 kHz). A
whole-score render counts the largest voice's note memory once per player
(the calling thread and up to 8 helpers when it may render in parallel)
in `renderMemory()`, so the Background and Extended profiles refuse a
render that would not fit their memory limit (`music.limit`) instead of
assuming delay memory is small. `buffer.render` and processors over
buffers charge their note's lanes against the buffer memory limit
(`music.limit` when they do not fit).

### Live

A live instrument (`instrument()` → Script Player `MusicVoice`) prepares
its pool at the actual sample rate. Two shapes exist:

- **Classic** (`delayPoolSource`): a layout the first release admitted,
  rings of at most 131,072 doubles per voice at 384 kHz (about 0.34 s in
  all). One `Buffer` for 64 voice slots, `.voices = 64`, a voice-limit
  knob of 1–64. Its text is byte for byte the first release's, so every
  instrument installed before keeps its ID (pinned by hash in
  `test_delay_pool.cpp`). At most 64 MiB at 384 kHz.
- **Per voice** (`delayLargePoolSource`): any larger legal layout. One
  `ScratchBuffer<double>` per voice slot, as many slots as the instrument's `voices`
  (default 8, at most 64); the script declares `.voices` and a
  voice-limit knob maximum of that count, so it never starts a voice
  without memory. Raising polyphony past it means reinstalling the voice
  with more `voices`.

The per-voice pool's memory is `voices × sum(ceil(maxSeconds × rate) + 1)
× 8` bytes at the actual rate:

| 8 s of lines | 48 kHz | 96 kHz | 192 kHz | 384 kHz | 768 kHz |
| --- | --- | --- | --- | --- | --- |
| 8 voices | 24.6 MB | 49.2 MB | 98.3 MB | 197 MB | 393 MB |
| 64 voices | 197 MB | 393 MB | 786 MB | refused | refused |

Each slot's buffer stays far below Script Player's 2^26-element `Buffer`
bound at every rate a host runs (8 kHz–768 kHz). Every resize counts
against Script Player's per-instance memory limit (1 GiB, with the rest
of the script): past it the runtime stops the script and reports
`script.runtime.memory` (`plugins/suite/runtime`). There is no dry or
shortened fallback in either shape; lower `voices`, the sample rate or
the maxima.

### Reset

Each strike resets the age of each lane. Reads older than that age
return zero even when the voice slot held a ringing note immediately
before it. Offline notes, captured signals, processors over buffers and
both live shapes use the same tap convention, ring lengths and arithmetic
as Script Player.

A host reset restores every lane to its prepared state (age 0) on the
audio thread. The classic pool's `Buffer` is also cleared then (its text
is fixed): up to 64 MiB at 384 kHz. The per-voice pool keeps each slot in
an internal `ScratchBuffer<double>`, which the reset leaves as it is, so a
reset writes only the lane table, at most 96 KiB
(`delayLargePoolResetBytes`), whatever the rate or memory
([ADR-0155](../decisions/0155-scratch-buffer-reset.md)).
