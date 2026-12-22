# MIDI in the mixer

How notes and controllers flow through a track, between tracks and racks, and out to devices. Why it works this way is
in [ADR-0068](../decisions/0068-midi-routing.md). The ports themselves are in [devices](devices.md#midi-ports), a
module's notes in [rack](rack.md), and how items become events in [the engine](engine.md#notes).

| Part | Where |
| --- | --- |
| a track's stream, and the sends | `host/engine/src/rack/rack_midi.cpp` |
| the effects' MIDI bus | `host/engine/src/midi/midi_bus.cpp` |
| routes to devices, and each port's settings | `host/engine/src/midi/hardware_midi.cpp` |
| the delay of all audio | `host/engine/src/realtime/audio_lead.cpp` |
| what a message is, and sorting | `host/engine/src/midi/midi_message.h`, `midi_order.h` |

## The promise

- **Every note that starts is ended exactly once,** by whoever stops it: its own release, a mute, a removed route, an
  edit, a seek, the end of the program.
- **Equal pitches from two sources are two notes.** Ending one leaves the other.
- **MIDI arrives with the audio it belongs to,** whatever latency lies on either way.
- **Nothing is allocated while playing.** What can come together is counted when the plan is prepared. What goes past
  that is dropped and counted, never waited for.

## A track's stream

Items, the clip launcher, the device a track monitors and the sends into it are merged by frame. The result is the
*pre-FX* stream, and the note target (the first plug-in that takes notes) plays it. The *post-FX* stream is what is left
after the effects.

**A note holds a slot** from its start to its end, and the slot's number is its name for everyone who hears it. There
are as many slots as notes can sound at once: what the items overlap, every key of a monitored device, and the slots of
each send's source. The number of notes in the song doesn't matter.

**At one frame, releases come first,** then controllers, then new notes, so that a repeated note isn't cut by its own
predecessor. The exception is a note that starts and ends at that frame: it keeps its order. All-notes-off ends what sounded
before it and not what follows.

**When a track stops hearing its device** (disarmed, no longer monitored, another device or channel), only that device's
notes end. What items and sends play goes on.

## Sends

A send goes from a track or a rack's Note Out to a track, a rack's Notes module or a device. It taps the stream before or
after the effects, filters one channel, moves it to another, and arrives as late as the audio beside it.

- **A muted send ends its notes** and starts those still held when it comes back. A send after the fader also follows its
  track's mute; volume and pan mean nothing to it.
- **Sends ignore solo,** since muting what plays an instrument would silence the instrument. Soloing a track keeps the
  tracks audible that its MIDI plays.
- **A changed send starts over:** what it delivered ends, and what its source holds begins again. An unchanged one goes on
  across an edit, with its notes' new slots ([the engine](engine.md#from-one-plan-to-the-next)).
- **MIDI doesn't cross between the executors.** Everything that sends MIDI to a live track is live too
  ([realtime](realtime.md#executors)).
- Sends can form chains but not circles.

A send's queue has room for two blocks of its source and what its delay holds. A chain of tracks therefore grows by each
one's own notes and doesn't double at each step. Past the total budget the plan is refused (`engine.midi_budget`).

## The effects' MIDI bus

A plug-in that makes notes takes part in the chain. The bus starts as the pre-FX stream. Each such plug-in replaces it for
the plug-ins behind, or adds to it, and what remains at the end is the post-FX stream. In a project whose `chain_midi`
is `instrument` there is no bus: the note target alone hears MIDI.

- **The bus is made of parts:** the stream, and each note-making plug-in's output. A part reaches a plug-in if it comes
  from before it and nothing between replaces it. When that changes (a bypass, a fault, a switch of mode), what a plug-in
  still holds of a part that no longer reaches it ends at the start of the block.
- A bypassed or failed plug-in lets the bus pass, as it does with audio.
- **If a plug-in's output is lost** (a bridged plug-in was late, or it failed), what it held ends at once and the
  controllers it had moved are reset, since the message that would have done it may be the one that was lost.
- A plug-in can hold 256 notes on the bus and send 1024 events a block.
- What a take with its own instrument plays isn't heard by the track's effects, but its sends carry it.

## To a device

A send to a port goes by the port's name in the project and by its settings on this computer. Rendering offline sends
nothing. A port that isn't there is a warning.

**Its delay** is what the audio still has before it at the tap, plus how much earlier than audio the port plays, plus the
user's offset. If that is negative for any route, or for a port that sends [clock](sync.md#leading), **all audio waits**
that long, up to one second. `midi_lead_frames` says how long. The change fades over 5 ms and costs neither memory nor
work while no port needs it. Monitoring gets later by as much.

**What waits in the queue** for its time may outlive the block, the plan or the transport:

- On a seek or stop, onsets from the timeline are thrown away. Notes played live stay, and so do releases.
- Where `reset_on_stop` is on, the route then ends its notes, lets go of the sustain pedal and sends all-notes-off on the
  channels it used. Where it is off, notes of the timeline ring on until their own release; only the end of the
  engine ends them.
- Switching a port off ends its notes with the next block, ahead of everything rendered in advance.
- Muting a route, its track or its VCA works without a new plan, as on every other send.

Limits: 256 routes, 65,536 waiting messages, a delay of ten seconds.
`host/engine/tests/devices/test_hardware_midi.cpp` covers these cases, `host/engine/tests/midi/test_midi_bus.cpp` and `host/engine/tests/rack/test_racks.cpp` the others.
