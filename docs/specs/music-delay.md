# Music delay

`delay(signal, seconds [, feedback [, maxSeconds]])` in music code: a delay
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

`maxSeconds`, when given, must be a finite number above 0 and at most 0.25
(`Component::kMaxDelaySeconds`). Otherwise:

1. If `seconds` is a number above 0, it is its own maximum.
2. Otherwise (a signal, 0 or a negative number) the maximum is 0.05
   (`kSignalDelayDefaultMax`).

A number `seconds` must be finite, and must not exceed the maximum: above
0.25 without `maxSeconds`, or above a given `maxSeconds`, is refused.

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
| `maxSeconds` not a number, not finite, ≤ 0 or > 0.25 | `music.arguments` |
| Number `seconds` not finite, above a given `maxSeconds`, or above 0.25 without one | `music.arguments` |
| `signal`, `seconds` or `feedback` not a signal or number | `music.arguments` |
| A buffer operand (buffers are data; delay runs in a voice) | `music.buffer` |
| Too many distinct maxima or too much component text | `music.limit` |

The `music.limit` hint for distinct maxima asks for a few shared values
(e.g. 0.01 or 0.05) a voice can hold, not one 0.25 for all: a voice holds
about 0.34 s of delay in all (below).

## Storage and reset

Each voice may use up to 64 lanes. At 384 kHz their rings must fit
131,072 doubles per voice, including one extra sample per lane for
interpolation: the maxima of all lanes sum to about 0.34 s. Every delay
call, every use of a component that delays and each stereo side has
lanes of its own, so `delay(stereo(a, b), .2)` or two `delay(x, .2)` in
one voice are refused while `delay(stereo(a, b), .15)` fits.

An oversized layout fails with `music.limit` when the voice is built
(`Builder::voice` in `libs/music/src/score.cpp`, via `checkVoiceDelays`),
before any delay memory exists. The error has path `/source` and the line
of the delay that tips the layout over: walking the voice's component
nodes in layout order, the first after which the lanes so far are
refused (the line of the building call when that node has none). The
message gives the lane count or the samples needed; the hint says the
maxima add up per call, use and stereo side and how to fit them.

Offline notes, captured signals and processors over buffers use the same
tap convention as Script Player. The player allocates a pool for 64 voices
in preparation, up to 64 MiB at 384 kHz. Each strike resets the age of each
lane. Reads older than that age return zero even when the voice slot held
a ringing note immediately before it.
