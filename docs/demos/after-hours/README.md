# After Hours

Someone is stacking chairs. The pianist picks out the tune from
*Glasshouse*. Everybody unpacks again.

Seven musicians each brought an instrument from another piece. In this
session they're all playing live from the piano roll. The only recording
they brought is two seconds of low A inside the bow.

## Play it

Open `after-hours.json`. Choose **File → Project instruments… → Bring
into this studio**. Bring in all seven players. Start at the beginning.

- **0:05** · The singer remembers the end of the tune first.
- **0:10** · The bass pulls the pianist up to speed.
- **0:18** · A horn made from a handclap takes the tune.
- **0:24** · The lights go out. Listen for the wet finger on a cup.
- **0:26** · The band comes back in. The pianist is still playing those
  first four notes, an octave down.

## Take the solo

Choose **View → History and command log** and double-click **Your-turn**
in the branch list. Fourteen notes are missing from **Mouth**. You have
bars 5–8, the whole region called **One more time**. When you hear two
little horn calls, you're almost in.

Double-click the MIDI item on Mouth. Try drawing a C♯5 in bar 5, then
E5, then F♯5. Double-click empty space for each note and drag the right
end of the last one to let it ring. Leave a little room for the bass.
The chords are Dmaj9, C♯m7, Bm11 and F♯m9. At bar 9 the horn takes over.

If you want the original notes back, switch to **main**. On a fresh
**Your-turn**, one project **Undo** also brings them back. **Redo**
opens up the solo again. When you edit the part, your changes stay
with that branch. The other notes keep their pitches, lengths and knob
turns. Later breaths can sound a little different because Mouth uses
noise on each attack.

## Pass it around

| Player | Where it came from | Try this in the piano roll |
| --- | --- | --- |
| Water Piano | [A House on the Water](../house-on-the-water/) | Raise **Splash** on one high note. |
| Stair runner | [The Landing](../the-landing/) | Shorten a pluck by turning down **Palm**. |
| Hush | [Nobody Moves](../nobody-moves/) | Right-click the first low D3 in bar 5. Choose **Draw finger pressure** and round off the first spike. |
| Mouth | [Glasshouse](../glasshouse/) | Turn **Vowel** on a single syllable. |
| Ovation | [A Show of Hands](../show-of-hands/) | Right-click the first C♯4 in bar 9 and choose **Try a word…**. Compare **call** with **away**. |
| Skater | [The Skater](../house-on-the-water/skater.md) | Try **fall** on the C♯4 that slides up near the end of bar 9. |
| Rubbed | [Porcelain](../porcelain/) | Lengthen the C♯5 in bar 12 until it meets the returning band. |

Select the notes you changed and press `A` to hear them through the track.
Each instrument can also travel on its own. Open any of the seven files
under `media/instruments` from **File → Open instrument…**. Keep the
whole `media` folder beside the project when moving it.

## Build the session

From the repository root with the engine, stock plug-ins and Script
Player built, choose a new output folder.

```sh
python3 docs/demos/after-hours/make_session.py build/dev/host/engine/steppe-engine build/after-hours
```

The [builder](make_session.py) collects the seven voices from the other
studies. A fresh studio gets just those instrument files and the
[arrangement](arrangement.py). It writes the notes, pressure curves and
individual turns over MCP. Steppe plays every sound.

The output includes both mixes, `After Hours.wav` and `Your turn.wav`.
A third studio opens the saved project with an empty instrument library,
brings the band in and checks both mixes byte for byte, including after
undo and redo. Omit the output folder to run the checks in a temporary
directory.
