# Notation

A plain text for melodies, chords, drums and controller moves, that compiles to a MIDI item and back
(`libs/notation`, on the MIDI model of `libs/midi`). It suits people who like typing and language models: named
pitches, durations by name, short grids, and no time to add up across many events. Its main safeguard is that
**every bar has a number and must add up**, so a miscount is an error that names the bar and how far off it is.

The [guide](../../skill/guides/notation.md) teaches it. The [reference](../../skill/generated/notation-reference.md) is made
from the code: every duration, dynamic, chord quality, drum and controller name, with compiled examples. This page
is the format, and what compiler and decompiler promise.

## The MIDI model

A `midi::Sequence` has a resolution, a length in ticks, notes, controllers and system-exclusive messages.

- **Canonical order.** Notes by start, pitch, channel, length, velocity, off-velocity; exact duplicates merge. Controllers
  by tick, kind, channel and number; several for one address at one tick keep their order, since the last one wins, and
  only a repeat right behind its equal may go.
- **Standard MIDI files** are read as one clip, all tracks merged or one track or channel chosen. The *parts* of a file
  (`smfParts`) are what one instrument each plays: its tracks that have notes, or the channels of a file whose notes
  are all in one track, unless it sets up an MPE zone. A part comes with what tracks without notes say to its
  channels, since some programs set up every sound in a track of its own. Notes pair first in, first out; a
  note-on with velocity 0 is a note-off; an unfinished note ends with the file. What a clip cannot hold is
  counted in `skippedEvents`. A broken tempo or time signature is skipped. The others are those of all tracks, in order,
  each only where it changes something.

## A document

```
notation 1
meter 4/4
meter 3/4 at 3

voice drums ch 10 grid s vel 100 accent 127 ghost 40
1: kick  x...x...x...x...
1: hat   ..x...x...x...x.
2 = 1

voice keys ch 2 vel 72 octave 3
1: {Cm7}:h [F3 Ab3 C4]:q.> r:e | mf G4:e3 A4:e3 B4:e3 C5:h:110/64 r:*
3: C3:h.& E4:q G4:q E4:q

lane cc cutoff ch 2
1.1 20
2.1 110 lin
2.3+120t 40 fast

events ch 2
1.1 program 5
```

One statement a line, or several with `;`. `#` at the start of a token begins a comment. Keywords are lower case.

```
document := ["notation 1"] header* (voice | lane | events)*
header   := "meter" N "/" D ["at" BAR] | "ppq" INT | "tempo" NUMBER | "length" BARS ["+" INT "t"]
          | "pickup" DUR
voice    := "voice" NAME ["ch" 1..16] ["vel" 1..127] ["octave" -1..8] ["grid" DUR ["len" DUR]] ["accent" V] ["ghost" V]
bar      := N ":" event* ("|" [N ":"] event*)*          BARS "=" BARS
event    := (PITCH | "[" PITCH+ "]" | "{" CHORD "}") ":" DUR [":" VEL ["/" OFF]] ("'" | ">")* ["~"] ["&"]
          | "r:" DUR | "r:*" | dynamic
row      := BARS ":" DRUM steps                         in a grid voice
lane     := "lane" ("cc" NAME | "bend" ["range" ST] | "pressure" | "poly" PITCH) ["ch" N], then BAR.BEAT["+"N"t"] VALUE [SHAPE]
events   := "events" ["ch" N], then BAR.BEAT ("program" N | "sysex" HEX…)
```

### Bars and meter

- Bar 1 is the first bar of the item. Bars rise within a voice; one that is left out is silent. **Each written bar sums
  exactly to its meter**, in ticks.
- Bars before any `voice` line belong to a voice `main`.
- `5-8 = 1-4` copies bars already written, and repeats them if the target is longer.
- `pickup q` puts a bar 0 of that length before bar 1. The item then starts there.
- `length` counts whole bars from bar 1 and may cut trailing rests, never an event. Without it the item ends with the last
  bar, or the bar in which its last note ends.
- **In a project the project's meter decides**, by the place of the item. `meter` lines must agree with it
  (`notation.meter_mismatch`), and a `tempo` is not used. Without a project they count; the default is 4/4.
- Every bar must be a whole number of ticks.

### Notes

- `C4` is 60. `n60` names a key directly.
- Durations are fractions of a whole note: `w h q e s t x`, with one or two dots, or a tuplet number: `N` scales by the
  largest power of two below it, over `N`, so `e3` is a triplet eighth. They add with `+`; `700t` is exact ticks. A
  duration that is no whole number of ticks is an error.
- `~` ties to the next event of the voice with the same pitches, which must start where this one ends. The first piece
  gives the velocity, the last the off-velocity. A tie is the only way across a bar line.
- `&` starts a note without moving on. It does not count in the bar and may outlast it.
- Dynamics set the running velocity. `>` adds 20, `'` halves the length.
- A chord symbol is voiced close from its root in the voice's `octave` ([harmony](harmony.md#names)). `Compiled::chords`
  lists the symbols with their ticks, copied bars included, for the chord track.

### Grids

One character a step, exactly as many as the bar (or range of bars) has; spaces do not count. `x` hits at the voice's
velocity, `X` at `accent`, `o` at `ghost`, `1` to `9` at 15 to 127, `.` and `-` rest. Rows of one bar add up. A drum map
of the host replaces the General MIDI names.

### Lanes

Points are in time order; several at one place are sent in the order written. A shape describes the way **to** its point:
`step` jumps there, `lin`, `slow` and `fast` ramp from the point before, in steps of a sixteenth of a quarter note,
leaving out repeated values. A `step` point is always sent, and so is the end of a ramp. Beats count the meter's
denominator.

## Errors

Compiling collects up to 50 errors into one `notation.invalid`; each has a code, line, column and a hint, and names
voice and bar. Hints give the fix where one is certain: the rest that fills a bar, the number of steps needed, the
closest name. Tests in `libs/notation/tests` hold every code to its position and hint.

## Back to text

`decompile` obeys one law: **compiling its text gives the same sequence**, for every canonical sequence, at the same
resolution and meters. 2,000 random ones test it. The same input always gives the same text:

- Channel 10 becomes a grid if every note fits one: on its steps, of one length, with velocities the letters can say.
- Elsewhere notes of equal start, length and velocities become chords, and each goes to the lowest voice of its
  channel (`c1v1`, `c1v2`, …) that is free. Notes are split and tied at bar lines.
- Durations take the shortest exact spelling, else a sum of two, else ticks. A bar equal to an earlier one of its voice
  is a copy line.
- Controllers become `step` points; a run that `lin` reproduces exactly becomes a ramp.
- Pitches are [spelled](harmony.md#spelling-a-pitch) by the key and chord at each note, if the caller knows them.
- It never writes dynamics, articulations, chord symbols or layering.

## Phrases in a score

`compilePhrase` is the same compiler for [`phrase()`](music-code.md) in a score. It also gives each note its voice and its
place in the text, which survive ties and copies, and accepts a final `(word)` on a note, whose meaning is the
instrument's. Lanes, events, tempo, zero gates and off-velocities are refused. All calls of one score share a budget of
work and notes that is charged before anything is copied, so a program that throws its notes away is bounded too.
