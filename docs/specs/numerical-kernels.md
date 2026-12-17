# Numerical kernels: implementation map and contracts

**Decision:** ADR-0149. Public headers: `supple/dsp/kernels.h` (namespace
`supple::dsp::kernel`), `supple/dsp/dsp.h` and `supple/dsp/oversampler.h`
(namespace `supple::dsp`), all in `libs/core-dsp` (MIT).

This spec maps every FFT, STFT, filter, convolution, window, interpolation,
resampling and vector-math implementation in the tree, says which one a new
caller should use, and states the measurable contract each shared kernel keeps.
Section 4 lists what may not be shared and why.

## 1. Where things live

Steppe has two families of DSP code that must never depend on each other in
the wrong direction:

| Family | Location | Licence | May depend on |
|---|---|---|---|
| DAW kernels | `libs/core-dsp` | MIT | `core-base`, vendored PocketFFT |
| DAW consumers | `libs/core-analysis` (MIT), `libs/audio-file`, `libs/music`, `host/engine`, `host/clap-host`, `host/sandbox`, `host/commands` (GPL) | mixed | `core-dsp` |
| Plug-in framework | `plugins/template/framework/{core,dsp}` | MIT | nothing in Steppe |
| Script runtime | `plugins/suite/runtime`, `plugins/suite/glue` | MIT | the framework |
| DSP scripts | `plugins/<name>/script/*.cpp`, `modules/stock/*.cpp` | MIT | the script subset only (`skill/guides/dsp-language.md`) |

The framework is exported as standalone source by `dsp.export`
(`plugin.export.source`) and must build with no Steppe headers. DSP scripts are
exported, JIT-compiled and parity-tested as self-contained text. So shared
code flows one way: **`core-dsp` may mirror a framework formula, but the
framework and scripts never include `core-dsp`.**

The framework and `core-dsp` both use namespace `supple::dsp` and can be linked
into one binary (the engine hosts the script runtime;
`host/engine/tests/test_dsp_link.cpp`). Any new `core-dsp` name must differ
from every framework name in that namespace, or go in a nested namespace.
Scalar kernels therefore live in `supple::dsp::kernel`; the framework already
has inline `supple::dsp::sinc`, `besselI0`, `kaiser(double, double)`,
`hermite`, `lagrange` and `lerp` with different bodies.

## 2. Implementation map

### 2.1 DAW side (shared through `core-dsp`)

| Capability | Kernel | RT? | Callers |
|---|---|---|---|
| Windows: Hann, Blackman, Blackman-Harris, Kaiser (sampled, symmetric) | `kernel::hann/blackman/blackmanHarris/kaiser`; `dsp::hann/blackmanHarris/kaiser` forward to them | yes (pure) | `core-analysis` STFT, pitch and spectrum windows, `engine` transients |
| Blackman at a continuous offset | `kernel::blackmanCentred` | yes | `engine` tape-speed table (`playrate_dsp.cpp`) |
| sinc, Bessel I0 | `kernel::sinc`, `kernel::besselI0` | yes | all Kaiser and windowed-sinc designs in `core-dsp` |
| Windowed-sinc phase design | `kernel::windowedSinc` | yes (no allocation; caller owns storage) | `PolyphaseUpsampler`, `resample` |
| Four-point interpolation | `kernel::catmullRom`, `kernel::linear` | yes | available; see 5 for adoption |
| Real FFT, any size, offline | `RealFft::forward/inverse` (PocketFFT; allocates scratch) | **no** | `core-analysis` spectra and pitch autocorrelation, `engine` transients, `commands` DSP tests |
| Real FFT, power of two | `RealFft::forwardRt` (radix 2, tables from `prepare`) | yes after `prepare` | available for analysers on the audio thread |
| Biquad design and filter | `bilinear`, `lowpass`, `highpass`, `highShelf`, `kShelf`, `kHighpass`, `BiquadFilter` | filter yes, design no | `core-analysis` loudness K-weighting |
| True-peak / 2-8x interpolation | `PolyphaseUpsampler` (32 taps, Kaiser 8.6) | yes after `prepare` | `core-analysis` true peak, `engine` render chain |
| Half-band oversampling 2/4/8x | `HalfbandOversampler` | yes after `prepare` | `engine` plug-in oversampling (`plan_process.cpp`, `app_plugins.cpp`) |
| Arbitrary-ratio resampling | `dsp::resample` (offline, 2048-phase Kaiser 10.5); `audio::resample` wraps it per channel with structured errors | **no** | every file import, render, audition and preview path |
| Parameter smoothing | `OnePoleSmoother` | yes | no current caller |
| Denormals | `DenormalGuard` | yes | engine, sandbox and bridge audio threads, loudness |
| Variable-rate tape reader | `engine::detail::TapeReader` (256 taps x 1024 phases x 13 banks, float) | yes | clip playback; private to the engine |
| Time stretch | vendored `signalsmith-stretch` | yes | `engine` `StretchReader` |

There is no general DAW-side STFT object: the three offline frame loops in
`core-analysis` (`analysis.cpp` spectral frames, pitch, per-window spectrum)
and the one in `engine` `transients.cpp` share `RealFft` and the windows but
differ in hop, padding and normalisation, which are part of their measured
output. Likewise there is no DAW-side partitioned convolution; the engine's
tape reader convolves short fixed tables directly.

### 2.2 Plug-in side (self-contained, not shared with the DAW)

| Capability | Location | Notes |
|---|---|---|
| Complex radix-2 FFT | `framework/core/Fft.h` | power-of-two (rounds down), allocation-free after `resize` |
| STFT with overlap-add | `framework/dsp/Stft.h` | Hann in and out, exact identity reconstruction, `Mode::Analyse` |
| Partitioned convolution | `framework/dsp/Convolution.h` | uniform overlap-save, zero-latency direct head |
| FIR design: Kaiser, `kaiserBeta`, `kaiserTaps`, `lowpassKernel` | `framework/dsp/Fir.h` | the plug-in counterpart of `core-dsp`'s windows (Kaiser by attenuation, not by fixed beta) |
| Oversampling | `framework/dsp/Oversampler.h` | FIR linear or minimum phase plus IIR stages |
| Interpolation and fractional delay | `framework/dsp/Interpolation.h` | `lerp`, `hermite` (Catmull-Rom, Horner order), `lagrange`, `FractionalDelay`, `AllpassDelay` |
| File resampling | `framework/dsp/AudioFile.cpp`, `suite/glue/src/script_files.cpp` | tabulated Kaiser at 100 dB |
| Smoothing, ramps, delay, SVF, biquad | `framework/core/Dsp.h`, `framework/dsp/Filters.h` | |
| Script-visible wrappers | `suite/runtime/include/supple/script.h` | `script::Oversampler`, `script::Stft`, etc., over the framework |
| Script scalar formulas: `abs`, `min`, `max`, `clamp`, `lerp`, `sign`, `isFinite`, `mtof`, `ftom` | `suite/runtime/include/supple/script_scalar.h` (namespace `supple::scalar`) | one copy, used by `script.h`, `runtime.cpp` and the music component interpreter (section 2.3) |
| Private Bessel/Kaiser true-peak interpolators | `plugins/lichen`, `treeline`, `withy` scripts | each script must stay self-contained |
| Cubic and Catmull-Rom readers | `modules/stock/drift.cpp`, `vco.cpp`, `wavetable.cpp` | JIT/native parity subset |

These duplicate DAW formulas by design (section 4).

### 2.3 Shared with the DAW from the plug-in side

The music library's component interpreter (`libs/music/src/component.cpp`,
ADR-0152) evaluates a subset of Script Player's functions offline and must
give the same bits as a script. It takes `abs`, `min`, `max`, `clamp`, `lerp`,
`sign`, `isFinite`, `mtof` and `ftom` from `<supple/script_scalar.h>`, the
header `script.h` and the runtime's `mtof`/`ftom` use, rather than a copy.
This is the permitted direction (GPL includes MIT): `libs/music` adds the
runtime's include directory privately and links no plug-in target. The header
includes no standard header, keeping `script.h`'s rule, so `mtof` and `ftom`
take `std::exp2` and `std::log2` from the caller; it ships in source exports
with the rest of `suite/runtime`. The script compiler lowers `clamp`, `lerp`,
`sign`, `abs`, `min`, `max` and `isFinite` to its own MIR intrinsics, which its
JIT/C++ parity tests hold to the same formulas; `mtof` and `ftom` call the
runtime. The component's other functions (`sin`, `exp`, `pow`, ...) are
`std`'s, as the runtime's are.

## 3. Contracts

Each contract has a test in `libs/core-dsp/tests/` (`test_kernels.cpp`,
`test_dsp.cpp`, `test_oversampler.cpp`).

- **Bit-identical moves.** Every kernel keeps the exact evaluation order of
  the code it replaced. On one platform and compiler (the tree builds with
  `-ffp-contract=off`), `test_kernels.cpp` requires `==` against verbatim
  copies of the former formulas: core-dsp's private sinc and Bessel, the
  upsampler and resampler phase designs, `windowSpectrum`'s Blackman and the
  tape table's centred Blackman. Across platforms, results differ only as
  libm's `sin`, `cos` and `sqrt` differ.
- **Windows.** Symmetric (`w[i] == w[n-1-i]` to rounding), 1 at the centre
  of an odd length, 1 for `n <= 1`. Hann and Blackman are 0 at the ends
  (|w| < 1e-15); Blackman-Harris is 6.0e-5 there; Kaiser is `1 / I0(beta)`.
  `blackmanCentred(0, N) == 1` and `blackmanCentred(N/2, N) == 0`.
- **Bessel I0.** At most 29 series terms: converged to double precision for
  x <= 15, within 1e-12 relative at x = 20, but truncated beyond (2e-9 at 25,
  1e-6 at 30), so Kaiser betas above 20 need a longer series. Tests check
  x = 1 and 5 against tabulated values. Steppe's betas are 8.6, 10.5 and 11.
- **Windowed sinc.** `windowedSinc` normalises each phase to unity DC gain
  (sum 1 to 1e-14). A 64-tap Kaiser 10.5 half-band design is flat to 0.01 dB
  at 0.05 cycles/sample and below -90 dB at 0.35.
- **Catmull-Rom.** Passes through `b` at t = 0 and `c` at t = 1, reproduces
  lines and quadratics, and agrees with the framework's `hermite` within
  1e-14 for unit-scale inputs.
- **FFT.** `forwardRt` agrees with `forward` within 1e-9 N on power-of-two
  sizes and returns false on other sizes; `inverse(forward(x)) == x` within
  1e-12 relative. `forward` accepts any size.
- **Resampling.** Passband and stopband limits in `test_dsp.cpp` ("resampler
  passband and stopband quality"): 48 to 24 kHz is flat within 0.02 dB from
  100 Hz to 8 kHz and below -60 dB at 18 kHz; 192 to 24 kHz is within 0.02 dB
  at 8 kHz and below -70 dB at 40 kHz. Nonfinite and unrepresentable ratios
  return empty.
- **Oversampling.** `HalfbandOversampler`'s header states latency (0/72/80/83
  base samples), >= 100 dB rejection and < 0.01 dB round-trip ripple.
- **Script scalars.** `script_scalar.h` fixes each formula's comparisons and
  order: `min(a, b)` is `b < a ? b : a` (so `a` on ties and NaN), `clamp` is
  `x < lo ? lo : (hi < x ? hi : x)` (NaN passes; crossed bounds give `lo`
  below `lo`, else `hi` above `hi`), `sign` is 0 for NaN and both zeros, `lerp` is
  `a + (b - a) * t`, `mtof` is `440 * exp2((n - 69) / 12)` and `ftom` is
  `69 + 12 * log2(hz / 440)`. `libs/music/tests/test_component.cpp` ("shared
  scalar functions match Script Player's header to the bit") checks the
  component against the header over signed zeros, infinities and NaN.
- **Real time.** Everything marked `SUPPLE_RT` neither allocates nor locks.
  `RealFft::forward/inverse` and `resample` allocate and must stay off the
  audio thread; `prepare` methods allocate.

## 4. What may not be shared

- **Framework and scripts to `core-dsp`.** Forbidden: exports must build
  standalone, and the MIT plug-in tree may not depend on DAW targets. When a
  formula is needed on both sides, keep one copy per side and add a parity
  case in `core-dsp` tests that holds a verbatim copy of the framework formula
  (as for `hermite`).
- **GPL into `core-dsp`.** `core-dsp` and `core-analysis` stay MIT so either
  family can learn from them; GPL callers depend on them, never the reverse.
- **Formulas that differ in rounding order.** A shared kernel replaces a
  caller's code only when the replacement is bit-identical, so that renders,
  analysis reports and golden files do not move. Where the expression differs
  (the engine tape table's `sin(a) / a` with `a = pi x cutoff`, the
  framework's Horner-order `hermite`, `host/commands/src/dsp_test.h`'s Hann
  with double indices), the call site keeps its own code until an owner
  accepts a measured output change.

## 5. Pending adoption

- `libs/music/src/render.cpp` `readMaterial` uses the exact Catmull-Rom
  expression of `kernel::catmullRom`; replacing it is bit-identical
  (`test_kernels.cpp` checks the formula). `libs/music` can include
  `supple/dsp/kernels.h` through its `audio-file` dependency.
- `host/commands/src/dsp_test.h` `toneAmplitude`'s Hann is arithmetically
  identical to `kernel::hann` for integer offsets and can switch to it.
- Lua (music code) offline analysis uses `RealFft::forward/inverse` and
  `audio::resample`; DSP scripts use the framework's `Stft`, `Fft` and
  `Oversampler` through `script.h`.
