# A Show of Hands

Nobody brought an instrument. Someone claps, a whistler joins in and
by bar five there's a brass band. The second time around, somebody has
a coin in their hand.

This is a dance in 5/4. Count the eighth notes **three, three, two, two**.
At bar 25, try **two, two, three, three**. Stay for the person in the
audience who misses the ending.

## Play it twice

Open `show-of-hands.json` and play from the start. The mix on **main**
is also in `A Show of Hands.wav`. Switch to **Silver** and start again
for `Silver.wav`. Listen for the sound under the whistling around bar 21.

The first track, **The clap**, is muted. Its single item holds all the
recorded material in the song. Soloing the band in small groups is a
good way to hear the family resemblance. Leave **The clap** muted as
you go. **Gallery** plays the first clap you hear.

On **Silver**, before making other edits, **Undo** once. All eight
players go back to their old sound. The coin is still in the hand.
**Redo** brings them up to date. Fifteen scores changed together,
including the three parts of the horn line. Every attack, length,
pitch, turn, touch and pan stays put.

## Give them another sound

1. Return to **main**. Open **Three hands** on the first track and
   move **Coin** partway up. Preview it and write a new take.
2. Listen to the song. The band still plays the clap it learned.
3. In **Music scores…**, choose **Three hands** and **Update answers…**.
   Leave **Gallery** and **Door** ticked and clear the others. Update
   those two and play from bar 3. The claps and the bass have picked up
   the coin. The whistle still remembers the other room.
4. You can update the remaining players later, or keep the two sounds
   together. **Undo update** leaves the new clap available for another try.

To change a single attack, open **Ovation · 5**. Click the first A4
in the strip. Compare **mark** with **away**, then choose **Use here**.
The note starts to bloom just as the player takes a breath. Undo in
the draft to get the sharp tap back.

## Take a player home

Open [Ovation](ovation.instrument) from the File menu or drop it on
the arrangement. The session includes it in `Players/Clap` as well. Hold A3 and try **call**, **mark**, **slip** and **away**.
Then try the same key with `Players/Silver/Ovation.instrument`.
Choose **Make playable… → New instrument track** to keep either one.

| Player | What it borrows | Try |
| --- | --- | --- |
| [Ovation](ovation.lua) | Three slices, each just under eight milliseconds | Turn **Palm** on a held D4. |
| [Whistler](whistler.lua) | A clap followed by a few harmonics of its first two impacts | Play D5 with **clap**, then F5 with **slide**. |
| [Balcony](balcony.lua) | Two tunings of the third impact and the second between them | Hold F3, A3 and E4 together. |
| [Door](door.lua) | The low impact and a pluck an octave up | Alternate **down** and **dead** on D2. |
| [Sole](sole.lua) | The first impact, falling fast in pitch | Tap G1. |
| [Gallery](gallery.lua) | The whole clap | Drum with both hands around D3. |
| [Rattle](rattle.lua) | Air above the last impact | Alternate short and long taps on G3. |
| [Flutter](flutter.lua) | Two overlapping loops through the clapping | Hold G4 and C5. |

**Ovation**, **Balcony**, **Door** and **Sole** carry harmonic weights.
Their files contain no WAV. The weights still describe part of the
original sound. The other four players carry the complete recording,
just under half a second here. Both sets are snapshots. Changing the
song leaves them alone.

## Lose the octave

Open the exported Ovation, set **Palm** to 1 and play A3. In **Inside
key**, pick **Harmonics** on line 43. Press F, Right and 0. The tallest
bar in the middle hand goes quiet. Alternate D and Space to hear how
much of the brass lives in that octave. **Use in draft** keeps the
change. Make it playable on a new track to hear the whole keyboard.

In the original song the same chart is read-only. The clap gives
it the levels afresh every time you update from the recording.

## Make the session

From the repository root, use a build with the stock effects Hickory
and Treeline. Choose a new output directory with about 500 MiB free.

```sh
python3 docs/demos/show-of-hands/make_session.py build/dev/host/engine/steppe-engine /tmp/hands
```

[The builder](make_session.py) sends commands to the engine over MCP.
Python places the scores and verifies the results. Steppe makes the audio,
starting with [three hands from Glasshouse](hands.lua). The longer lines
pair a voice with a [part](parts/) named for its first bar. Each item
in the project contains the complete playable score. Written bars in
those items start at 1 again.

Omit the output directory to run the checks in a temporary folder.
The builder compares all 1,588 strikes, the two mixes after reopening,
undo and redo on Silver, and the sixteen players on middle C in a fresh
studio. A note in isolation has no shared echo, room or master effects.
