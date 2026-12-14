# Console 9: verification

How the port relates to Airwindows' code, and why block sizes above one can
differ in the last bits, is explained in `README.md`.

## Null test against the reference

`console9.tests` compares the port in default `Staging::Native` with the
vendored reference (`third_party/airwindows-everyconsole`, test-only). Each
setting processes 4,096 stereo frames (8,192 samples) of sine sweeps and noise
from −60 to +12 dBFS, values on both sides of the float and double 1.18e−23
threshold, and silence. At block size 1 the output is bit-identical. At every
block size, all reference block-endpoint samples are identical, and supplying
the reference's per-block interpolated coefficients reproduces every reference
sample bit for bit.

These historical results cover each combination of 21 native fader
settings, 5 pans and 3 sample rates (44.1, 48 and 96 kHz), giving
2,580,480 samples per row.

| Stage | Bits | Block | Identical % | Max float ulps, all | Max absolute error | Ordinary max float ulps |
|---|---:|---:|---:|---:|---:|---:|
| channel | 32 | 1 | 100.000000 | 0 | 0 | 0 |
| channel | 32 | 7 | 94.559152 | 3.87688e+37 | 5.44679e-08 | 0 |
| channel | 32 | 64 | 99.702381 | 2.85626e+25 | 5.44546e-08 | 0 |
| channel | 32 | 512 | 98.511905 | 3.87842e+37 | 5.44639e-08 | 0 |
| channel | 32 | 4096 | 98.549107 | 3.8504e+37 | 5.44639e-08 | 0 |
| channel | 64 | 1 | 100.000000 | 0 | 0 | 0 |
| channel | 64 | 7 | 89.192437 | 1.67772e+07 | 2.6739e-15 | 1.49012e-08 |
| channel | 64 | 64 | 99.212123 | 1.67765e+07 | 2.26348e-15 | 1.67638e-08 |
| channel | 64 | 512 | 96.800014 | 1.67768e+07 | 2.41525e-15 | 1.30385e-08 |
| channel | 64 | 4096 | 96.888060 | 1.67772e+07 | 2.08449e-15 | 1.30385e-08 |
| buss | 32 | 1 | 100.000000 | 0 | 0 | 0 |
| buss | 32 | 7 | 94.559152 | 3.87688e+37 | 5.44679e-08 | 0 |
| buss | 32 | 64 | 99.702381 | 1.42813e+25 | 5.44546e-08 | 0 |
| buss | 32 | 512 | 98.511905 | 3.87842e+37 | 5.44639e-08 | 0 |
| buss | 32 | 4096 | 98.549107 | 3.8504e+37 | 5.44639e-08 | 0 |
| buss | 64 | 1 | 100.000000 | 0 | 0 | 0 |
| buss | 64 | 7 | 87.808625 | 1.67768e+07 | 1.77636e-15 | 9.31323e-09 |
| buss | 64 | 64 | 99.142485 | 1.67762e+07 | 1.77636e-15 | 1.11759e-08 |
| buss | 64 | 512 | 96.352694 | 1.67768e+07 | 1.77636e-15 | 1.11759e-08 |
| buss | 64 | 4096 | 96.483212 | 1.67768e+07 | 1.77636e-15 | 1.30385e-08 |

"Ordinary" excludes only the hard-right left output (A = 1). At that edge
the reference's `a*t+a*(1-t)` produces a tiny ±pan gain instead of exact
zero, float dither then sees a different exponent, and the difference can
reach about 5.45e−8; relative ulps against a near-zero reference value are
correspondingly large. Elsewhere double errors stay at rounding scale. These
differences come from the port's partition-independent settings and ramps.
Mono parity against the fader-only stereo hard-left path runs in f32 across
5 faders and both stages at 48 kHz (10 sweeps, 40,960 mono samples).

Five encoded channels summed and decoded by a neutral buss:

| Bits | Block | Identical % | Max float ulps | Max absolute error |
|---|---:|---:|---:|---:|
| 32 | 1 | 100.000000 | 0 | 0 |
| 64 | 1 | 100.000000 | 0 | 0 |
| 32 | 7 | 100.000000 | 0 | 0 |
| 64 | 7 | 68.383789 | 1.6652e-06 | 1.11022e-16 |
| 32 | 64 | 100.000000 | 0 | 0 |
| 64 | 64 | 96.301270 | 8.32602e-07 | 5.55112e-17 |
| 32 | 512 | 100.000000 | 0 | 0 |
| 64 | 512 | 90.966797 | 1.06171e-07 | 8.32667e-17 |
| 32 | 4096 | 100.000000 | 0 | 0 |
| 64 | 4096 | 90.893555 | 4.17233e-07 | 5.55112e-17 |

The coefficient-injection diagnostic reproduces every encoder and decoder
difference in the sum test exactly. Ramp split tests compare sample bits,
signed zero included, for blocks 1, 7, 64, 512 and 4096 in all four stage
types and both precisions, retargeting included.

### Current automated coverage

The static null test runs at 44.1 and 96 kHz with blocks of 1, 64 and
4,096 frames. Each block size covers all 21 faders and 5 pans at both
rates, or 1,720,320 samples per stage and precision. The five-channel sum
test runs all five block sizes above at 48 kHz, with 4,096 stereo frames
per block size and precision.

On Windows, clang-cl can fold the native fader's `pow` differently at
different call sites. `/clang:-fno-builtin-pow` keeps the port, reference
and coefficient diagnostic on the same CRT function. The
[Windows null test](https://github.com/nat3cat/steppe/actions/runs/49395525839)
then found zero unexplained differences in all 12 static and 10 sum rows.

A build with tests disabled contains neither the reference target nor the
upstream files.

## Linear mode ("Console 9 off")

`setLinear(true)` keeps the fader gain, pan law and ramps and skips only the
curves, denormal replacement and dither (ADR-0019 §6). The Channel also
skips the ×0.618 pre-scale (its product with the encoder's small-signal
slope is unity); the Buss uses the exact slope 0.6180339887498949 before pan
and fader. There is no RNG advance, noise, clipping or internal crossfade;
a plan rebuild handles the on/off transition. Nonfinite input is treated as
zero. All four stages support the mode, and it is off by default.

Tests check exact stereo `Channel` to `Buss` neutral cascade gain for signed
powers of two from 2^−40 to 2^20 (122 inputs per precision) with no clipping in
both f32 and f64. Small-signal curve matching within two float ulps (dither) or
16 double ulps (rounding), bit-exact split ramps, silent output for silent
input, preservation of tiny inputs, nonfinite input, and unchanged RNG state
after 1,000 linear samples cover stereo and mono across both f32 and f64.

## Unity float fast path (ADR-0115)

The fast path applies strictly to `Staging::Unity` float processing with curves
enabled across `Channel`, `Buss`, `MonoChannel` and `MonoBuss`. `Staging::Native`,
and double I/O keep the reference curves. Native float keeps its
`long double` dither. Linear mode skips both curves and dither.

The `console9.tests` suite checks the polynomial and float dither independently.

- **Per-sample curve accuracy and symmetry.** For pre-curve magnitudes up to
  `0.25` (`|x|` at decode, `|x · gain · 0.618033988749895|` at encode), the
  11-node Chebyshev–Lobatto Horner evaluation `±(t + t · h(t))` in binary64
  without FP contraction is checked at 20,000 linear and 19,960 log-spaced
  samples per sign down to `1e-300`, keeping relative error below `2e-14`,
  exact odd symmetry and preserved `+0.0`/`-0.0`.
- **Edge behavior and monotonicity.** Stepping through 4,000 consecutive
  binary64 values up to `0.25` stays non-decreasing. The first binary64 value
  above `0.25` evaluates `curve` directly and stays within 4 binary64 ULPs of
  the value at `0.25`.
- **Stereo independence and FP exceptions.** A stereo
  frame with one lane inside `0.25` and one lane above `0.25` matches
  single-lane results bit for bit on each lane. Frames with all lanes above
  `0.25` skip the polynomial loop and clamp `|u| >= 1.0` directly to `±1.0`
  before `log1p`. Mixed `{0.1, -FLT_MAX}` and `{1.0, -1.0}` frames
  leave `FE_OVERFLOW`, `FE_INVALID` and `FE_DIVBYZERO` clear because the loud
  spare lane's Horner input is clamped to `1.0`.
- **Double-precision float dither and partition invariance.** Sweeping every
  binary32 exponent from `-149` to `127` confirms identical xorshift32 stream
  progression and output within 1 float ULP of `long double` dither. Clamped
  Unity float `Channel` and `Buss` outputs (8 stereo frames each) match
  `console::dither<float, double>` bit for bit, a Unity f64 `Channel` frame
  advances the streams with no added noise, and ramped Unity float blocks split
  into 1-frame and 64-frame calls match bit for bit. All four stage types are
  also verified sample by sample across 8 f32 frames on both sides of `0.25`
  against the curve, gain and double dither model.

An additional Linux sweep over all non-negative binary32 magnitudes through `0.25` plus
99 magnitudes above `0.25` (1,048,576,100 magnitudes, both signs) measured
maximum relative error `8.04e-16` (encode) and `7.99e-15` (decode) against
`curve`, zero monotonicity reversals across the sweep and across ±10,000
binary64 ULPs around `0.25`, zero odd-symmetry mismatches, and 1 (encode) and 2
(decode) undithered float rounding differences.

## CPU

`console9-bench` (default `Staging::Native`), Clang release build, 512-frame
blocks × 4096 iterations after 32 warm-up blocks:

| Stage | Bits | Mode | Settings | ns per stereo frame | One core at 48 kHz |
|---|---:|---|---|---:|---:|
| channel | 32 | curves | constant | 32.657 | 0.1568 % |
| channel | 32 | curves | ramping | 37.458 | 0.1798 % |
| buss | 32 | curves | constant | 25.417 | 0.1220 % |
| buss | 32 | curves | ramping | 35.349 | 0.1697 % |
| channel | 64 | curves | constant | 14.105 | 0.0677 % |
| channel | 64 | curves | ramping | 23.710 | 0.1138 % |
| buss | 64 | curves | constant | 13.157 | 0.0632 % |
| buss | 64 | curves | ramping | 20.727 | 0.0995 % |
| channel | 32 | linear | constant | 1.465 | 0.0070 % |
| channel | 32 | linear | ramping | 7.076 | 0.0340 % |
| buss | 32 | linear | constant | 1.525 | 0.0073 % |
| buss | 32 | linear | ramping | 7.332 | 0.0352 % |
| channel | 64 | linear | constant | 0.652 | 0.0031 % |
| channel | 64 | linear | ramping | 6.783 | 0.0326 % |
| buss | 64 | linear | constant | 0.945 | 0.0045 % |
| buss | 64 | linear | ramping | 6.905 | 0.0331 % |
