# Music grains and streamed spectra

This page is the contract for three additions to the `buffer` namespace of
score Lua: `b:read`, a streamed form of `buffer.mix`, and a streamed form of
`buffer.istft`. Everything else about buffers (values, budgets, errors,
implementation rules) is in [music buffers](music-buffers.md) and
[ADR-0150](../decisions/0150-music-buffers.md). The
[guide](../../skill/guides/music-buffers.md) has worked examples, and
[docs/demos/grains](../demos/grains/README.md) has two playable pieces with
an independent NumPy replay.

They exist because two creative briefs failed or came close to failing with
the earlier functions. The [evidence](#evidence) section has the
measurements.

## Reading at fractional positions

`b:read(position)` returns what `b:play(position)` would play, as data.

- `b` is a real buffer. Complex bins are a `music.buffer` error.
- `position` is in seconds. It can be a number, which gives a Lua number,
  or a real buffer, which gives a buffer with `#position` values at
  `position`'s rate. A signal is a `music.buffer` error that points to
  `b:play`.
- Each value is four-point Catmull-Rom at frame `position · b:rate()`. The
  neighbours outside the buffer count as zero, and a position outside
  `[0, #b / rate)` reads 0. Whole frames return the stored value exactly.
  The arithmetic is the same as the renderer's buffer and `sample()`
  reader, so a read and a playback of the same positions agree to the
  output's float rounding.
- It does not band-limit. Reading faster than 1 folds content above
  `rate / (2 · speed)`. Filter the source first for clean upward shifts.
- Work is 4 units per position plus the 16 every call pays. Bytes are
  `8 · #position`.

NumPy: `scipy.ndimage.map_coordinates(b, [position * rate], order=3,
mode="constant")` is a close neighbour. Its cubic is a B-spline, not
Catmull-Rom, so values differ between samples.

## Streamed overlap-add

`buffer.mix(length, count, fn [, rate])` is the overlap-add of
[`buffer.mix(length, placements [, rate])`](music-buffers.md#functions),
with the parts produced one at a time:

- `fn(i)` is called for `i = 1 .. count`, in order, and returns
  `b, at [, gain]` with the meaning of a placement `{b, at, gain}`. It
  returns `nil` to skip a part. `count` is a whole number from 0 to
  16 777 216. A count of 0 gives silence.
- Each part is added as soon as it returns, then released. The result is
  allocated (and charged) before the first call. Its bytes count against
  live memory while `fn` runs, so parts made inside `fn` see them.
- The first part fixes the rate when `rate` is absent. Without any part the
  rate is the score's.
- After each part the Lua collector takes a step sized by that part's bytes.
  Lua otherwise sees only a small handle per buffer, so finished parts would
  pile up until the memory limit forced a full collection. Collection
  timing never changes a value.
- Errors name `buffer.mix part i` with the same checks as a list entry: no
  buffer, complex bins, a fractional `at`, a non-numeric or non-finite gain,
  another rate. An error raised by `fn` keeps its own message and line.
- Work is the `length` up front, plus 16 for each call and the frames the
  part writes. Work spent inside `fn` is charged as usual. Each call also
  spends score instructions, so a few hundred thousand parts fit in the
  Interactive 2 million.

The values are identical to the list form with the same parts in the same
order.

## Streamed synthesis

`buffer.istft(count, hop, fn [, length])` is the inverse of
[`buffer.istft(frames, hop [, length])`](music-buffers.md#functions), with
each frame produced when it is needed:

- `fn(k)` is called for `k = 1 .. count`, in order, and returns frame `k`
  as complex bins. `count` is 2 to 1 048 576.
- The first frame fixes the size (9 to 32 769 bins, so frame size
  `2 · (bins − 1)`) and the rate. `hop` is checked against that size, 1 to
  `size / 2`, after the first call. Every later frame needs the same bin
  count and rate. Otherwise the error names the frame, what it has and
  what the first had.
- Each frame is inverted, windowed and added as soon as it returns, then
  released with a collector step as in `mix`. The result accumulates in
  place. Only the result, the window weights and one frame's scratch stay
  alive.
- `length` defaults to `(count − 1) · hop`, is at most that, and is at most
  16 777 216 values.
- Work and bytes are charged after the first frame and before the
  synthesis, with the list form's formula: `count · (6 n ⌈log2 n⌉ + 4 n +
  3 n) + length` units, and `16 · length` plus one frame's scratch in bytes.
  Cancellation is checked between frames as well as inside `fn`.

The values are bit-identical to the list form given the same frames.

## Evidence

The briefs are in [docs/demos/grains/briefs](../demos/grains/briefs). They ran on a Debug build of this checkout through `music::compile`
and `music::render` (Interactive profile unless noted) with
`plugins/coppice/samples/voice.flac` (4 s, mono, 48 kHz) as the input.
They are compared with an independent NumPy implementation written from
the contracts. `docs/demos/grains/reference.py` replays the two finished
pieces. Rendered output is 32-bit float, so about 150 dB is agreement to
the last bit. The renderer fades the last 2 ms of a note, so comparisons
stop 5 ms before the end.

**Grain cloud.** 900 grains of 90 ms over 12 s, read at speeds 2^(s/12) for
s in {0, 7, 12, −12, 19}, symmetric Hann window, deterministic schedule.

| Route | Work (units) | Peak live | Result |
| --- | --- | --- | --- |
| `sub` then `resample(sr / speed)` per grain | over 600 M | — | `music.limit` at about grain 670 (0.88 M units and 4 ms each) |
| `buffer.interp` (linear) per grain, list `mix` | 100.6 M | 96 MiB | 151.9 dB from `numpy.interp`; 53.9 dB from Catmull-Rom |
| one grain voice, 900 `play` strikes (signals) | 0.4 M | 1.5 MiB | 78.3 dB from a periodic-window Catmull-Rom reference |
| `b:read`, list `mix` | 46.1 M | 80.8 MiB | 151.9 dB from the NumPy Catmull-Rom reference |
| `b:read`, streamed `mix` | 46.1 M | 6.2 MiB | identical to the row above |

Four times as long (3600 grains, 48 s), the list form fails Interactive
with `music.limit` (128 MiB of live grains) with `interp` or `read`.
Background survives at 315 MiB. The streamed form passes Interactive with
183 M units and a 19.4 MiB peak. Without the collector step it still passes,
but only through one forced full collection at the 128 MiB limit.

Interpolation error against the exact value of a sine read at the same
fractional positions (90 ms, starting between samples):

| Tone | Linear (`interp`) | Catmull-Rom (`read`) |
| --- | --- | --- |
| 500 Hz | −68 dB | −108 dB |
| 2 kHz | −44 dB | −72 dB |
| 6 kHz | −25 dB | −41 dB |
| 12 kHz | −13 dB | −21 dB |

**Evolving freeze.** A phase vocoder (`stft` size 2048, hop 512) reads the
recording along a curve: its own speed, a slow stop, a hold, a drift on.
Magnitudes are interpolated between analysis frames, and phases advance by
each frame's own step.

| Output | Form | Work | Peak live | Result |
| --- | --- | --- | --- | --- |
| 20 s | frame list | 374.2 M | 83.6 MiB | 153.6 dB from NumPy |
| 20 s | streamed | 374.3 M | 26.1 MiB | bit-identical to the list |
| 40 s, Background | frame list | 682.6 M | 139.4 MiB | 187.4 dB from NumPy |
| 40 s, Background | streamed | 682.7 M | 33.4 MiB | bit-identical to the list |
| 40 s, Interactive | either | — | — | `music.limit` (work): the stream refuses after its first frame (0.1 s), the list after building every frame (0.7 s) |

The FFTs are about 90 % of the work: roughly 150 000 units per frame of
2048. Streaming does not change that, so Interactive holds about 25 s of
such a stretch. Without the collector step the streamed 20 s peak is
68.1 MiB.

**Cancellation.** A cancel at 100 ms or 300 ms into either piece stops with
`job.cancelled` within 7 ms. A stream whose function only returns one
prepared buffer stops within 8 ms. Nothing stays live afterwards
(`liveBufferBytes` returns to zero in the tests).

## Not added

- **A `%` operator.** Phase wrapping is
  `d - tau * (d / tau):round()`: three passes, no new rule.
- **A cheaper FFT charge.** The work formula is a budget policy
  ([music buffers](music-buffers.md#budgets)). Long stretches belong in
  Background.
- **Band-limited reads.** `read` keeps `play`'s interpolation, so data and
  playback agree. Use `resample` or `filter` where aliasing matters.

## Tests

`libs/music/tests/test_buffer.cpp`:

- `read` against Catmull-Rom written from its definition, at whole and
  fractional positions and outside the buffer, and sample for sample
  against a render of `play` at the same positions;
- a pitched, windowed grain from a recording against an independent C++
  reading;
- the streamed `mix` against the list form, with skips, zero parts, rates
  and every per-part error;
- the streamed `istft` against the list form (bit for bit), with every
  per-frame error and the count, hop, length and work limits;
- 1000 half-second grains that fail as a list and pass streamed under
  64 MiB, and a 6000-frame stream under 40 MiB;
- cancellation between parts when the function does no buffer work;
- both guide examples, verbatim, over a recording at 44.1 and 48 kHz.

Each case checks that no buffer bytes stay live.
