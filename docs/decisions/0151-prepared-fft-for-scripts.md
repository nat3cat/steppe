# ADR-0151. Give DSP scripts a prepared Fourier transform with its own work storage

**Status** Accepted for development on 2026-12-17. Contract:
[`skill/guides/dsp-language.md`](../../skill/guides/dsp-language.md#spectral-work-fft)
and [`docs/specs/sandbox.md`](../specs/sandbox.md) (Script compiler, editor
helpers and sample loading). Follows
[ADR-0149](0149-shared-numerical-kernels.md), which keeps scripts on the
plug-in framework's kernels.

## Context

The script subset reaches the framework's numerical code through a few
objects: `Stft` (framed, windowed, overlap-added spectral processing),
`Oversampler`, `Convolver` (an impulse response from a file) and `DelayLine`.
The framework also holds a plain radix-2 FFT (`framework/core/Fft.h`), which
`Stft` and `dsp::Convolution` use but scripts could not.

That left a gap for spectral work `Stft` does not frame: a hop or size chosen
per use, zero padding, correlating two signals, convolving with a kernel the
script computes, reading a peak or an energy from a block. A script could
write its own DFT in loops, but at O(n²) inside the per-frame loop budget it
is both slow and quickly stopped, and a radix-2 FFT written in the subset
would repeat a kernel the framework already has and tests.

Scripts are compiled three ways (MIR machine code, MIR's interpreter and as
C++ in a source export) and must agree bit for bit. They may never allocate
on the audio thread, and every resource counts against the instance's
memory limit while `prepare()` runs.

## Decision

- Add `Fft` to `<supple/script.h>`: a resource member (never a local, never
  assigned) wrapping the framework's `dsp::Fft` with a frame of `size()`
  real samples, a spectrum of `size() / 2 + 1` bins and a complex work array,
  all allocated by `prepare(size)` and only there (`kInit`). Its methods are
  thunks into the one runtime implementation, so the JIT, the interpreter and
  source exports run the same code.
- **Explicit preparation, refused rather than rounded.** `prepare(size)`
  accepts a power of two from 16 to 65536. Any other size leaves the object
  unprepared (size 0, even if it was prepared before) and is reported like an
  invalid index (`Status::outOfRange`, the instance's `problems`); when the
  size is a compile-time constant the compiler refuses it first with
  `script.call.fft_size`. `Stft` keeps its rounding: it is older, and its
  scripts rely on it.
- **Bounded work.** Element and bin accessors touch one value. Whole-frame
  operations (`forward`, `inverse`, `applyWindow`, `scaleAll`, `multiply`,
  `multiplyConjugate`, `copyFrom`, `peakBin`, `energy`) touch at most
  `size()` samples and bins and charge `size() / 16` turns to the hook's loop
  budget, so a script cannot hide unbounded work in calls; native source
  exports, which have no budget, are unchanged. The memory charge is
  64 bytes a sample plus 1 KiB, the same rule as `Stft`.
- **Invalid use is defined.** Indices outside the frame or bins, operations on
  an unprepared transform and binary operations on operands of another size
  change nothing, read 0 (`peakBin()` reads -1) and are reported. The rules
  are identical in every backend.
- **Plain transform scaling.** Bins are the unnormalised DFT sums; `inverse()`
  takes the bins as a real signal's spectrum (Hermitian completion; the DC and
  Nyquist imaginary parts are ignored) and divides by `size()`. `Stft` keeps
  its own scaling, which reads a unit sine as 1.
- **Reuse, no new kernel.** The FFT is the framework's `dsp::Fft`; windows
  are the periodic Hann, Hamming and Blackman written in the runtime, which
  is MIT and builds standalone. Nothing depends on `core-dsp` (ADR-0149).
- `Fft::Window` is a nested runtime enum (`Fft::Window::Hann`), registered
  the same way as `Oversampler::Phase`.

## Consequences

- Scripts can do convolution, correlation, peak picking and custom
  overlap-add with an O(n log n) transform and fixed storage.
  `plugins/suite/examples/brickwall.cpp` is the worked example; the player's
  example reset check and `plugin.export.source` cover it like every example.
- Copies (a reset image, an Array's spare) copy the storage; same-sized copies
  restore in place without allocating, as `Stft`'s do.
- The `dsp::Fft` kernel is a plain complex radix-2 transform of the real
  frame. A real-input half-size transform would be about twice as fast and
  can replace it later behind the same contract, provided the three backends
  still agree; outputs would then change in their last bits and the
  differential tests would say so.
- Buffers are not passed to `Fft` methods: the builtin table has no
  `Buffer<T>&` parameters, and the reset analysis tracks writes through a
  builtin's object, not its arguments. Scripts copy through `sample()` and
  `setSample()`; a bulk copy needs that analysis extended first.
