# MIDI in the mixer

How notes and controllers flow through a track, between tracks and racks, and out to devices. Why it works this way is
in [ADR-0068](../decisions/0068-midi-routing.md). The ports themselves are in [devices](devices.md#midi-ports), a
module's notes in [rack](rack.md), and how items become events in [the engine](engine.md#notes).

| Part | Where |
| --- | --- |
| a track's stream, and the sends | `host/engine/src/rack/rack_midi.cpp` |
| the effects' MIDI bus | `host/engine/src/midi/midi_bus.cpp` |
| what a start finds of the notes and controllers before it | `host/engine/src/playback/chase.cpp` |
| the controllers of an item that is a part of its source | `host/engine/src/midi/item_controls.cpp` |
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
predecessor. A sostenuto pedal that came after a note stays behind it and holds it. The exception is a note that starts
and ends at that frame: it keeps its order. All-notes-off ends what sounded before it and not what follows.

**A key's pressure belongs to a note:** the last one of its key that has begun by then. One written where a note starts
is sent after that start, since an instrument has no use for the pressure of a key that isn't down. Where the note
sounds another key than written, because its take [follows](launcher.md#following-the-harmony), the pressure goes there
too, also after an edit of the harmony, under which a held note keeps its key. One without a note is left out.
`midi.edit` takes it along with a note it moves. What is played live goes by its order, and where a recording or a MIDI
file has a pressure, the end of its note and the next note of the key within one tick, the pressure moves a tick ahead
of that note.

**When a track stops hearing its device** (disarmed, no longer monitored, another device or channel), only that device's
notes end. What items and sends play goes on.

## Starting in the middle

Playing, rendering, a seek, a loop's wrap and a launched track that goes back to the arrangement all begin somewhere in a
stream. **They begin with what the stream's past still holds there**, so a pad that began earlier sounds, with the right
bend and pedal. Nothing was before a start at the song's beginning, so it brings nothing.

On the start's first frame, after what ends there and before what plays there:

1. **Each controller's last value**, in the order in which they came: controllers, program, bend and channel pressure. A
   program follows its bank, a data entry the parameter number it was sent under. After a reset of all controllers comes
   only what was set since.
2. **The notes that began before and end later**, each with its own velocity, id and [turns](engine.md#notes), and among
   them their key pressure and a sostenuto pedal that catches some of them.

- **It is the arrangement's or the clip's own past**, not what was heard: a clip by its [phase](launcher.md#what-a-track-plays),
  with the controllers of its previous pass, a take with its own instrument for that instrument, a rack's Notes module for
  the track it follows. A clip that is launched starts at its beginning.
- **Where the instrument plays on** (a wrap, a launch, a return, a stopped track), the controllers that have a rest
  (`RestingControllers`: bend, pressure, modulation, breath, expression and the pedals), that the stream has moved and
  that nothing sets before that place, go back to it. So a pedal held at the loop's end isn't held for good, and one of a
  clip that is gone isn't held over the next. What has no rest, a volume or a program, stays. At a play or a seek the
  plug-ins are reset, and so are a device's [controllers](#to-a-device).
- **Where somebody plays the instrument too,** these go to where the player has them (`PlayerControls`), and so does one
  that the song itself has left at rest before that place. Almost every take with a pedal ends by letting go of it, and a
  start behind it leaves the pedal of the one who plays along. Events that the song comes to while it plays move it.
- **A track that waits for another's [latency](engine.md#latency-compensation)** begins that much earlier in the song, so
  its instrument has already sounded that long when the start is heard.
- **Not brought:** system exclusive messages, single steps (increment, decrement, portamento control), notes that only the
  sustain pedal keeps, and the sound a note had made by then: an instrument starts it with its attack.
- **An edit strikes no notes.** A note that is drawn under the playhead of a running strip sounds the next time it is
  reached. One that sounds goes on to where it ends now, and if that is behind the playhead, or the note is gone, it ends
  at once. The controllers follow too: a pedal, a wheel or a sound that the edit has changed behind the playhead goes to
  where the song has it now, and what the song no longer moves goes to its rest (`StreamPast::mend`). The ones that stay
  aren't sent again, since some instruments load a sound anew. What has no rest and is no longer set, a volume or a
  parameter, stays where it was.
- A device that wasn't [reset](#to-a-device) and still sounds a note isn't struck again: the note goes on to its own end.

The past isn't played again. An index built with the plan finds each controller's last value and the held notes in about as
many steps as their number, however long the song before is. A plan holds room for what the fullest place holds.
`host/engine/tests/playback/test_chase.cpp` compares it with a receiver that heard everything from the start, and
`test_edited_controllers.cpp` beside it an edited song that plays with a render of it.

## The edges of an item

An item that was cut, moved or put into a comp plays a part of its source, and the source's controllers belong to that
part as its notes do (`placeControls`):

- **It begins with what its source has moved before it**: each controller's last value, a program with its bank. Notes
  that are held there are struck, and then have the last pressure on their keys and the sostenuto pedal that caught them.
- **It ends with letting go of what its source would let go of later**, a pedal, a bend or a pressure whose way back was
  cut off, so that it doesn't hold what plays next. What the source itself leaves away from rest stays, since it may be
  meant for the next item.
- **Each pass of a loop lets go of what the source lets go of as it ends**, as a take does that was recorded with the pedal
  down, also in a launched clip. A pedal that the next pass puts down right there stays down.
- **Where two items meet, only what differs is sent** (`joinEdges`). The pieces of an item that was split play as it did,
  under one pedal and with one program change. An item doesn't let go of what another has moved since.

What writes down an item's MIDI (consolidating, baking, export, notation) has these events too. System exclusive messages
are not brought to an item's start. `host/engine/tests/playback/test_item_edges.cpp` compares cut items with whole ones.

### Joining

**A plug-in that begins to hear a stream that plays on is told what the stream holds there**, so it sounds as a render from
there would. The others have heard it and aren't told again. This is:

- one that replaces another, that failed and was restarted, or that was activated anew at another rate;
- one that is put on a running track, comes from another track (it is reset first, so the notes it held there end) or is on a
  strip that leaves its freeze;
- one that the track's own notes reach again, since the plug-in that made other notes of them is bypassed or gone.

It is told the controllers and the notes of the song or of the launched clip as at a start (while a clip plays from its
launch, also the volume, the program and whatever else has no rest that the arrangement had set there), what the tracks
that send to it hold, and the notes that a note-making plug-in ahead of it holds. Of what a rack's Note Out plays, it is
told the notes and the pressure on them, and of a keyboard being played nothing.

**One on a take that another now stands in front of** no longer hears the take's notes, since the first instrument of
such a chain alone does. What it holds ends as at a release, and its controllers go back to rest (`letGo`). Should the
notes come back to it, it joins as above.

`host/engine/tests/playback/test_instrument_joins.cpp` compares it with the render.

Before 2.33 an item played only the controllers that lie in it. Opening such a file names the items that begin with a
controller or a pressure on a held key that their track didn't have there, or let go of one that stayed (`warnItemEdges`).

## Sends

A send goes from a track or a rack's Note Out to a track, a rack's Notes module or a device. It taps the stream before or
after the effects, filters one channel, moves it to another, and arrives as late as the audio beside it.

- **A muted send ends its notes** and lets go of the pedals and wheels that it moved: they go to rest, or to where a player
  or another send has them. When it comes back, its target gets what the song holds there, as at a start: controllers, and
  the notes still held. Pedals and wheels that somebody moves on a keyboard are where they stand by then; any other
  controller moved there meanwhile is lost. A send after the fader also follows its track's mute; volume and pan mean
  nothing to it.
- **A controller stays the song's or the player's on its way,** so that every track it reaches knows what a stop or a
  loop's wrap has to put back (`PlayerControls`). Of a track nobody is heard through, all is the song's.
- **Sends ignore solo,** since muting what plays an instrument would silence the instrument. Soloing a track keeps the
  tracks audible that its MIDI plays.
- **A new or changed send starts over:** what it delivered ends, and what its source holds begins again, controllers and
  notes. One that is gone, or goes elsewhere now, lets go of its pedals and wheels as a muted one does. An unchanged one
  goes on across an edit, with its notes' new slots ([the engine](engine.md#from-one-plan-to-the-next)), also when its
  target gets another instrument, which [joins](#joining).
- **MIDI doesn't cross between the executors.** Everything that sends MIDI to a live track is live too
  ([realtime](realtime.md#executors)).
- Sends can form chains but not circles.

A send's queue has room for two blocks of its source and what its delay holds: the song's notes at their densest, and
for each block what may be played or made by plug-ins in one, up to 262,144 events. A chain of tracks therefore grows by
each one's own notes and doesn't double at each step. Past the total budget of a block the plan is refused
(`engine.midi_budget`), but for no latency. The delay counts the frames that were played and not the song's position, so
what waits in it still arrives after a loop goes round.

## The effects' MIDI bus

A plug-in that makes notes takes part in the chain. The bus starts as the pre-FX stream. Each such plug-in replaces it for
the plug-ins behind, or adds to it, and what remains at the end is the post-FX stream. In a project whose `chain_midi`
is `instrument` there is no bus: the note target alone hears MIDI.

- **The bus is made of parts:** the stream, and each note-making plug-in's output. A part reaches a plug-in if it comes
  from before it and nothing between replaces it. When that changes (a bypass, a fault, a switch of mode), what a plug-in
  still holds of a part that no longer reaches it ends at the start of the block, and if the stream reaches it now, it
  [joins](#joining).
- A bypassed or failed plug-in lets the bus pass, as it does with audio. One that comes back while the song plays is reset
  and told what is held, so it makes those notes anew.
- **If a plug-in's output is lost** (a bridged plug-in was late, or it failed), what it held ends at once and the
  controllers it had moved are reset, since the message that would have done it may be the one that was lost.
- A plug-in can hold 256 notes on the bus and send 1024 events a block.
- What a take with its own instrument plays isn't heard by the track's effects, but its sends carry it. Beside such a
  take, the track's plug-ins hear the controllers of the other items alone and its sends those of all
  (`kChainsController`): a pedal held from one piece of a split item into the next, which has its own instrument, comes
  up for the track's and stays down for the sends.

## To a device

A send to a port goes by the port's name in the project and by its settings on this computer. Rendering offline sends
nothing. A port that isn't there is a warning.

**Its delay** is what the audio still has before it at the tap, plus how much earlier than audio the port plays, plus the
user's offset. If that is negative for any route, or for a port that sends [clock](sync.md#leading), **all audio waits**
that long, up to one second. `midi_lead_frames` says how long. The change fades over 5 ms and costs neither memory nor
work while no port needs it. Monitoring gets later by as much.

**What waits in the queue** for its time may outlive the block, the plan or the transport:

- On a seek or stop, onsets from the timeline are thrown away, and so are its controllers that have a rest
  (`RestingControllers`). What was played live stays, and so do releases.
- Where `reset_on_stop` is on, the route then ends its notes, lets go of the sustain pedal and sends all-notes-off on the
  channels it used. Where it is off, notes of the timeline ring on while the song stands. When it plays again, one that
  is held at that place goes on to its own release, and any other ends there. A rack's Note Out ends its notes at the
  stop all the same, since a rack begins afresh.
- **The device's bend, pressure, modulation, expression and pedals end where a plug-in's would:** at rest, or where
  someone who is heard through the port has them. Only what the port was sent away from there is sent back, once for all
  the tracks on a channel. Where `reset_on_stop` is off, the notes that ring on keep theirs until the song starts again,
  unless someone plays on that channel. A volume or a program has no rest and stays.
- Switching a port off ends its notes with the next block, ahead of everything rendered in advance, and lets go of its
  pedals and wheels.
- Muting a route, its track or its VCA works without a new plan. A route that is muted, heard again, new or gone does at
  the device what every other [send](#sends) does at its target.

Limits: 256 routes, 65,536 waiting messages, a delay of ten seconds.
`host/engine/tests/devices/test_hardware_midi.cpp` covers these cases, `host/engine/tests/midi/test_midi_bus.cpp` and `host/engine/tests/rack/test_racks.cpp` the others.
