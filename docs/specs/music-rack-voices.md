# Rack voices: continuous pitch, pressure and per-voice knobs

This page is the contract for playing an instrument in a rack's Plugin
module ([rack.md](rack.md) §5, §6) voice by voice: a held note follows its
pitch cable, every voice hears its own pressure, and a cable into one of
the plug-in's per-note parameters reaches each voice with its own channel.
It is how a generated Music instrument ([music-code.md](music-code.md),
Script Player) played from a rack gets the same per-voice gestures a
written performance gives it (ADR-0133 turns, ADR-0148 pressure), without
new engine paths: CLAP note ids, note expressions and per-note `param_mod`.

## Opt in: `per_voice`

The Plugin module has one knob of its own, `per_voice` (a switch, off by
default, hidden from the knob list and from cables). Off, a patch plays
exactly as before this page: every key is struck at
`round(60 + 12 × pitch)` with note id −1, a pitch cable moves nothing
while a gate is held, and a cable into a plug-in parameter sends the sum of
its cables' first channel for the whole plug-in. Saved patches carry no
`per_voice` and are unchanged.

- `module.add {plugin, params: {per_voice: true}}`, `module.set {module,
  params: {per_voice: bool}}` and `rack.patch` (a plugin module's `params`)
  accept it; any other key in a plugin module's `params` is refused with
  `rack.param` (its knobs are its plug-in's: `fx.set`). Canonical: only
  `true` is written. `rack.get` lists it in the module's `params`.
- A rack preset keeps it (a preset's plugin module `params`); an unknown
  key loads with a `rack.preset_knob` warning.
- In the GUI, a Plugin module whose plug-in plays notes (or a generated
  Music voice) has **Per-voice expression** in its right-click menu, after
  Edit in music code: checked while `per_voice` is on, a pick toggles it with
  one `module.set {module, params: {per_voice: bool}}` (one undo step).
  Disabled while several modules are selected; an effect does not offer it.
- A knob edit on a running rack reaches the module without a recompile,
  and takes effect as described in [Switching](#switching-while-notes-sound).

### Switching while notes sound

The module plays in one mode at a time, the mode in force. It adopts the
knob's value:

- at a rack grid point (32 frames) at which no voice holds a key (every
  gate has fallen, or its cable has gone), checked before that grid
  point's events; or
- at once, when its plug-in starts over (a new or replaced instance, a
  reset such as a seek, or a fault): the plug-in then holds no note, and
  no modulation, from the module.

Until then held notes, and notes struck meanwhile, use the previous mode:
their pressure, tuning and amounts keep their addressing, and the global
pass keeps sending (or withholding) the per-note parameters' global
amounts. A held note therefore never hears its modulation twice (per note
and globally) or loses it. At the switching grid point the global pass
sends the per-note parameters' global amounts (switching off) or sets them
back to 0 (switching on), before any strike in that call. A patch whose
gates overlap without a gap keeps the previous mode until they all fall
together. A release tail sounding at the switch keeps its last per-note
amount and hears the global change, like any tail under global
modulation.

## Inlets

| Port | Kind | Off | On (`per_voice`) |
|---|---|---|---|
| `gate` | poly gate | Each channel is a voice: rise ≥ 0.5 strikes, fall < 0.25 (or its cable going) ends it. | The same; each strike gets its own note id. |
| `pitch` | poly pitch, octaves from C4 | Read at the rise only: the key. | The key at the rise, then the voice's CLAP **tuning** expression `60 + 12 × pitch − key` semitones (clamped to ±120), so the note glides with the cable. At the strike the tuning is the rounding remainder (±0.5), so the note sounds at the exact pitch. |
| `velocity` | poly unipolar, normal 0.8 | Read at the rise. | Read at the rise. |
| `pressure` (new) | poly unipolar, 0..1, normal none | While a voice sounds, its CLAP **pressure** expression, addressed by key (port 0, channel 0, the key, note id −1): unisons on one key share it, as MIDI poly pressure does (ADR-0148). Unconnected: nothing is sent to a note never pressed; a held note that was sent a pressure is sent 0 once its cable goes (if the module and plug-in survive the edit). | The same value, addressed to the voice's note id. |
| `fx_N.<param>` cables | per parameter, ≤ 16 cables | Sum of the cables' channel 0, times the parameter's CLAP range, as a global `param_mod`. | A parameter the plug-in marks `CLAP_PARAM_IS_MODULATABLE_PER_NOTE_ID` (Script Player: every `polyModulated()` knob, which includes every generated Music knob) gets, per sounding voice, the sum of its cables' channel c (a mono cable reaches every voice; past a poly cable's channels, 0) as a per-note `param_mod` to that voice's note id, and no global amount. Other parameters keep the global amount. |

A mono cable into `pitch`, `pressure` or `velocity` serves every voice.
Values are clamped (pressure 0..1); a non-finite value sends 0.

## Timing

Everything follows the rack's 32-frame grid, so renders do not depend on
where host blocks split it (as the existing modulation, rack.md §4.2):

1. At each grid point, before any note event of the call, every sounding
   voice is sent what changed since it last heard: pressure (0 once its
   cable went), then (per voice) tuning, then per-note amounts (a
   parameter whose cables went goes back to 0 once). Values are read at
   the grid point. A `per_voice` switch is adopted first, only while no
   key is held (Switching while notes sound).
2. At a strike (any frame), the note-on, then at the same frame and
   immediately after it the voice's starting tuning, pressure and amounts
   that differ from neutral (0). A new CLAP note starts neutral, so a
   stolen or re-struck voice never inherits another note's values.
3. A voice's release ends what it is sent: nothing is sent to a voice
   after its gate falls (its release tail keeps the last values).
4. Global modulation keeps its grid cadence; per voice it leaves out the
   per-note parameters.

## Engine path

- `PluginModule::process` (`host/engine/src/rack_runtime.cpp`,
  `SUPPLE_RT`) produces `host::Event`s into its stage's preallocated
  `blockEvents`. It keeps, per voice, the note id, the last tuning,
  pressure and per-note amounts sent (fixed arrays, no allocation). Note ids
  count from 0 per module and wrap below 2³⁰ (clear of routed and bus ids).
- The module's stage is marked `Stage::ownNoteIds`: `prepareNoteIds`
  validates its notes but neither renumbers them nor pairs them, so the
  expressions and amounts it addressed find their notes. Other stages are
  unchanged.
- `host::Event::Kind::NoteExpression` (new): `paramId` is the CLAP
  expression id, `value` its value, the note fields its address. The CLAP
  host sends it as `clap_event_note_expression`; a MIDI-only note port,
  an id past `PRESSURE` or a non-finite value is dropped; VST3 ignores it.
  Bridge protocol 30 (31 on Windows) carries it; a strike's carried group
  in a bridged late block keeps its expressions with its per-note amounts.
- Bounds: the stage reserves room for every voice's tuning, pressure and
  16 amounts twice per grid block, and `sendVoice` always leaves room for
  every voice's note-off and note-on. What does not fit waits for the next
  grid point (its memo is left unsent); a skipped plug-in block marks every
  voice's values unsent, so they are sent again (pressure only for a note
  that was sent one).
- A plug-in that is replaced or reset (a seek) forgets the module's voices:
  held gates strike again with new ids and their values from neutral.
- `perNote` is resolved on the main thread when the plan binds the cable
  (`PluginMod::perNote`, plan dump `target[3]`); VST3 never.

## Limits

- Pressure off `per_voice` is by key; unisons on one key share it.
- A plug-in whose parameter is modulatable but not per note gets the first
  voice's amount for the whole plug-in, as before.
- A `pitch`, `pressure` or knob change between grid points is heard at the
  next one (≤ 32 frames); strikes are frame-exact.
- `rack.patch`'s shorthand `"name.pressure"` now means the module's port;
  a plug-in parameter keyed `pressure` is reached as `fx_N.pressure`.
- Plugin module latency is still not compensated inside the rack.

## Tests

`host/engine/tests/test_rack_voices.cpp` (the `voice-sine` fixture in
`host/clap-host/tests/fixture_plugins.cpp`: tuning, pressure and one
per-note `Level` parameter): a held note glides only per voice; pressure
reaches the voice by key and by note; a poly cable into a per-note
parameter gives two voices different amounts per voice and the same one
otherwise; renders match across block sizes; the stage keeps the module's
note ids; the commands accept, write canonically and refuse as above.
Live (rt): `per_voice` switched either way while a note is held leaves that
note's level (a mono cable into the per-note `Level`) and glide as struck,
and the next strike after its release takes the new mode at the same
level; a held note's pressure cable removed returns it to unpressed, by
key and by note, without a new strike.
`daw/gui/tests/test_racks.cpp` ("an instrument module's menu switches
per-voice expression"): the row is offered on a generated voice beside
Edit in music code and not on an effect, shows its checked state, toggles
in one undo step and undoes, and switching off leaves no key.
