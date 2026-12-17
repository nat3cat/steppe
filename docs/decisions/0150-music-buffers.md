# ADR-0150. Compute with arrays of numbers in a score and hear them

**Status** Accepted for development on 2026-12-17. Contract:
[`docs/specs/music-buffers.md`](../specs/music-buffers.md) and the
[guide](../../skill/guides/music-buffers.md). Builds on
[ADR-0121](0121-music-code.md) and uses the kernels mapped by
[ADR-0149](0149-shared-numerical-kernels.md).

**Note, 2026-12-17:** the Context and the "No skipped destructors" bullet
below are wrong about the build. Lua has been compiled as C++ since
2026-09-29 (`third_party/CMakeLists.txt`), so a Lua error is a C++
exception that runs destructors. Buffer bindings now compute in ordinary
C++ and raise through the library's normal error path. They catch only
`std::bad_alloc`, reported as `music.memory`, and never every exception,
because a catch-all would swallow Lua's errors. The same change adds
`buffer.mix` (overlap-add charged by the frames it writes), `take`,
`where`, `ge`/`le`/`eq`/`ne` and `buffer.filter` (`lfilter`). The
[spec](../specs/music-buffers.md) is the current contract.

## Context

Score code describes signals: graphs that run per note, sample by sample.
Some sounds are easier to describe as data computed once. Examples are a
synthesized impulse response, a recording convolved with a room, a spectrum
edited bin by bin or a wavetable drawn from a formula. An agent that already
thinks in NumPy writes these in a few array expressions. In score Lua it
could only loop over tables. That is slow, stopped by the instruction
budget well before audio lengths, and cannot be played.

The restricted Lua state has an 8 MiB heap and a 2 million instruction
budget. Lua is compiled as C, so a Lua error unwinds with `longjmp` and
skips C++ destructors in any frame it crosses.

## Decision

- Add a `buffer` namespace of immutable, one-dimensional arrays of doubles
  held natively. A buffer has a sample rate and is real or complex.
  Operations return new buffers. Lua holds only a small handle with a
  finalizer, so `#b`, `b[i]`, `b:sub(i, j)`, arithmetic with numbers on
  either side and method chains read like Lua.
- Cover what an offline sound designer reaches for in NumPy: constructors
  (`time`, `linspace`, `arange`, `zeros`, `ones`, `full`, `array`, seeded
  `noise` and `normal`, `hann`, the bound `input`), statistics and
  `normalize`, elementwise math, `interp`, `fft`, `ifft`, `rfft`,
  `irfft`, `stft`, `istft`, `convolve` and `resample`. Use the existing
  `RealFft` and `audio::resample` kernels rather than new transforms.
- Make results audible through one new graph operation, `b:play(position)`.
  It reads the buffer at a signal-rate position in seconds with the same
  Catmull-Rom interpolation as `sample()` and is silent outside the buffer.
  Played buffers belong to the compiled program, like key maps and
  harmonic spectra.
- **Offline first.** A voice that plays a buffer renders, previews, traces
  and auditions keys offline. `music.instrument` and `voiceSource` refuse it
  with `music.buffer`. Embedding arbitrary arrays in a generated live script
  needs its own size, identity and editing rules and is left for later.
- **Charge before working.** Each operation computes its output size, work
  units and scratch bytes from its arguments, then checks cancellation, the
  per-compilation work budget and the live-memory budget before allocating.
  If live buffers would exceed the limit, force one full Lua collection
  first. A loop that drops old values keeps going and a loop that keeps
  them stops with `music.limit`. Repeated calls, slicing and garbage all
  pay through the same two ledgers.
- **No skipped destructors.** A binding reads arguments and raises argument
  errors while only trivially destructible locals exist. It creates the
  result handle, computes inside a closed C++ scope that catches
  exceptions and records failures in a plain struct, and raises the Lua
  error only after that scope ends. Native lifetimes are counted per
  compilation and process-wide so tests can check that every path releases
  everything.
- **Only finite numbers.** Each result is scanned. A NaN or infinity is a
  `music.buffer` error that names the operation and the one-based index
  (log of zero, division by zero, overflow), never a silent value.
- **Deterministic and traceable.** Seeded noise mixes the score seed with
  an explicit buffer seed and does not consume `rand()`. Kernel choices
  (direct or FFT convolution) depend only on lengths. `Score::buffers` lists
  each played buffer with its line, length, rate, peak and RMS.
  `Score::bufferStats` reports the work spent, the buffers created, the
  peak live bytes and forced collections. A trace shows the stage as
  `buffer` with a `position` input.

## Consequences

- Rendering cost of a played buffer is one weighted node per frame. The
  computation cost is paid once at compilation, within
  `kBufferWork` (600 million units) and `kBufferBytes` (128 MiB live).
- Rates are checked strictly. Mixing a 44.1 kHz recording with a buffer
  built at the score rate is an error that points at `resample` or
  `with_rate`. This avoids silent pitch shifts.
- Resampling runs through the shared 32-bit float kernel, so it changes
  values by about 1e-7 of full scale. Equal rates copy exactly.
- A buffer cannot be modified in place. Per-bin edits use masks such as
  `freqs:lt(2000)` and `F:abs():gt(level)`, which compose as functions.
- Transcendental functions use the platform's C++ library, as the signal
  renderer already does. Results agree across platforms to rounding.
