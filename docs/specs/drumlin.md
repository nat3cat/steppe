# Drumlin

The stock acoustic drum kit, made of physics fitted to a real kit: no samples, no impulse responses.
What every stock plug-in promises is in
[stock plug-ins](stock-plugins.md#what-all-of-them-promise). How the kit's numbers were found is in
[the fit tool's README](../../plugins/drumlin/fit/README.md); the rules for such fits are in
[fitting](fitting.md).

An 18-inch stave kick with a hard and a round beater, two snares with their wires on or off, four
toms, a hi-hat with a continuous pedal, two rides, three crashes, two chinas, a splash, an accent
bell and a cowbell, heard by a stereo pair over the kit.

**The numbers come from one library**: the overhead recordings of the
[Salamander Drumkit](https://archive.org/details/SalamanderDrumkit), version 1, by Alexander Holm,
under [CC BY-SA 3.0](https://creativecommons.org/licenses/by-sa/3.0/). What was taken is
measurements: how high, how loud and how long each partial rings, and how loud each band of noise is
over time. No audio of it is in the repository or the plug-in. Its readme limits share-alike to
changed samples and new sample libraries.

Up to 0.7.3 Drumlin was a drum machine. The name, the ids and the note keys stayed, so old parts
still play. Its saved pad settings are refused with `params.unknown_key`.

## The code

`plugins/drumlin/script/` holds one script in parts: `kit.h` (what the kit's numbers are),
`kit_data.h` (the numbers, written by `drumlin-fit`), `state.h`, `sheet.h`, `settings.h`,
`strokes.h`, `ticks.h` and `sound.h` (the engine), and `editor.h`, `drawing.h` and `console.h`
(members of the plug-in's struct). `drumlin-fit` compiles the same script, so what it fits is what
the plug-in plays, sample for sample.

## Pieces and strokes

Eighteen **pieces** ring all the time. A note is a **stroke**, one of 32, which gives its energy to a
piece over a few milliseconds and is done. A second stroke adds to the first in whatever phase the
piece is in; nothing is cut off or started again. A note-off does nothing.

A piece is made of what its strokes excite:

- **modes**, decaying sines for steady partials. A drum has up to 14, and their pitch may fall after a
  hard stroke. A cymbal has a pool of 96, which the clean modes of its recorded strokes ring in; a
  mode that already rings takes the new stroke's share;
- **bands** of noise for drum heads and wires, up to 22, each with a fast and a slow part. A lid closes
  over them after the stroke, and a kick has a push of air;
- **a sheet** for each cymbal: up to 1,400 damped partials spread as a plate's are, and a turbulent
  continuum beside them.

**Why the sheet.** Real cymbals are dense and still not noise. Partials in that number are affordable
only in the frequency domain: an inverse transform with overlapping frames, written in the script
in slices so that no block carries a whole one. A frame needs 43 ms to say anything, so a bridge of
band-passed noise carries the first milliseconds, and the two always sum to the sheet's power.

**What rings briefly is not sheet.** A closed hi-hat is gone before a frame has shaped it. Each
cymbal layer has a share, `sheetMix`, set by its recording's decay time alone: all sheet from
1,250 ms, none under 240 ms. The rest is noise in time with the recording's own swell, click and
likeness between channels, and a few dozen short lines, because noise alone has no pitch and a
closed hat has.

Partials above 0.45 of the rate are left out and noise is scaled with the rate, so the spectrum under
20 kHz is the same at every rate.

## Recipes and layers

A **recipe** is a stroke's sound, in up to four dynamic layers. A stroke plays a blend of the two
layers around its velocity, so a soft stroke has a soft stroke's spectrum and is not a hard one
turned down. The low and the high tom were not recorded: the low one is the mean of its neighbours,
the high one the mid tom a fourth up.

*Dynamics* scales the level only. At 0 % every velocity is as loud as the hardest and keeps its own
tone.

**The hi-hat's pedal** goes from closed to open in nine measured steps. A stroke rings as it was
struck for as long as the pedal stays; when it moves, each band's ring is multiplied by what the
steps say. Closing ramps over 15 ms and chokes without a click; opening is at once. Key 26 puts the
pedal at *Half Open* and follows that parameter while the stroke rings, so a wheel can play it.

**A hand** (keys 21 to 23) is not a stroke. It damps the cymbals of its set, firmer with velocity,
until the next stroke lifts it.

**The snares' wires** are the slow part of their noise. They also answer the other drums. *Sympathetic*
scales that, and the drums' answer to each other, of which only three pairs could be measured.

**Humanize** at 100 % spreads level, tone, decay, pitch and place as the recorded takes of each family
were spread. The deviates are hashes of the piece and its count of strokes, so a render repeats.

## Room, bus and outputs

All groups feed one room, which returns on the main output only: a piece on `Out 3` is dry there, and
its room stays in the main mix. The studio is as measured, the other rooms are judged from it. After
the groups come tone, punch, glue, the output level and a limiter that leaves everything under
−1 dBFS alone.

An extra output carries a piece as the overheads hear it. There are no close microphones.

There is no latency and no oversampling. Control runs every 16 frames at 48 kHz, in proportion at
other rates, on a count that no block moves. A tick cut in two plays the same as a whole one;
`drumlin-fit cuts` checks it.

## Keys

The kit follows General MIDI where it has the piece, and uses 21 to 34 for hands and further
articulations. Every articulation has a parameter `map_*` in the *MIDI Map* group, −1 for none. A
key that two articulations share plays the first of them.

Three keys help parts written for any General MIDI kit. While they are free, and the articulation is
still on its default key, 39 (a clap) plays the snare with its wires off, 43 the floor tom and 48 the
mid tom. Key 54, a tambourine there, is a light tip on the hi-hat that does not move its pedal.

The script's `noteNames()` gives hosts the map as it is now, those three keys included; Steppe shows it as
`note_names` in `fx.describe` and `plugin.describe`.

## The editor

The kit from the drummer's stool, over a console of its controls. A click plays the piece at that
spot: velocity falls from a zone's inner edge to its outer one, Shift plays a snare without wires
and the pedal's splash, Alt or Ctrl lays the hand on a cymbal's set, and a stick dragged across the
kit plays what it comes to. A script's pointer has one button. No maker's name is drawn.

## Checks

`plugin.drumlin.response` holds what the kit promises as an instrument: which keys sound and how
loud, the range between soft and hard strokes, the pedal and the hands choking, tuning, wires,
rooms, outputs and remapping. The fit's own checks are in the tool's README.

Measured in a debug build at 96 kHz in blocks of 128, the worst single block took 0.69 ms of the
1.33 ms there are, with eight pieces struck at once.
