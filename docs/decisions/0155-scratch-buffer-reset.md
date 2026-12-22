# ADR-0155. Let generated delay memory skip the reset clear

**Status** Accepted for development on 2026-12-17. Amends
[ADR-0113](0011-stock-plugins-from-template.md) for one internal type.
Contracts: [DSP scripts](../specs/dsp-scripts.md#the-compiler-and-the-runtime) (reset image),
[music-delay](../specs/music-delay.md) (live pools), `supple/script.h`.

## The problem

A host reset returns a Script Player instance to its prepared state on the
audio thread (`suite::Generation::reset()`). ADR-0113 keeps an all-zero
`Buffer` in the reset image as its size alone, but the reset still clears
the live storage with `memset`. That is right for a `Buffer` in general:
a script may read any element after a reset and must find a zero there.

A music voice whose delays exceed the classic pool's 0.34 s gets one
`Buffer<double>` per voice slot (`delayLargePoolSource()`), up to 8 s of
lines per voice and 64 slots: 187.5 MiB at 48 kHz, 750 MiB at 192 kHz.
Measured on a Release build (`copyAudioState` from the prepared image, as
`Generation::reset()` does; Intel Core Ultra 5 225F, median of 15):

| Pool | Memory | Reset before | Reset after |
| --- | --- | --- | --- |
| 8 s, 8 slots, 48 kHz | 23.4 MiB | 3.6 ms | < 0.1 µs |
| 8 s, 64 slots, 48 kHz | 187.5 MiB | 33.5 ms | 0.1 µs |
| 8 s, 64 slots, 96 kHz | 375 MiB | 31.7 ms (88 ms max) | 0.2 µs |
| 8 s, 64 slots, 192 kHz | 750 MiB | 36.2 ms (55 ms max) | 0.3 µs |
| Classic, largest layout, 384 kHz | 56.3 MiB | 2.9 ms (6.7 ms max) | unchanged |

A 256-frame block at 48 kHz lasts 5.3 ms. Every one of those clears is
also unnecessary: the pool's lanes record how many samples each pushed
since its start (`fresh`), a tap older than that reads 0, and the reset
restores every lane to `fresh = 0`. No sample written before the reset can
be read after it.

## Decision

Add one internal runtime type, `ScratchBuffer<double>`: a `Buffer<double>`
in layout, intrinsics, sizing and memory accounting, whose copy from a
prepared image leaves its contents as they are. The image keeps it as its
size alone, without scanning or copying it. Every other copy (an editor
instance, a test's saved state, a different size) is a `Buffer`'s. The
compiler accepts it for `double` only; it is not in the language guide's
list of types to use, and its name is reserved like every runtime name.

The large pool's text declares `Array<ScratchBuffer<double>, slots>`. A
reset then writes only the lane table: at most 64 slots × 64 stages × 24
bytes = 96 KiB whatever the rate (`delayLargePoolResetBytes()`).

The classic pool keeps `delayPoolSource()`'s text byte for byte, and so its
`Buffer` and its clear (at most 64 MiB at 384 kHz), because changing a
byte would change every installed instrument's ID (ADR-0153). Ordinary
`Buffer`s, and so every existing script, reset exactly as before.

## Consequences

- Generated large pools reset in bounded time, independent of the rate and
  of their memory.
- After a reset a `ScratchBuffer` holds stale samples. Correctness rests on
  the code that uses it never reading an element it has not written since
  the reset. The delay pool's age rule guarantees that, and
  `music-delay-reset.tests` checks it against a freshly prepared pool after
  filling every ring; a hand-written script gets no such guarantee, which is
  why the type is internal.
- The JIT, the interpreter and a source export run the same runtime
  `operator=`, so all three restore alike.
- A user `struct ScratchBuffer` is now refused (`script.name.builtin`), as
  every runtime name is.

## Alternatives considered

- **Clear lazily, chunk by chunk, on first touch after a reset.** Keeps
  every script's semantics, but adds a check to every `Buffer` access and
  only spreads the same clear over the next blocks; one block touching all
  of the memory still pays it all.
- **A `Buffer` method or flag.** Changes `Buffer`'s layout or hides a bit
  in it for every script; a distinct type changes nothing for them.
- **Build the pool on `DelayLine`.** Its reset is already O(1), but its
  Hermite taps and power-of-two rings differ from `DelayNote`, and the
  live pool must play the offline arithmetic bit for bit.
- **Compiler proof that a buffer is written before it is read.** The proof
  rests on run-time indices and lane state; no sound analysis of the
  subset would find it.
- **Change the classic pool too.** Its text is fixed by installed IDs; it
  stays within 3 ms median at 384 kHz.
