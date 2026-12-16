# The Skater

A duet for Water Piano and the bow made from its own low A. The piano
plays the first eight bars. At 16 seconds it falls away. Listen for
the high E returning an octave lower. From here to the end, every
sound comes from the first two seconds of the piece.

## Play the recording

Open `skater.json` and press Play. On the **main** branch you hear
the two written scores. Double-click **Skater** to read the bow's
part. Click the long B in bar 11 to hear it on its own. Try **fall**.
The note slides down from C♯. Switch to **climb** to come up from A.

## Take the keys

1. Choose **File → Project instruments… → Bring into this studio**.
   Install **Skater**. It needs Script Player. Installing the instrument
   puts the low A in your local library.
2. Choose **View → History and command log** and double-click **Keys**
   in the branch list. Press Play again. Now the same bow part comes
   from 37 piano-roll notes.
3. Open the MIDI item. Right-click the long B3 in bar 11 and choose
   **Try a word…**. Choose **climb**. Alternate **A** and **B** to hear
   the difference. **Apply** takes one undo step. The high part stays
   where it is. The turn on **Bank** keeps the B on its side of the river.
4. With a MIDI keyboard routed to Skater, hold B3 for five seconds.
   Move **Stroke** through zero. The hand stops and changes direction
   while the string keeps singing. **Bite** brings out the grain,
   **Rise** changes how quickly the note blooms and **Lean** adds vibrato.

The long notes sound particularly good in the middle of the keyboard.
Very high notes speed up the low A many times over and can sound brittle.

## How the bow works

The hand slides back and forth along the recording. Each read takes
sixteen vibrations of the low A, then jumps. At the jump its volume
is zero. A second read, eight vibrations away, carries the sound.
The finger counts off the cycles of the note you're playing. Subtract
the cycles the hand has already covered and a change of **Stroke**
leaves the pitch alone.

The muted **Low A** to the right of the piece is a two-second copy.
Only that slice goes into the portable player. The project keeps the
whole piano study as well. You can give the instrument to someone
else by sending just the `.instrument` file under `media/instruments`.
Drop it on the main window or choose **File → Open instrument…**.
Try B3, the white key just to the left of C4. Set **Hold** to **5 s**
and try **climb** and **fall** on that same key. **Inside key** shows
how the sound changes through the stroke and the release. For a live
track, choose **Make playable… → New instrument track**.

## Give the bow a different body

In **Inside key**, select **Low-pass**. Click the time ruler near
the start of the stroke, then press **W** for **Wires**. Find
**Cutoff** on the left. Both **Stroke** and **Bite** feed it.
Right-click **Cutoff**, choose **Bite**, and press **→**. Listen
again and watch the frequency change at that same instant.
Undo the turn with **Ctrl+Z**.

Select **Low-pass** again and click **Try filter…**. Hear
**Low-pass**, **Band-pass**, then **High-pass** on B3 with **climb**.
The bow keeps moving through the same two seconds of low A. Listen
for the grain that survives when the body of the note falls away.

Try it on the **main** branch's written part too. The editor shows
that all 37 notes share this filter. **Use in draft** selects the
changed word in the code. Listen to the two parts together before
writing. You can undo the draft edit and the song keeps playing as
before. The separate instrument on **Keys** keeps its own sound.

## Build it from the two scores

Run this from the repository root with a dev build including Script
Player. Choose a fresh output folder.

```sh
python3 docs/demos/house-on-the-water/make_skater.py build/dev/host/engine/steppe-engine build/skater
```

The builder uses [Water Piano](water-piano.lua) and [Skater](skater.lua).
It saves the project, opens it in a clean studio, checks three long
notes and brings in the player. It compares the keyboard mix from
both studios byte for byte, then tries **climb**, applies it and
checks Undo. `as-written.wav` holds the score mix. `skater.wav` holds
the keyboard mix. The two ways of playing can differ slightly in
timing and level.
