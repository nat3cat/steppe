# Music inlets

**Status:** Implemented in `libs/music/src/compile.cpp` (`inlet`), tested in
`libs/music/tests/test_music.cpp`.

An inlet is a named, ranged input to a voice that a rack or modulation source
drives. In [music code](music-code.md) it is a checked spelling of `knob` with
its arguments in range order:

```lua
local cutoff = inlet("Cutoff", 200, 8000, 1200)   -- name, min, max, default
-- is exactly
local cutoff = knob("Cutoff", 1200, 200, 8000)    -- name, initial, min, max
```

## Lowering

`inlet(name, min, max, default)` is checked in its own argument order (below),
then lowered to `knob(name, default, min, max)` by reordering the four
arguments and entering the same declaration code. Nothing about an inlet
survives compilation:

- The score's `controls` entry is identical: the same name, initial value,
  minimum, maximum, resolved value and `signal = true`.
- The graph gets the same `knob` node at the same position, so evaluation
  order, sharing and node budgets are unchanged.
- `music::instrument` writes the same script, so the plug-in `id`, `script`,
  `source`, `fingerprint` and parameter map (knob name to semantic patch key)
  are identical to the equivalent knob voice. No generator version changes.
- `music::voiceSource` writes `knob(...)`. The portable `voice.lua` never
  contains `inlet`, so it reads the same in any build that knows `knob`, and
  a voice written either way installs as one voice.
- Rendering is bit for bit the same.

The program's own source hash still covers its text, so an inlet score and a
knob score are different programs that build the same voice.

## Rate

An inlet runs at rack-control rate, the rate of every knob: the generated
script declares one continuous parameter and each voice reads it through
`forVoice`. On the score renderer it holds the control's resolved value,
plus any performance turn for that strike. It is not an audio-rate input and has no smoothing of its own.
Use a signal operand (`sine`, `adsr`, ...) for audio-rate motion inside the
voice.

## Values and modulation

The default is the declared default. A value supplied in the compile
context (`Context::controls`, recalled defaults) replaces it exactly as for
a knob, including the `music.control` refusal at `/controls/<name>` for an
out-of-range value. Playing a performance `turn` on it follows the knob
rules in [music code](music-code.md).

Modulation uses the existing FX parameter routing: on an installed voice the
inlet is the ordinary continuous parameter under its semantic patch key, so
automation, `modulate` and other host parameter modulation address it
like any knob. Inlets add no routing, no new command and no registry entry.

## Checks

All failures point at `/source` with the line of the call.

| Call | Code | Message |
| --- | --- | --- |
| Not exactly four arguments | `music.arguments` | `use inlet(name, min, max, default)` |
| Name not a string, empty, over 64 bytes, NUL or bad UTF-8 | `music.arguments` | as for `knob` |
| `min`, `max` or `default` not a finite number | `music.arguments` | as for `knob` |
| `min >= max` | `music.control` | `an inlet needs min < max: ...` |
| `default` outside `[min, max]` | `music.control` | `an inlet default must lie in [min, max]: ...` |
| Name already declared by `knob`, `control` or `inlet` | `music.control` | as for `knob` |
| More than 64 controls | `music.limit` | as for `knob` |
| Used outside a voice (score scope) | `music.output` | as for `knob` |

Range failures carry the hint
`use inlet(name, min, max, default), e.g. inlet('Cutoff', 200, 8000, 1200)`.
Because the range is checked before lowering, knob-ordered arguments such as
`inlet("X", .5, 0, 1)` are refused rather than silently reinterpreted.

`inlet`, `knob` and `control` share one namespace and the per-program limit
of 64 controls.
