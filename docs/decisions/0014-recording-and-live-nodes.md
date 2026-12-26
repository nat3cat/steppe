# ADR-0014: Record off the audio thread, monitor in it, lose at most five seconds

## Decision

**Capture.** The callback copies input into a ring for each armed track and does nothing else. A writer
thread puts it on disk. Lost frames are counted and reported, never silent. A take is placed where it was
played: the device's and the chain's latency are taken off.

**Monitoring.** A strip that hears an input, and everything it feeds, is *live*: the callback runs it at the
device's block size. Everything else is rendered ahead, and the two meet at the same sample. A strip that
stops being live while playing stays there until the transport stops, so its plug-ins keep their sound.

**Loop and punch** belong to the transport, not to the project's history. They are kept in seconds and in beats,
and [stay on their bars](../specs/session-model.md#time) when the tempo changes, whoever changes it: an edit, an
undo or another branch. Playback wraps without a gap and without resetting plug-ins, so tails ring on. Threads compare positions by frames played, which only grow,
since a song position goes back at a wrap. Recording runs through the wraps into one file. Punch trims the
items, never the file.

**Takes.** A pass recorded inside an existing item becomes a take of it, heard where it was recorded and
nowhere else; the rest of the item plays what it played. Loop passes are takes of one item, the newest
heard. When the item cannot take it (locked, looped, another kind of material) the pass is an item of its
own, with a warning that says why. `record.set {stack_takes: false}` always lays items.

**Crashes.** Audio and MIDI takes have a journal beside them, one line for each event or stretch of
progress, pushed to the disk every 5 s. Recovery places a take exactly as stopping would have. A write
error ends that take, keeps what was written, and is reported at once; other tracks go on. A journal is
deleted once a saved project holds the take.

## Alternatives

- **Running everything live while anything is monitored:** gives up rendering ahead when the machine is
  busiest.
- **Comparing song positions across a wrap:** the next edit is picked up a whole pass early.
- **Layering a new item over the old:** both play, and someone has to mute one.
- **Rewriting a file every few seconds instead of appending:** the crash that interrupts it takes
  everything.
- **A binary journal:** smaller, and nobody could read or repair it.
