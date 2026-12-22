# ADR-0149. Write each numerical formula once per side of the export boundary

**Status** Accepted for development on 2026-12-17. Contract and map:
[`docs/specs/numerical-kernels.md`](../specs/numerical-kernels.md).

## Context

Music code, analysis, the engine and the plug-in framework each grew their
own windows, sinc and Bessel functions, polyphase designs, FFTs and
interpolators. An inventory (spec section 2) found three kinds of repetition:

1. **Identical copies inside the DAW.** `core-dsp` built two windowed-sinc
   polyphase tables (the true-peak upsampler and the file resampler) with
   the same loop; `core-analysis` wrote Blackman inline; the engine's
   tape-speed table wrote another Blackman inline; `libs/music` wrote a
   Catmull-Rom cubic that no shared library offered.
2. **The same mathematics across the export boundary.** The plug-in
   framework has its own Kaiser, sinc, Bessel, Hermite, FFT, STFT,
   convolution and resampler, and three stock DSP scripts carry private
   Bessel/Kaiser interpolators.
3. **Different algorithms with similar names.** The DAW's offline STFT loops
   differ in hop, padding and normalisation; the tape reader's sinc evaluates
   `sin(a) / a` in a different order from `core-dsp`'s.

## Decision

- `libs/core-dsp` (MIT) is the single home of DAW-side numerical kernels.
  Scalar kernels are header-only in `supple/dsp/kernels.h`, namespace
  `supple::dsp::kernel`: `sinc`, `besselI0`, `hann`, `blackman`,
  `blackmanHarris`, `kaiser`, `blackmanCentred`, `windowedSinc`,
  `catmullRom` and `linear`. The existing `supple::dsp::hann`,
  `blackmanHarris` and `kaiser` remain and forward to them.
- Kernels move only when bit-identical. Each kernel keeps the exact
  expression order of the code it replaces, and `test_kernels.cpp` holds a
  verbatim copy of each former formula and requires `==`. The tree builds
  with `-ffp-contract=off`, so inlining across a function boundary cannot
  fuse differently. Renders, analysis reports, IDs and goldens do not move.
- Moved in this change: the upsampler and resampler designs onto
  `windowedSinc`, `core-dsp`'s private sinc and Bessel onto the kernel,
  `analysis::windowSpectrum`'s Blackman onto `kernel::blackman`, and the
  engine tape table's window onto `kernel::blackmanCentred`.
- The plug-in framework, script runtime, DSP scripts and modules never
  depend on `core-dsp` or any DAW target. Exports (`plugin.export.source`,
  DSP script export, module JIT parity) must build standalone. Where both
  sides need one formula, each keeps its copy and `core-dsp` tests pin the
  relation (the framework's Horner-order `hermite` agrees with
  `catmullRom` within 1e-14).
- New kernels never reuse a name the framework defines in `supple::dsp`.
  The engine links both (`test_dsp_link.cpp`), and a same-signature inline
  function in one namespace would silently pick one body for both.
- Real-time status is part of each kernel's contract: scalar kernels and
  `windowedSinc` are `SUPPLE_RT` and allocation-free; `RealFft::forward`,
  `inverse` and `resample` allocate and stay offline; `forwardRt` is the
  power-of-two audio-thread path.

## Consequences

- One reviewed copy of each DAW formula, with parity and property tests
  (window symmetry and end values, Bessel accuracy, unity DC gain and
  stopband of `windowedSinc`, Catmull-Rom exactness, FFT RT/offline
  agreement and round trip).
- Call sites whose expression differs in rounding order keep their own code
  until an owner accepts a measured output change: the tape reader's sinc,
  `host/commands/src/measure.cpp`'s Hann, and the framework's formulas.
- `libs/music` can adopt `kernel::catmullRom` in `readMaterial` with no
  output change; that file belongs to the music-code work and moves there.
- No new STFT or convolution object on the DAW side: the existing offline
  frame loops are not identical, and plug-ins already have the framework's.
  A shared offline STFT needs its own decision once two callers agree on
  hop, padding and scaling.
- Lua music code uses `RealFft::forward/inverse` and `audio::resample`
  offline; DSP scripts use the framework's `Stft`, `Fft` and `Oversampler`
  through `script.h`. Neither path adds a dependency.
