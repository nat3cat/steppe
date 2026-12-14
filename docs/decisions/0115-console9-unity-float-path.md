# ADR-0115: Polynomial curves and double-precision dither for Console 9 Unity

**Accepted 2026-12-14.** Amends [ADR-0019](0019-console9-strips.md) §9. See
[Console 9 README](../../libs/console9/README.md) and
[Console 9 verification](../../libs/console9/VERIFICATION.md).

## Context

Profiling the Unity signal path on x86-64 Linux showed two costs on every
channel. The transfer function calls `log1p` and `expm1` at ordinary mix
levels. Dithering through `long double` moves the calculation between SSE
and x87. ADR-0019 §9 required reference arithmetic for both staging modes.

## Decision

Keep the reference comparison on Native staging. For float I/O on Unity
stages with curves enabled, use a double-precision dither calculation with
the same xorshift32 stream and exponent scale. Use the polynomial below
for pre-curve magnitudes `t ≤ 0.25`. On encode the test includes gain and
the 0.618033988749895 scale. On decode it uses the input magnitude.

Interpolate `h(t) = (1 - (1 - t)^a) / t - 1` at 11 Chebyshev–Lobatto
nodes, setting `h(0) = a - 1` for the stage's binary64 exponent. Evaluate
`t + t · h(t)` by Horner's method without contraction and restore the sign.
Above the cutoff use the reference curve, including saturation at unity.
Each lane selects its own result. Skip the polynomial if both lanes are
loud and bound a discarded lane's argument to 1 to prevent overflow.

## Consequences

The four Unity float stages may round differently from earlier renders.
Tests bound the curve's relative error to `2e-14` on sampled inputs and the
step across the cutoff to four binary64 ULPs. Repartitioning a render must
preserve samples, including ramps and dither. Native staging, double I/O,
linear mode and EveryConsole are unchanged.

## Alternatives considered

A block-wide cutoff changes the result when block boundaries move.
Extending the polynomial to unity would increase its degree near the
vertical tangent of the decoder. Keeping extended-precision dither would
retain the measured conversion cost on x86-64 Linux.
