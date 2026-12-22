# ADR-0051: Latency is compensated by reading ahead

## Decision

- What is known in advance (items, MIDI, automation) is **played earlier by the latency between it and the
  output**. Live input is not delayed to wait for it.
- The schedule is solved backwards from the outputs. Where a signal splits and meets itself again, the
  shorter path is still delayed; a single path never is.
- All outputs share one latency, the largest, so masters play in step.
- **Arming and monitoring never change the timing**, only which thread does the work.
- Every plug-in gets the transport as it is at its own input.
- A take is placed by what the player heard: the output's latency plus the device's.

## Why

Delaying everything to the slowest path made a singer hear themselves late because of a limiter on some
other track.

## Alternatives

- **Leaving live strips out of the solve:** the timing changes when someone arms a track.
- **Moving only audio and MIDI:** automation and plug-ins would then be out of step with them.
- **Separate chains for monitoring and playback:** two states of the same plug-in.
