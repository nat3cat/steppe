# A House on the Water

Listen for the whistle before the band comes in. It's the splash of a
piano hammer played backwards. The reed that answers it is the same piano
played forwards, slowed down until a high E fits in the player's throat.

The five musicians share one recording. Steppe makes that recording too.
You can play all six instruments on the little keyboard in the music editor.

For a bow you can hold on one key, try [The Skater](skater.md), a second
duet made from the same low A. You can play the written score and then
take over the bow part from the piano roll.

## Play just the piano

[Water Piano](water-piano.instrument) holds the instrument from the
opening study, with its five knobs. Choose **File → Open instrument…**. Try a low A twice, first lightly
and then firmly. Raise **Ripple** and play it again. For a long hold,
choose **Make playable… → New instrument track** and play a MIDI keyboard.
This is the original version 1.0 export, also used to check that older files
still open. [Read the score](water-piano.lua) for the annotated design
and the pianist's part.

## Open the session

With a dev build, run this from the repository root.

```sh
python3 docs/demos/house-on-the-water/make_session.py build/dev/host/engine/steppe-engine build/house-on-the-water
```

Choose a fresh output folder for each run. Open `house-on-the-water.json`
in Steppe and press Play, or listen to the WAV beside it. To take the
session somewhere else, copy the whole folder including `media`. The
project plays without extra plug-ins, an interpreter or this checkout.

## Take it apart

1. Double-click **Gannet**. Turn **Loop** on, then press **Preview**.
   Move **Attack** by a hundredth of a second. This moves the needle
   across the instant the hammer lands. **Open** changes the vowel.
   Turn on **In mix** to judge it against the band. **New take** keeps
   both versions.
2. Try the four white keys C2, D2, E2 and F2 on **Flint**. A tap is enough
   to let a drum ring. Click a strike in the phrase to hear it by itself
   and jump to its line. The brushes fall just behind the beat.
3. Solo **Jetty** and **Undertow** together. The bass player lets a low A
   run. The bows keep returning to it every 62 ms, matching the phase of
   the vibrating string. **Gull** runs the recording backwards in stereo.
4. Clear the solos, unmute **Water Piano** and start at the **Material**
   marker at bar 11. Listen for that low A at the very start and the
   high E just over four seconds in. The render ends before this study.
5. Switch to the **Ensemble** project branch. The entire band shares one
   program, one random sequence and one room. This is another performance
   of the piece. Switch back to **main** for separate faders and takes.

For a closer listen, right-click the first Gannet note. Start on
**Recording** and press Space. Go down through the two high-pass filters
and try the second band-pass on its own. At **Sum**, alternate **B** and
**D** to hear how much of the reed comes from that second resonance.
Muting B here sounds exactly like turning **Open** down to zero. Press
Enter to see how the two parts fit together.

Switch off **Loop** and **In mix**. Hold Ctrl (Cmd on Mac) and drag the
last digit of `pitch * 2.02` to the right until it reads `2.14`. Release
to hear the same note through the retuned filter. Try `2.81` next, then
undo twice. The note and its timing stay the same.

On any part, **Library → Save current draft…** keeps a copy of its code. The line
`-- @example` separates the sound from the performance so you can borrow
the instrument with **Insert functions**. Choose a recording as Material
in the new project. A different piano will have its own useful moments.

**Make playable…** exports a named voice to Script Player. Start with
Flint if you'd like to copy the notes to a piano roll. The keys carry the
slice choices. Undertow and Gull give their notes individual playback
offsets that MIDI can't store. You can still play the instruments or keep
the precise performance as audio. A sampler installed in the local script
library needs its companion WAV there.

## Rebuild it

The [builder](make_session.py) talks to two private instances of the MCP
engine. The first writes the project. The second reopens it, checks every
sampler against the recording, plays a key on each, renders the mix and
checks that the Ensemble take can be recreated byte for byte in that
build. Omit the output argument for a test in a temporary directory.

All sound and timing come from the Lua scores and Steppe. The band plays
38 quarter beats at 93 BPM with seed 207. [Water Piano](water-piano.lua)
plays 32 at 120 BPM with seed 1. Try editing
[Gannet](gannet.lua), [Flint](flint.lua), [Jetty](jetty.lua),
[Undertow](undertow.lua) or [Gull](gull.lua). The
[music code guide](../../../skill/guides/music-code.md) and its
[reference](../../../skill/guides/music-code-reference.md) describe each
function and the corresponding commands.
