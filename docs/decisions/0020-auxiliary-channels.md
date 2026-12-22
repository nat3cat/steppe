# ADR-0020: Strips are stereo with extra channels beside them

## Decision

- **A strip has a main pair and up to 126 auxiliary channels.** Fader, pan, console, meters and the parent
  take the pair. Auxiliary channels are plain audio inside the strip. A route can read and write any of
  them.
- **Pins say which channels a plug-in reads, writes and is keyed by.** Its latency is applied to the
  strip's other channels, so they stay together.
- **A sidechain is a route to a plug-in** (`route.add {fx}`), without channel numbers. It is aligned with
  the audio at that plug-in. It follows the source's mute after the fader, but ignores solo: soloing the
  bass must not stop its compressor from hearing the kick.
- **An instrument's further outputs get channels of their own** when it is added, and the routing matrix
  shows them by name. Effects stay as they are until someone pins them.
- **Mono plug-ins meet the pair in the host**: half the sum in, the same signal out on both sides. A
  plug-in with a layout nobody can connect passes audio through with a warning; it never stops the plan.

## Alternatives

- **N-channel buffers everywhere,** as in REAPER: a rewrite of every path, and no clear meaning for pan and
  encoding beyond two channels.
- **Only channel numbers for sidechains:** possible with pins, but people and agents say "key the
  compressor with the kick".
- **Refusing mono plug-ins:** one of them used to silence the whole project.
