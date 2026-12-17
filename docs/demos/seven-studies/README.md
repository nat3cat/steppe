# Seven studies and an encore

Take one instrument from each piece. In the last song the seven
musicians play together. The singer leaves you four bars.

## Build the listening page

Start in the repository root with the headless engine, stock plug-ins
and Script Player built. Choose a new output folder. This example uses
the Linux development build.

```sh
python3 docs/demos/seven-studies/make_page.py build/dev/host/engine/steppe-engine build/studies
```

Allow a few minutes and about 2 GB for the sessions and mixes. The
[builder](make_page.py) uses standard Python 3.10 or later, Steppe and
the scores in this checkout. It runs each demo in a private studio.
Open `Seven studies.html` in a browser. The page works offline. You can
send that one file to someone who wants to listen.

The output folder also has eight Steppe projects and the original
stereo WAVs. Open a project's JSON file with the version of Steppe that
made it. Keep its `media` folder beside it. For projects with live
instruments, choose **File → Project instruments… → Bring into this
studio** before playing.

## Listen

Click a time under the picture to start there. **L** repeats that
passage. **A** and **B** switch performances while the music plays.
The other keys are **Space** to pause or resume and **← / →** to move
five seconds.

| Piece | What to listen for | Take home |
| --- | --- | --- |
| [Nobody Moves](../nobody-moves/) | A tune played by pressing into a single held chord. Trade the high fingers for the low ones. | Hush |
| [A Show of Hands](../show-of-hands/) | A brass band made from a clap. Put a coin in the palm. | Ovation |
| [The Landing](../the-landing/) | The singer changes her last note. Which band heard her? | Stair runner |
| [A House on the Water](../house-on-the-water/) | A wet hammer becomes a reed and a bird. | Water Piano |
| [The Skater](../house-on-the-water/skater.md) | A bow drawn across one piano string. Compare the score with a keyboard performance. | Skater |
| [Porcelain](../porcelain/) | A pianist changes the damper pedal. The cup answers. | Rubbed |
| [Glasshouse](../glasshouse/) | A piano line comes back as a voice. | Mouth |
| [After Hours](../after-hours/) | At **One more time**, switch to **Your turn**. | The whole band |

## Play

- Drop a downloaded `.instrument` file on Steppe. Try a soft touch
  and a hard one. Choose **Make playable… → New instrument track**
  to keep the voice in your own song.
- **Nobody Moves** and **After Hours** also have **Take the session**.
  Unzip the song and follow the instructions inside. Both fit in a
  small download because the musicians play live from MIDI. The only
  included recording is two seconds of low A for Skater.
- The line drawing in **Nobody Moves** shows the actual finger pressure
  for each key. The other drawings show peaks in the original stereo
  mixes. The listening page uses MP3. Steppe prints a second float WAV
  in the same pass as each MP3 so the builder can check the encoder's
  input against every sample in the original mix.

The [cue sheet](studies.json) uses seconds for listening points and
`@16` for a position in beats, counted from zero. The page follows the
tempo ramps when it places those cues, bar lines and finger movements.
