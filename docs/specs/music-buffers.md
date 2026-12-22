# Music buffers

A buffer is an array of numbers that a [score](music-code.md) computes once, while it compiles: an impulse response,
an edited spectrum, a cloud of grains. `b:play(position)` makes it a signal. How to use them is in the
[guide](../../skill/guides/music-buffers.md), which lists every function;
[ADR-0150](../decisions/0150-music-buffers.md) has the reasons. This page is what the functions promise, and the rules
for adding one.

## Values

- A buffer never changes. Every operation returns a new one or a number.
- It is one-dimensional, real or complex, never empty, and has a sample rate.
- **Every number in it is finite.** Each result is scanned; the error names the operation and the first bad index.
  Statistics are scaled so that large values do not overflow on the way.
- Indices count from 1. `b[i]` outside gives `nil`, so `ipairs` ends.
- Two buffers in one operation need the same length and the same rate. A wrong rate is an error, not a silent change
  of pitch: `resample` changes the sound's rate, `with_rate` only the label.
- `noise` and `normal` are seeded by the score's seed and their own, and leave the `rand` stream alone.

Where NumPy or SciPy has the function, ours gives its values: `linspace`, `arange`, `fftfreq`, `convolve` in its three
modes, `interp`, `lfilter` (as `buffer.filter`, from rest). `fft` is not scaled and `ifft` divides by the length.
`round` rounds halves away from zero, unlike NumPy.

## Operations with a choice in them

- **Convolution** uses the direct sum or an FFT, whichever its lengths make cheaper. Only the lengths decide.
- **`stft`** centres frame `k` on sample `k · hop`, with a periodic Hann window and zeros outside. **`istft`** divides
  by the summed squared window, which is at least 1/2 for a hop up to half the size, so untouched frames give the
  signal back to rounding.
- **`resample`** is the engine's own 32-bit resampler, by 1/8 to 8. Equal rates copy exactly.
- **`read(position)`** is `play(position)` as data: the same four-point interpolation, silent outside, exact on
  whole frames. It does not filter, so reading fast folds what lies above the new limit.
- **`mix`** adds its parts in the order given.

### Parts made one at a time

`buffer.mix(length, count, fn)` and `buffer.istft(count, hop, fn)` call `fn` for each part, add it and let it go. The
values are the ones the list forms give, bit for bit. Lua sees only a small handle for a buffer and would let finished
parts pile up, so its collector takes a step sized by each part's bytes. A dense cloud then needs little more than the
memory of its result.

## Render a note into a buffer

`buffer.render(signal, seconds, options)` plays one note of a signal while the score compiles. It uses the player that
plays the score's notes, so every operation, component and recording sounds as in a note.

- The result is the voice alone: no gain, pan, taper, effects or master. Stereo gives two buffers.
- Its noise is that of the first note of that key at frame 0, so the same call gives the same buffer.
- The score does not change: no event, no voice, no note, and the same noise in every other strike.
- It is charged as buffer work, by the voice's weight, not as part of the performance.

## Play a buffer

`b:play(position)` reads at `position` seconds, in time with the buffer's own rate. One program plays up to 64
different buffers; it owns them, and so does every copy of its plan. Playing works offline: in renders, previews,
traces and test keys. An instrument cannot take a buffer along, so `music.instrument` refuses that voice
(`music.buffer`), and only that one.

## Budgets

Two budgets run through a compilation, live memory and work, with the
[limits of a call or a job](music-code.md#budgets). An operation computes what it needs from its arguments and asks for
it **before** it allocates or computes. When memory would not fit, one full collection of Lua runs first, so a loop
that drops its old buffers goes on and one that keeps them stops.

A unit of work is an element touched. An FFT of `n` costs `6 n ⌈log₂ n⌉ + 4 n`, a convolution the cheaper of its two
ways, a filter `2 · length · taps`, and every call 16. Cancelling is seen before each operation and within long ones.

## Adding an operation

A binding (`libs/music/src/buffer_binding.h`):

1. reads and checks its arguments, then calls `admitBuffer(work, bytes)`;
2. computes into a buffer from `newBuffer` inside `produceBuffer`, which scans the result and hands Lua the handle;
3. raises with `fail`, or `bufferError` with a hint;
4. is registered as `guarded<fn>`, which turns `std::bad_alloc` into `music.memory` and catches nothing else, because
   [Lua's own errors are exceptions](music-code.md#lua).

`detail::liveBufferBytes()` counts the bytes alive in the process. The tests in `libs/music/tests/test_buffer.cpp`
check that every path, failed and cancelled ones included, ends at the count it began with.
