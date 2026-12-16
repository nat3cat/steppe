# The Landing

One singer climbs four flights of stairs. Listen for the breath just
before the room answers her.

## Same singer, two replies

Start at **0:17** in `earlier-answers.wav`. The singer changes her mind
about the high note. The other players still expect it.

Play the same passage in `the-landing.wav`. This time the bass waits.
The first piece of the echo is her new last vowel, and the reed takes
the lower note from there. The singer is identical in both mixes.

## Play it in Steppe

1. Open `the-landing.json`. Choose **File → Project instruments… →
   Bring into this studio** and install **Stair runner**, the bass.
   You'll need Script Player. The rest of the band can play straight
   from the recordings in `media`.
2. Play from bar 7, **Another answer**. In the arrangement, Undo once
   and listen again. Only the replies in bars 7–9 change. Redo to let
   the other players hear her new take again.
3. Open **Bellows · 3** in Music. Set **Step** to 0 for the original
   F♯. Leave **Late** and **Stay** alone. Write the take and listen
   with the same backing.
4. Right-click **Bellows · 3** in the arrangement and choose **Scores
   using this recording (4)…**. Leave all four ticked and choose
   **Update 4 scores**. Press Space to hear the song. **Undo update**
   puts the replies back and leaves your vocal take alone.
5. Try keeping just **Stairwell** on the old take. The echo can remember
   a word the singer no longer sings.

If you move the song, keep `media` with the project. Bring the bass
into each new studio once. The two WAVs beside the project let you
compare the mixes without installing anything.

## Take a voice home

Drop one file on the main window or choose **File → Open instrument…**.
All six files in `Players` play without the rest of the song.

- **Bellows** bends into the note. Turn **Lean** through zero to
  approach it from the other side.
- Play **Stairwell** on A4. Move **From** back a little to let the
  earlier syllable in. The file includes the whole third vocal take.
- Try **Held breath** in fifths. Hold the keys on an instrument track
  and turn **Tremor** up slowly.
- Hit a low C♯ on **Stair runner**. **Palm** sets how long it rings.
- Hold B2 and C♯4 on **Windows**. Open **Light** to hear the reed
  moving inside the chord.
- On **Treads**, turn **Rail** up to hear the banister and **Sole**
  down to lose the scrape of the shoe.

To play the echo as a phrase, open **Stairwell · 3** in the song.
Choose **Make playable… → New track with piano-roll notes**. Mute
the original Stairwell track. All nine notes keep their own starting
point, distance and direction. Choose **Turn · Rewind** below the
piano roll. Three points sit below zero. Select one and
double-click its point. The tape now runs forwards from the end of a
word. Use **Turn · From** to move its starting point earlier. Pan, room and delay stay in the audio score.

## What the players hear

Each flight lasts twelve beats at 84 BPM. [Bellows](lead.lua) sings
first. The other players get its recorded take. They have no access
to its tune or knob settings.

[Listen](listen.lua) looks for gaps in 10 ms steps. For each syllable
it takes the lowest of the strong pitches, since the singer's
overtones can ring louder than her note. On a long vowel it listens
several times near the end to allow for vibrato. The end of a trimmed
take counts as a breath too.

Try a solo line with gaps between the words. Let the last vowel settle
and leave five beats for the answer. A very quiet last note may be
missed. With a joined line or a lot of room sound, the echo can hear
several syllables as one. Open an answer, click **Report…** and check `Last` for the MIDI
key, end beat and reply beat. `Words` holds the individual readings.

The [echo](hall.lua) cuts the last two syllables into pieces. The
[reed](reed.lua) takes the pitch, the [bass](notes.lua) puts it in
a lower octave and a [volume drawing](drawing.lua) lets the
[windows](bed.lua) sing as the lead falls quiet. The [footsteps](steps.lua)
keep walking through it all.

In the third flight the singer comes in .34 beats later, holds the
last note .54 beats longer and drops five semitones. The reply moves
from beat 5.69 to 6.58. I moved the last bass pickup earlier by hand.
It stays there through the update.

## Build and verify

From a dev checkout with the engine and Script Player built, choose a
new output folder and run

```sh
python3 docs/demos/the-landing/make_session.py build/dev/host/engine/steppe-engine build/the-landing
```

The [builder](make_session.py) uses the same commands as an agent.
It closes the writing studio, brings the bass into a clean studio,
updates the four answers together and saves with history. A third
studio checks both mixes through Undo and Redo and copies the echo
to the piano roll. A fourth plays one test key on every exported
instrument and compares the sound with the song's own voice. It also
tries low, quiet and late endings and cuts a take mid-vowel.
