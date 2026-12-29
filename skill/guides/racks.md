# Racks and signal flow

A rack has a home channel, a graph of modules and cables, and connections
to the rest of the session. The home channel alone doesn't tell you where
the sound goes. `rack.list` identifies the listeners and sends of each Out.
`rack.get` describes the saved graph, even with playback stopped.

## Reading a signal path

`rack.get` with `detail:"graph"` keys modules by readable aliases and
cables by ID. Each cable is `[from,to,amount?]`. An end like `echo.@mix`
refers to a plugin parameter on the module's `fx`. Aliases come from the
current rack. Edits use the returned IDs.

In any detail, `module` focuses the view. These arguments to `rack_get`
follow up to two cables back from a module's left input.

```json
{"rack":"rk_1","detail":"graph","module":"mo_1","port":"l","direction":"upstream","depth":2}
```

`port` narrows only the first hop. `focus.truncated` means the depth limit
left out wiring. The default `both` combines upstream and downstream paths
without pulling in other sources at a shared mixer. `feedback` returns
the whole loop group and takes neither port nor depth.

## Connections across the rack boundary

| Module | Connection |
|---|---|
| Out | Supplies a channel input before its inserts. A newly added rack on an existing channel replaces that channel's previous input. An Out can also send to a buss or master. An unpatched right input follows the left. Polyphonic audio sums here. |
| In | Receives audio from track sends addressed to the module. |
| Notes | Receives MIDI from its selected source, by default the home channel, and explicit sends. It converts notes to polyphonic signals. |
| Note Out | Converts pitch, gate, velocity and pressure to MIDI for a routed destination channel. |
| Transport | Reads the project clock. Reset pulses on play and locate. |
| Mod Out | Exposes its inputs to session modulation routes. Each uses channel zero, clamped to −1…1. |
| Align | Four independent paired lanes (`in_1..4` to `out_1..4`) that automatically delay faster signals to match the slowest forward-connected lane. |
| Plugin | Hosts a plugin instance in the graph. It has both a module ID and an FX ID. A cable at `key_l`, or at `key_l` and `key_r`, is the sidechain of a ducker or a gate. |

A rack can run without any arrangement items. A connected graph can also
run without a destination that the listener hears.

## Inside the graph

`module.list` includes built-in and custom types. `module.describe` gives
the port and knob keys. The [stock catalogue](../generated/rack-modules.md)
lists built-in types. A cable end uses the module ID and key, such as
`mo_2.pitch`. Within one `rack.patch` call, a newly declared module can
also be addressed by its local name. The edit succeeds or fails as a unit.

Signal kinds describe conventions. They don't clamp samples.

| Kind | Values |
|---|---|
| Pitch | Zero is C4. One unit is an octave. MIDI key = 60 + 12 × pitch. |
| Gate | High at 0.5 and above. Trigger pulses conventionally last 1 ms. |
| CV, unipolar, phase | −1…1, 0…1 and a 0…1 ramp per cycle, respectively |
| Audio | Nominally ±1, with 1 at 0 dBFS on output |

An unconnected input reads its normal, usually zero. Multiple cables
to a port sum. A cable carries up to 16 channels. Mono broadcasts across
voices. A narrower polyphonic signal contributes zero beyond its width.
Modules start with the widest connected input or parameter cable, at least
one channel, and can set a different width per output.

On a module knob, cable `amount` is the movement at a signal value of one.
Frequency uses octaves. Other knobs use their own units. A plugin parameter
addressed as `fx_N.key` uses a fraction of its range and must support modulation.

## Starting from stock

Use `rack.preset.list` with `factory:true` for current examples.
`rack.preset.load` joins the rack's existing I/O. **Bellwether** follows
the transport. **Ink Wash** wants MIDI at Notes. **Copper & Pine** needs
an audio send addressed to its In module. For your own patches, use
`module.describe` to check the exact keys before wiring.

- Clock a `walk` with `necklace.gate`, tune its pitch with `keyring`, and
  pair that pitch with the walk's gate at `allocator.note` and
  `allocator.clock`. The allocator keeps a separate pitch per release.
  Capture its pitch, gate and velocity for an editable polyphonic part.
- Send `capacitor.ac` to `tube.in`. Connect `tube.current` to `supply.load`
  and `supply.rail` back to `tube.rail`. Multiple loads add at the input.
  Inspect both the audio and the sag using `rack.probe`.
- Every stock instance and factory setting uses the project rate.
  Only set `oversample` on explicit request. For the `upsample` and
  `downsample` pair, connect Dry directly and put only independent,
  memoryless transforms between the Bus jacks. Enable both together.
  At 4x each of up to four voices uses four adjacent channels.

## Timing and observation

Modules run in dependency order on a 32-frame grid. Inside a feedback group
they run one frame at a time in module ID order, except that an `align` runs
right behind what leads to it, so it adds no frame to a loop. A cable back to
an earlier module or to itself reads the previous frame, initially zero. These cables
carry `feedback:true` in brief and full views. The graph view lists their IDs
in `feedback`. Moving a panel leaves this order intact.

Bypass passes inputs to outputs of matching kind in declaration order.
Unmatched outputs go silent.

Plug-ins (unless set to `pdc: ignore`) and modules with fixed per-output
latency (such as `spectral`, `blur` and `imprint` audio outputs) are
compensated per output at the rack boundary (`Out`, `Note Out`, `Mod Out`).
Parameter modulation cables do not add latency to audio paths, and ordinary
internal cables are not auto-aligned. A dry path beside a plug-in with latency
then comb-filters or flams where they meet. `cable.add` and `rack.patch` warn
when that happens (`rack.apart`), and `rack.get` lists every such place in
`apart` (null while a plug-in's latency is unknown: ask for `detail: "full"`,
also after changing a plug-in's settings). `module.align {"module": "mo_N"}`
puts an `align` module before it. Leave it out when the offset is wanted.
`rack.get` also reports rack total latency, latent modules' `latency_samples`/`output_latencies`, `applied_samples`
on `align`, and per-output arrivals on `outs`, `note_outs` and `mod_outs`.

- `rack.levels` reads live telemetry. Stopped or uninstantiated modules can read zero.
- `rack.probe` renders a specified interval offline and measures named output ports.
- `rack.capture` writes notes from pitch and gate or samples from a port.
  A linked take retains the capture settings. It changes on explicit refresh.

[Music Code and racks](music-code-racks.md) covers voice and control transfer.
[Module scripts](modules.md) covers custom ports, processing and panels.
