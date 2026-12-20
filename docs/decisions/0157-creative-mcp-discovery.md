# ADR-0157. Make creative tools discoverable in Core

**Status** Accepted on 2026-12-20. Amends the catalogue and description rules
of ADR-0077 and the count in ADR-0105. See [command bus §4.2](../specs/command-bus.md)
and [session model §4](../specs/session-model.md).

## Context

An agent searching the default tools could find MIDI editing and plug-ins
without seeing that Steppe can synthesize a score in Lua or play a modular
patch indefinitely. Even opening an existing project could miss the point.
A rack can play on a zero-length timeline, and generated audio looks like
an ordinary recording unless its editable source is identified.

## Decision

Expose eight existing commands directly on the engine. Music Code gets
examples, a list of editable scores and a way to write an item. Modular
synthesis gets rack and module lists, patch construction and a signal probe.
DSP gets a compile check. The rack list includes output details beyond the
session overview. The overview itself describes saved sources even with
playback stopped.

Keep Core as the default for manual connections and the Connect buttons.
The 47 dedicated commands and three generic tools fit the existing 60,000-byte
frame budget. Clients can still opt into `--tools all`. Deferred discovery
alone tells us little about how a host ranks hundreds of related commands.

Start each dedicated description with its action. Long reference entries
can supply a short usage hint while retaining their full text in `describe`.
Share the builder across the proxy, direct server and generated definitions.
Put the discovery instructions in the server greeting, where clients without
a skill can use them. Reserve the optional skill for musical possibilities,
connections between tools and links to the language guides.

## Consequences

There is one more piece of prose to maintain on commands with a hint. The
registry stays authoritative for schemas and examples. Tests pin membership
and the size of the complete message, compare the proxy and generated tools,
and exercise projects with racks and editable scores. These checks establish
what a host receives. How a particular host ranks the tools remains open.

### Rack creation and inspection (2026-12-20)

The [current catalogue](../specs/command-bus.md) also exposes `rack.add`
and `rack.get`, bringing Core to 49 dedicated commands and three generic
tools. Agents can create the rack needed by `rack.patch` and trace signal
paths through existing patches. The `music.write` hint points to
`music.preview` and `music.instrument` so their larger schemas load on demand.
