# ADR-0119: Scheduling pitch-preserving playback across audio blocks

**Accepted 2026-12-14.** Amends [ADR-0045](0045-master-playrate.md),
[ADR-0117](0117-playrate-edit-agreement-and-converter-lookahead.md) and
[ADR-0118](0118-priming-launched-audio.md). Contracts:
[engine.md](../specs/engine.md) §1.4.2 and Master playrate DSP building blocks.

## Context

Computing a full 30 ms synthesis hop in one 64-frame callback can miss the
deadline. The existing split mode spreads work across the full hop, adding
1440 frames of lookahead at 48 kHz. Its silence shortcut also counts input
frames. At 4x, two analysis windows of silent input elapse in half a window
of output, while earlier sound still contributes to the overlap. Bypassing
synthesis then cuts off the tail. An energy threshold also risks discarding
very quiet audio.

## Decision

Use a streaming-only Signalsmith Stretch preset with the same 120 ms window
and 30 ms hop. Distribute each hop's work over its first `D` output samples
and finish all steps by sample `D - 1`. Choose 10 ms rounded up to 64 frames
and cap it at the number of complete quanta in a hop. This leaves enough
time for a hop that must reanalyse the preceding spectrum while keeping the
extra lookahead short. Existing presets and whole-file exports are unchanged.

| Sample rate | D | Output lookahead | Prime calls | Launch warm-up |
|---|---:|---:|---:|---:|
| 8 kHz | 128 | 608 | 10 | 704 |
| 44.1 kHz | 448 | 3094 | 49 | 3200 |
| 48 kHz | 512 | 3392 | 53 | 3456 |
| 96 kHz | 960 | 6720 | 105 | 6784 |

All durations in the table are frames. The analysis lead stays at 60 ms of
source audio. Priming adds no graph or device latency, but an unpredicted
launch can now require 53 immediate calls at 48 kHz. The control thread
prepares likely switches under [ADR-0118](0118-priming-launched-audio.md).
The preset supports reset, seek and process only. With `D = 0` it computes
each hop at once and serves as a continuous reference.

## Preserving tails and phase

In the split stream, skip work only with the default generator when the
current input and the preceding window plus one hop are exactly zero. This
covers every sample the two analyses might read. Configuration, reset,
seek or nonzero input clears the count. Require a new spectrum without a
seek, frequency mapping or formant processing. Compute the first blank hop
and check that bands and predictions reached zero before skipping any FFT.

For subsequent blank hops, `synthesiseSilence()` adds the usual window
products so pending overlap drains with the same gain. For a time factor
above two, advance SplitMix64 by the two phase draws per adjacent band pair
that the predictor would have made. This takes one integer step per float
draw or two per double draw, advanced together in constant time.
`test_playrate_dsp.cpp` checks that the delayed stream matches the reference
bit for bit through quiet passages, ramps, zero-length inputs and seeks.

## Fractional rate endpoints

Subtracting positions on opposite sides of a power of two or subtracting a
large clip origin can round legal 0.25x and 4x steps outside their bounds.
Allow `2^-14` of a frame per step (1/16 of a tape phase) without moving the
clock. Clamp the tape bank to 0–12. The allowance covers rounding below
`2^35` project frames and totals only 1/256 frame per quantum. The existing
512-frame tape window and 257-frame stretch input still suffice. Both
readers reject larger jumps and non-finite advances before conversion.
