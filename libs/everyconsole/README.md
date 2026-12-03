# EveryConsole DSP

`everyconsole` / `supple::everyconsole` implements the encode (channel) and
decode (buss) curves of six Airwindows consoles as selectable algorithms:

| `Algorithm` | Upstream | Encode | Decode |
|---|---|---|---|
| `Original` | EveryConsole cases 0/1 ("Retro") | `x − (0.83x)³` | `x + (0.885x)³` |
| `SinAsin` | EveryConsole cases 2/3 (Console 8, PurestConsole 1/2 core) | `sin x` | `asin x` |
| `Console6` | `Console6Channel` / `Console6Buss` (Herbie form) | `x(2 − x)` | `x / (1 + √(1 − x))` |
| `Console7` | EveryConsole cases 6/7 (Spiral 80/20, asin Spiral) | `0.8·sin(x|x|)/|x| + 0.2·sin x` | `0.618·asin(x|x|)/|x| + 0.382·asin x` |
| `BShifty` | EveryConsole 8/9 = `PurestConsole3Channel` / `Buss` | `x − x³/8 + x⁵/128 − x⁷/4096 + x⁹/262144` | `x + x³/4 + x⁵/8 + x⁷/16 + x⁹/32` |
| `ConsoleZero` | EveryConsole cases 10/11 | `(x/2)(2.8274333882308 − x)` | `2x / (3 − x)` |

(Odd-symmetric forms shown for x ≥ 0.) Console 9 is not repeated here; it
stays in `libs/console9`. Copyright © 2018 Chris Johnson; MIT, see `LICENSE`.
Design: ADR-0106 (selectable console summing) on top of ADR-0019 and
ADR-0066.

The shipped library is SDK-free, allocation-free, lock-free and has no
filter state or sample-rate argument: a stage is its algorithm, its staging
and two xorshift32 dither streams. The unmodified upstream sources
(`third_party/airwindows-everyconsole/`) are a separate test-only target,
created only with `SUPPLE_BUILD_TESTS=ON`.

```cpp
using namespace supple::everyconsole;
Encode encode;                          // a strip's channel stage
encode.setAlgorithm(Algorithm::Console6);
encode.setStaging(Staging::Unity);
encode.reset(seedsFor(projectSeed, stableStageSalt));
encode.sample(inL, inR, outL, outR, faderGain);   // or process(in, out, frames, gain)

Decode decode;                          // a buss's or master's input stage
decode.setAlgorithm(Algorithm::Console6);
decode.setStaging(Staging::Unity);
decode.reset(seedsFor(projectSeed, otherSalt));
decode.process(in, out, frames);        // gain 1.0: the neutral decode
```

## Staging

`Staging::Native` (the default) is the upstream arithmetic, constants and
clamps exactly, with no added scaling: it is what the null tests compare.
`Staging::Unity` is what the engine uses. Every Unity encode and every Unity
decode has a small-signal slope of exactly one, so any encode → decode pair,
matched or mismatched, and any pairing with Console 9's Unity staging
(`libs/console9`) or with no console, is level-matched for small signals.
Unity adds:

| Algorithm | Unity encode | Unity decode |
|---|---|---|
| `Original` | clamp ±0.7635231934029856 = 1/√(3·0.83³), the curve's stationary crest (beyond it the cubic folds back) | clamp ±1 (the cubic grows without bound) |
| `SinAsin` | — (upstream clamps ±π/2) | — (upstream clamps ±1) |
| `Console6` | ×0.5 before the curve (slope 2 → 1) | ×2 after the curve (slope ½ → 1) |
| `Console7` | — (upstream clamps ±1.097) | — (upstream clamps ±1) |
| `BShifty` | clamp ±2.0458081538970943, the first zero of the polynomial's slope | clamp ±1 (`x⁹/32` grows without bound) |
| `ConsoleZero` | ÷1.4137166941154 before the curve (slope 1.4137 → 1) | ×1.5 after the curve (slope ⅔ → 1) |

With those clamps every Unity stage is bounded for any input: encodes stay
within ±1.2213 (BShifty's crest), decodes within ±π/2 except Original
(±1.6932), Console6 (±2) and ConsoleZero (±42 at its upstream ±2.8 clamp,
times the decode gain). Matched Unity `SinAsin` and `Console6` pairs are
inverses: a single track nulls to 2.2e-16 within ±1, and Console6 to
3.3e-15 up to |x| = 1.9; approaching its |x| = 2 clamp the `1 − (1 − u)²`
cancellation costs precision (2.5e-8 at worst). The other matched pairs are
not inverses; that difference is their summing character (up to 0 dBFS a
single track changes by at most −4.4 dB through Original, +1.3 dB through
BShifty, −0.36 dB through Console7 and +0.21 dB through ConsoleZero). Because Console6
and ConsoleZero are quadratic, their level deviation is first order in |x|
(about 0.0065 dB at −50 dBFS, 2e-4 dB at −80 dBFS).

## Gain, samples and blocks

`sample(inL, inR, outL, outR, gain)` (float or double) and
`process(in, out, frames, gain)` (stereo pointer pairs, float or double,
in-place fine; pass one pointer twice for mono) compute the same per-sample
result, so block size never changes output. `gain` is clamped to 0…4 (NaN
is 0). An encode multiplies it **before** its curve, the order of
`console9::Channel`'s Unity staging (a fader driving the encode). A decode
multiplies it **after** its curve; the default 1.0 is the neutral decode.
There are no internal ramps: the caller passes the per-sample gain.

Per sample and channel: nonfinite input becomes 0 (an intentional deviation
from upstream NaN propagation); `|x| < 1.18e-23` is replaced by the stream
word × 1.18e-17 (upstream's denormal guard, using the state before this
sample's xorshift); then gain and curve; then the xorshift advances. Float
output adds upstream's 32-bit dither (`ldexp(1, e + 62)` for
`pow(2, e + 62)`, the same long-double expression as `libs/console9`);
double output advances the stream without adding dither, as upstream does.
Silence is therefore seeded noise near −150 dBFS, not zero.

`setAlgorithm` and `setStaging` apply from the next sample and never touch
the streams; out-of-range values fall back to `Original` / `Native`.
`reset(Seeds)` restarts the streams (words below 16386 are clamped).
`carry(old)` takes over another stage's current streams, so a stage rebuilt
or re-selected by a plan swap continues the sequence the old stage was on;
it keeps its own algorithm and staging. `seedsFor(projectSeed, salt)` is
`console9::seedsFor`'s derivation (SplitMix64, clamped to 16386).
`encodeCurve`/`decodeCurve` expose the bare curves (clamps and scales, no
gain, guard or dither) for analysis.

## Verification

`everyconsole.tests` (label `rt`):

- **Native null, bit-exact** against the unmodified upstream processors in
  float and double, blocks 1/7/64/512/4096, 44.1 and 96 kHz content: swept
  sine and noise −60…+12 dBFS, hot noise to ±4, values either side of the
  float and double denormal thresholds, signed zeros and digital silence.
  `Console6` vs `Console6Channel`/`Console6Buss`; `BShifty` vs
  `PurestConsole3Channel`/`PurestConsole3Buss`; `Original` encode vs
  `EveryConsole` with A = 0 and `ConsoleZero` decode vs A = 1. Only those two
  EveryConsole cases are reachable: upstream selects with
  `(int) A*11.999`, which is `((int) A) * 11.999` (see
  `third_party/airwindows-everyconsole/README.md`); a test proves A = 0.1…
  0.99999994 all run case 0. BShifty uses `std::pow` as upstream does:
  repeated products differ from it in most samples.
- **All twelve stages** in both stagings against independent statements of
  the equations (relative error < 1e-13 over ±3, ±10, ±100), through both
  the stages and `encodeCurve`/`decodeCurve`.
- **Unity level**: each encode and decode within 0.001 dB at ±1e-4 and
  ±1e-6; all 36 encode × decode pairs within 0.002 dB (measured worst
  0.00029 dB); each curve against `console9`'s Unity Channel and Buss on
  the other side within 0.002 dB.
- Matched Unity `SinAsin` and `Console6` single-track null < 1e-14.
- Unity hot input (±10, ±100, ±1e300, ±∞, NaN; gains 1 and 4) finite and
  within the bounds above on all twelve stages; nonfinite equals zero input.
- Gain order and clamping; float dither versus double stream advance;
  `reset`, `carry` and block sizes 1/32/512 bit-identical; seeds equal
  `console9::seedsFor`.
