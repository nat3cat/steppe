# Music code

[ADR-0121](../decisions/0121-music-code.md) sets the design. The
[musician's guide](../../skill/guides/music-code.md) gives the function
signatures, units and complete examples. The
[command reference](../../skill/generated/engine/music.md) is generated from
the registry. Both the editor and MCP use that registry.

## From source to a performance

`music::compile` reads a UTF-8 program and a `Context`. The context supplies
the tempo and meter map, the project harmony at a requested beat, sample rate,
start, duration, seed and control values. All timeline coordinates use quarter
beats. In the score, zero is the first beat of the complete source. The
timeline rounds the two absolute ends of each interval to frames separately.
This keeps consecutive notes aligned through tempo ramps and at off-grid
starts. Notes written to the piano roll use 960 ticks per quarter beat.

Each compilation creates a fresh restricted Lua 5.4 state. It accepts text
only, has no command dispatcher, and closes before the compiled program is
returned. Score functions build a list of events. Signal functions construct an
acyclic graph. The compiler walks each root iteratively, shares equivalent
deterministic operations within a voice and keeps independent random sources
distinct. Reusing a noise handle within an expression reuses the same samples.
The resulting immutable `Program` owns the execution plan. `score()` gives
read-only access to its events, control declarations, named instruments,
work estimates and optional MIDI sequence.

`render` runs offline in native code. Each strike gets its own oscillator,
filter, envelope and random state. Noise streams depend on the seed, strike
and random node, so adding a deterministic partial leaves them alone. The
dry path includes note gain, pan, master gain and an end taper. A separate mix
uses the per-note send amount to feed the shared echo and room. Release and
effects are bounded by the specified length. There is no normalization.
`renderEvent` uses a zero-based event index and preserves the strike's random
stream and release while omitting the shared effects. A MIDI preview uses a
reference sound. Written MIDI plays through the destination track.

A named voice can be compiled separately by `music::instrument`. This emits
a standalone DSP script and a map from knob names to parameter keys. Only
the voice and the controls it actually reads participate in the script's
identity. The generator quotes names and emits expressions from the graph.
No score text executes on a device thread. A short note probes for invalid
samples before export. Playing a key can change articulation, polyphony and
the random stream relative to the original performance.

## Bounds and errors

| Resource | Bound per program |
| --- | --- |
| UTF-8 source | 1 to 65,536 bytes, no NUL |
| Lua | 8 MiB, at most 4 KiB per string allocation, 2 million VM instructions |
| Controls and named instruments | 64 controls, 32 instruments, names of 1 to 64 UTF-8 bytes |
| Signal graph | 32,768 constructed nodes, 1,024 per lowered voice, 131,072 across voices |
| Playable voice | 192 lowered nodes and up to 64 simultaneous voices |
| Events | 16,384 |
| Duration and rate | Above 0 through 4096 beats at 8,000 through 384,000 Hz |
| Audio render | 1 to 12 million frames and at most 800 million node samples |

The cost of an event is its rendered frame count including release multiplied
by the number of nodes in its lowered graph. Inspection can report an
over-budget score. An isolated event must fit on its own. MIDI generation
does not depend on the cost of rendering the reference sound.

Callers may pass a cancellation predicate. The VM hook checks it every
thousand instructions. Rendering checks it between blocks. Errors use
`supple::Result` with a path, hint and source location when available.
The saved performance is authoritative across builds. Regenerating on a
different platform can give small differences in floating point results.
