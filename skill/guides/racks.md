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

In any detail, `module` focuses the view. For example, this MCP query
follows up to two cables back from a module's left input.

```json
{"command":"rack.get","args":{"rack":"rk_1","detail":"graph","module":"mo_1","port":"l","direction":"upstream","depth":2}}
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
| Note Out | Converts pitch, gate and velocity to MIDI for a routed destination channel. |
| Transport | Reads the project clock. Reset pulses on play and locate. |
| Mod Out | Exposes its inputs to session modulation routes. Each uses channel zero, clamped to −1…1. |
| Plugin | Hosts a plugin instance in the graph. It has both a module ID and an FX ID. |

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

## Timing and observation

Modules run in dependency order on a 32-frame grid. Inside a feedback group
they run one frame at a time in module ID order. A cable back to an earlier
module or to itself reads the previous frame, initially zero. These cables
carry `feedback:true` in brief and full views. The graph view lists their IDs
in `feedback`. Moving a panel leaves this order intact.

Bypass passes inputs to outputs of matching kind in declaration order.
Unmatched outputs go silent.

- `rack.levels` reads live telemetry. Stopped or uninstantiated modules can read zero.
- `rack.probe` renders a specified interval offline and measures named output ports.
- `rack.capture` writes notes from pitch and gate or samples from a port.
  A linked take retains the capture settings. It changes on explicit refresh.

[Music Code and racks](music-code-racks.md) covers voice and control transfer.
[Module scripts](modules.md) covers custom ports, processing and panels.
