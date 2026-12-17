# Music graph reuse

This page is the contract for how score Lua ([music code](music-code.md))
reuses signal nodes and voices when a program builds the same voice for many
notes. It answers review item 3.2: an 8000-note loop that writes the voice
inline compiles like the same loop with the voice hoisted.

```lua
for i = 0, 7999 do
  play(sine(pitch) * decay(.1) + sine(pitch * 2) * decay(.05), i * 0.0005, 60, 0.0005)
end
```

## Rule: nothing changes below the limits

A program that compiles without reuse compiles to exactly the same plan:
the same node ids in construction order, the same voice for each event,
the same `original` root of each voice, and so the same trace addresses,
stage edits, word edits, noise seeds and unison numbers. Reuse only applies
where the program would otherwise fail with `music.limit`.

## Call sites

Each constructed node records its **site**: the Lua function prototype and
bytecode position of the call or operator that made it. Lua's public debug
API gives only a line, and one line can hold several calls that a stage
edit must keep apart, so the compiler reads the vendored Lua's call frame
(`callSite` in `libs/music/src/compile.cpp`). Nodes made outside Lua code
have no site.

A node's **canonical id** is the id of the first node with the same site,
operation, numbers (by bit pattern, so `-0` and `0` differ), canonical
inputs, line, implicit Q and stereo side. A node with no site, a `noise()`
or `drift()` node, and anything built on one of them is its own canonical
node, so every random source stays independent.

## Nodes

Every construction gets a fresh id until the program has made 32,768 nodes
in addition to the built-in inputs. Beyond that a construction may instead
return the earlier node with its canonical key. Otherwise it fails with the
same `music.limit` error as before. Both sides of a stereo operation reuse
one earlier pair, or neither does.

Reuse never crosses a name:

- A root named by `instrument()` is removed from the table, so no later
  construction returns it.
- `instrument()` refuses a signal that has already stood in for a later
  construction (`music.instrument`), because naming it would name both
  uses. Build the instrument's signal once, before the note loop.

## Voices

Lowering a root lists its reachable nodes in id order. The list of their
canonical ids is the voice's **shape**. Equal shapes lower to equal voices
apart from the root (`Voice::original`) and the unused `partner` ids.

- Only a new shape counts against the limit of 131,072 lowered nodes.
  Every new shape is kept in the compiler's shape table, so the table
  holds at most that many ids.
- Lowering is also counted in total. Once that total passes 131,072, a
  repeated shape is charged to the score's instruction budget at one unit
  per node, like other native work. Within the first 131,072 nothing is
  charged, as before.
- Each root keeps a voice of its own while the kept voices total at most
  131,072 nodes. Beyond that, a root of a repeated shape plays the voice of
  the first root of that shape. A named instrument always keeps its own
  voice and never lends it to another root. Noise is seeded per event from
  the event's start, key, unison number and the node's position in the voice,
  so sharing changes no sample.

`buffer.render` lowers a signal it has not scored without keeping the voice.
Rendering the same signal again finds its shape and charges no further
expansion. Rendering many different signals still reaches the limit.

## Editing

Reuse follows sites, so two identical calls on one line stay separate, and
a different value at one site (`decay(i % 2 == 0 and .1 or .2)`) is a
different node. Stage edits still require the edited source to recompile to
exactly the requested change. Changing a call inside a loop changes every
note that ran it, so such an edit is refused as before.

## Limits and gaps

- A voice with `noise()` or `drift()` built inside the loop is not reused,
  so a loop of thousands of such notes still reaches the node limit. Hoist
  the voice, or name it with `instrument()`.
- Trace addresses of notes past the voice limit are those of the first note
  with the same shape. Below the limit they are unchanged.
- A hoisted subexpression shared by thousands of distinct per-note wrappers
  is lowered once per wrapper and charged as work after the first 131,072
  nodes.
