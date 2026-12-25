# Scores and racks

How a [score](music-code.md) and a [rack](rack.md) play each other: a score writes notes for a rack, a voice becomes
a module, a module plays a voice note by note, and what a rack plays becomes a take that a score can read. The
[guide](../../skill/guides/music-code-racks.md) shows it end to end.

## Write notes for a rack

`music.write` with `rack` writes a MIDI item that a Notes module plays. The rack itself never changes, and the item
remembers nothing about it: later revisions are those of any MIDI take.

The channel for the notes follows from the module's settings when the command runs:

| Notes module | notes go to | `wiring` |
|---|---|---|
| has a `source` channel | that channel | `source` |
| no `source`, the rack is at home on a channel | the home channel | `home` |
| `source: "none"`, the rack is at home on a buss or master, or `new_track` | a new channel with a MIDI route into the module | `route` |

- The new channel, its route and the item are one undo step. The route reaches the module even with `source: "none"`,
  which only turns the channel feed off.
- `rack` names the module, or a rack that has exactly one. A score that makes audio is refused before it renders.
- A job checks the module again before it publishes. If it was removed, rewired or moved home, nothing is written
  (`music.stale` at `/rack`). Knobs, labels and cables may change meanwhile.

## Make a voice a module

`music.instrument` with `target: "rack"` installs a voice as for a track and adds a Plugin module that owns its
player, uncabled. Nothing about it is special afterwards: the project stores a plug-in module and its patch, and the
module is one undo step while the installed script stays.

- What can be refused is refused before a file is written: a changed song, no such rack, a frozen home channel.
- The reply gives the module, its player `fx` and the ends of the cables for its ports and knobs.
- The player is read and revised like one on a track ([playing instruments](music-code.md#reading-and-revising-a-playing-instrument)).
  A cable into a knob is a connection that a revision must keep. Turns on notes are not checked, since gates play the
  module. For the same reason a word is refused on a track whose only voice is in a rack (`midi.word`), and
  `midi.notes` gives the reason as `turn_warning`.

## Play a voice note by note

A Plugin module turns each gate channel into a note. Its switch `per_voice` (off unless chosen) decides who hears
the other cables. `PluginModule` in `host/engine/src/rack/plugin_module.cpp` implements it with CLAP note ids, note
expressions and per-note modulation; `host/engine/tests/rack/test_rack_voices.cpp` proves it.

| Cable | off | on |
|---|---|---|
| `pitch` | read when the gate rises, rounded to a key | the same, then the voice follows it as tuning. A strike sounds at the exact pitch |
| `velocity` | read when the gate rises | the same |
| `pressure` | sent to the key, so unisons share it | sent to the voice |
| a knob | the first channel, for the whole plug-in | the voice's own channel, for a parameter that allows modulation per note; otherwise as off |

A mono cable reaches every voice. Every knob of a generated instrument allows modulation per note. VST3 plug-ins do not.

- **Timing.** Strikes are exact to the frame. Everything else is read on the rack's 32-frame grid, and sent before the
  notes of that point, so renders do not depend on block sizes.
- **A strike starts clean.** The note is followed, at the same frame, by its tuning, pressure and amounts, so it never
  inherits those of a note whose voice it takes. After its gate falls a voice is sent nothing more.
- **Switching while notes sound.** The new mode starts when no gate is held, or when the plug-in starts over. So a held
  note never hears its modulation twice or loses it. Overlapping notes without a gap keep the old mode until they end.
- **Nothing is lost when a block is full.** Room for every note-off and note-on is kept free; other values wait for the
  next grid point, and after a block the plug-in skipped all are sent again.
- Note ids count up per module, apart from those of routed notes, and the stage keeps them (`Stage::ownNoteIds`).

## Capture

`rack.capture` renders a copy of the project offline and writes what a rack played: notes from its `pitch` and `gate`
outputs, or with `port` the samples of one output as mono float audio. A score reads the first as its part and
the second as its recording.

- **Notes.** Gates count as they do everywhere in racks: above 0.5 a note starts, below 0.25 it ends. Each event is
  placed at the song position that the render's clock had, so a master playrate changes nothing.
- **Samples** ignore the master playrate. Frame `k` is the port at song frame `start + k`, exact to the sample, with
  its value unchanged: control voltages keep their units. The length is limited to what a score can read, 12 million
  frames.
- The same project and arguments give the same take.
- A job renders a snapshot. It publishes only if the rack, its automation and the timing are as they were
  (`rack.capture_stale`), and the target is still free. Moving or renaming a module does not stop it, and neither do
  changed input notes, since they were part of the snapshot.
- The commit carries the notes, or the file's name and hash. Undo, redo and branch replay never render.

### Linked captures

With `link` the take remembers how it was made: rack, ports, range, notes, the hash of its output, and four
fingerprints of what the render read. It never renders by itself
([why](../decisions/0156-linked-rack-captures.md)).

| Fingerprint | Covers |
|---|---|
| `rack` | the rack, its modules with their source, their plug-ins and cables |
| `automation` | envelopes on those, with their items |
| `timing` | tempo, meters, sample rate, master playrate |
| `inputs` | the notes its Notes modules read in the range, and the routes into the rack |

They hash the objects, not the time of a change, so saving and reopening keeps them. Names, labels and layout do not
count, and neither does what lies upstream of a route: following that back would make most mix edits mark every
capture stale. So `current` is not a promise for a rack that processes audio from elsewhere.

`rack.capture.links` compares without rendering:

- `current`, or `stale` with what changed;
- `edited`: the notes, or the file, are no longer what the capture wrote. This wins over `stale`;
- `missing`: the rack or a port is gone; `unsupported`: a kind this build does not know.

It also lists who reads the take downstream. Those keep their copies; a refresh makes them read `changed`.

`rack.capture.refresh` renders again into the same take, in one undo step. Position, length and take settings stay, and
so does the replaced audio file, for undo. It refuses an edited take unless `discard_edits` says so, and with
`expect_hash` anything that changed since the listing. The take's own item is muted in that render, since it was not
there the first time. `rack.capture.detach` keeps the notes and drops the link.

A copy keeps its link only where the same rack exists in the destination's history. Replay in another branch translates
the module ids and restores the output; the restored link may read `stale` until the next refresh.
