# Console

The curves of the mixer's sums, `supple::console9` and `supple::everyconsole`:
ports of Airwindows consoles in their original order of operations, copyright
© 2018 Chris Johnson, MIT (`LICENSE`). Why the mixer has them and how they are
staged is in [ADR-0019](../../docs/decisions/0019-console9-strips.md). The unmodified
originals are in `third_party/airwindows-everyconsole/`, for the tests only.

An encoder ends a strip, and a decoder begins a buss. One channel into one buss
comes out as it was, or nearly; the character is in the summing, since a buss
decodes a *sum of encoded* signals. A stage has a curve, a scaling and two dither
streams, and no filter, so nothing depends on the sample rate or the block size.
Nothing allocates or locks.

## The curves

| | from | encode, x ≥ 0 | decode, x ≥ 0 |
|---|---|---|---|
| Console 9 | Console9Channel/Buss | `1 − (1 − x)^φ`, clipping at 1 | `1 − (1 − x)^(1/φ)` |
| `Original` | EveryConsole 0/1 ("Retro") | `x − (0.83x)³` | `x + (0.885x)³` |
| `SinAsin` | EveryConsole 2/3 (Console 8, PurestConsole) | `sin x` | `asin x` |
| `Console6` | Console6Channel/Buss | `x(2 − x)` | `x / (1 + √(1 − x))` |
| `Console7` | EveryConsole 6/7 (Spiral) | `0.8·sin(x·x)/x + 0.2·sin x` | `0.618·asin(x·x)/x + 0.382·asin x` |
| `BShifty` | PurestConsole3Channel/Buss | `x − x³/8 + x⁵/128 − x⁷/4096 + x⁹/262144` | `x + x³/4 + x⁵/8 + x⁷/16 + x⁹/32` |
| `ConsoleZero` | EveryConsole 10/11 | `(x/2)(2.8274 − x)` | `2x / (3 − x)` |

Console 9, SinAsin and Console6 undo themselves. With the others a single track
already changes a little at full scale: up to −4.4 dB with Original, +1.3 dB with
BShifty.

`console9.h` also has the mixer's fader law: `f(t) = t²` above unity and
`1 − (1 − t)²` below, with `t` from 0 to 2, so it spans silence to +12.04 dB.

## Use

```cpp
using namespace supple;
console9::Channel channel;                        // at the end of a strip; Buss at a buss's start
channel.setStaging(console::Staging::Unity);
channel.reset(console::seedsFor(projectSeed, stripSalt));
channel.set(console9::faderGain(volumeDb));
channel.process(inputs, outputs, frames);

everyconsole::Encode encode;                      // Decode is the same
encode.setAlgorithm(everyconsole::Algorithm::Console6);
encode.setStaging(console::Staging::Unity);
encode.reset(console::seedsFor(projectSeed, stripSalt));
encode.process(inputs, outputs, frames, faderGain);
```

- **`Staging::Unity`** is what the mixer uses. A quiet signal passes every encoder
  and every decoder at its own level, so any two can be combined without a change
  in level (within 0.002 dB at −80 dBFS). Inputs are limited where a curve would fold
  back or grow without bound.
- **`Staging::Native`** (the default) is Airwindows' arithmetic and scaling, for
  comparison with the originals.
- Gain, 0 to 4, goes **before** an encoder's curve and **after** a decoder's.
  Console 9 can ramp gain and pan over exactly the samples given; the others take a
  gain for each call.
- **`setLinear(true)`** is "Console 9 off": the same gain and ramps without curve,
  clipping, noise or dither. A linear Unity pair at 0 dB passes every bit. Switching
  is not smoothed; the engine crossfades.
- `reset` restarts only the dither. The salt names the strip, stage or send, never
  the order workers run in, or renders stop being repeatable. `carry(old)` continues
  another stage's streams, so that a new plan does not interrupt them.

## Differences from Airwindows

- Console 9's ramps are ours and per sample; Airwindows interpolates across the
  host's block, which makes the result depend on the block size.
- NaN and infinity count as silence instead of spreading.
- Console 9's Unity float stages compute the curve with a polynomial below 0.25 of
  full scale and the dither in double precision. Louder samples use the exact curve.
  Each sample decides for itself, so block size still does not matter.
- With curves on, silence is not bit-zero, as in the original: denormals become noise
  near −150 dBFS, and every float sample is dithered. Silence detection needs a
  threshold.
- Of the original EveryConsole only cases 0 and 1 can be reached: it computes
  `(int) A*11.999`. The other curves are compared with their own plug-ins, or with
  their equations.

## Tests

`console.tests` compares the ports with the originals, in float and double. Console 9
is bit-identical at a block size of one, at every fader and pan step. At larger blocks
the only differences come from the original's interpolation: with its coefficients the
port reproduces every sample. The largest, 5.5e-8, is at hard right, where rounding
leaves the original a tiny left gain. The other curves are bit-identical in Native
staging.

On Windows everything here is compiled with `/clang:-fno-builtin-pow`: clang-cl
otherwise folds `pow` differently at different call sites.

`console9-bench` (release preset) prints nanoseconds per stereo frame. One float stage
costs about 0.15 % of a core at 48 kHz.
