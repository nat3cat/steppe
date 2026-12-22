# Music grains and streamed spectra

This page is the contract for three additions to the `buffer` namespace of
score Lua: `b:read`, a streamed form of `buffer.mix`, and a streamed form of
`buffer.istft`. Everything else about buffers (values, budgets, errors,
implementation rules) is in [music buffers](music-buffers.md) and
[ADR-0150](../decisions/0150-music-buffers.md). The
[guide](../../skill/guides/music-buffers.md) has worked examples, and
[docs/demos/grains](../demos/grains/README.md) has two playable pieces.

They keep the memory of a dense grain cloud or a long phase vocoder near the
size of its output instead of holding every grain or frame at once.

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

## Not added

- **A `%` operator.** Phase wrapping is
  `d - tau * (d / tau):round()`: three passes, no new rule.
- **A cheaper FFT charge.** The work formula is a budget policy
  ([music buffers](music-buffers.md#budgets)). Long stretches belong in
  a job.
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
