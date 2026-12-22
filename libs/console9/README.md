# Console 9

`supple::console9` is an original-order port of Airwindows Console 9 Channel
(encode) and Buss (decode), copyright © 2018 Chris Johnson, MIT (`LICENSE`).
Why the mixer uses it and how it is staged: ADR-0019. The reference source is a
separate test-only target; nothing of it is linked into the library.

## What it does

The two stages are a matched pair of memoryless curves with a fader in front.

- **Encode:** `E(u) = ±(1 − (1 − |u|)^φ)`, clipping at ±1, with φ = 1.618….
- **Decode:** its exact inverse, `D(v) = ±(1 − (1 − |v|)^(1/φ))`.

One channel into one buss is therefore linear. The character is in the summing:
a buss decodes a *sum of encoded* signals, so coincident peaks expand compared
with a linear sum until the decode clips. Nothing depends on the sample rate.

The fader is Airwindows' own curve: `f(t) = t²` above unity and `1 − (1 − t)²`
below, with `t` from 0 to 2, so it spans silence to +12.04 dB.

## Use

```cpp
supple::console9::Channel channel;
channel.reset(supple::console9::seedsFor(projectSeed, stableStageSalt));
channel.set(supple::console9::faderGain(volumeDb),
            supple::console9::nativePan(panPercent), rampSamples);
channel.process(inputs, outputs, frames);
```

- `Channel` and `Buss` take stereo pointers, `MonoChannel` and `MonoBuss` one;
  float or double, in place or not. Nothing allocates.
- **`Staging::Unity`** is what the mixer uses: no pan stage, an encode driven by
  `x · gain · 0.618` and ×φ after the decode, so a pair is unity for small
  signals. **`Staging::Native`** (the default) is Airwindows' own staging, kept
  for the null tests.
- **`setLinear(true)`** is "Console 9 off": the same gain and ramps without
  curve, clipping, noise or dither. A linear Unity pair at 0 dB passes every bit.
  Switching is not smoothed; the engine crossfades plans.
- Gain and pan ramp over exactly the samples given and do not depend on how the
  block is split. Stages belong to one audio thread.
- `reset` restarts only the random streams. The salt must identify the strip,
  stage or send, never the order workers run in, or renders stop being
  repeatable.

## Differences from Airwindows

Arithmetic order and decimal constants follow the original. On purpose:

- Ramps are ours and per sample; Airwindows interpolates across the host's
  block, which makes the result depend on the block size.
- Non-finite input counts as silence instead of spreading.
- Unity float stages compute the curve with a polynomial below 0.25 of full
  scale and the dither in double precision. Louder samples use the exact curve.
  Each lane decides for itself, so block size still does not matter.

Kept on purpose, and surprising: with curves on, silence is not bit-zero. The
original replaces denormals with noise near −150 dBFS and dithers every float
sample, so silence detection needs a threshold.

## Tests

`console9.tests` nulls the port against the reference at every fader and pan
step, in float and double. At a block size of one the output is bit-identical.
At larger blocks the only differences come from the reference's block
interpolation: feeding its coefficients to the port reproduces every sample. The
largest, 5.5e-8, is at hard right, where rounding leaves the reference a tiny
left gain. The suite also covers ramps split at any point, five-channel sums, the
polynomial's accuracy and symmetry, seeds, mono and linear mode.

On Windows both sides are compiled with `/clang:-fno-builtin-pow`: clang-cl
otherwise folds `pow` differently at different call sites.

`console9-bench` (release preset) prints nanoseconds per stereo frame. One
float stage costs about 0.15 % of a core at 48 kHz.
