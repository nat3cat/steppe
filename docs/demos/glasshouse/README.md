# Glasshouse

An electric piano in the rain. The high notes in the opening come back
as a voice, and the voice comes back in pieces.

- **0:08** · The first kick pulls the floor out from under the chords.
- **0:23** · A word opens as the note bends up. Listen for the little
  answer at the end of the line.
- **0:54** · The drums leave. Two bows lean into each note from opposite
  sides. The singer gets through the next eight bars on eleven syllables.
- **1:09** · A sampler steals the first word and plays it backwards.
- **1:32** · The voice sings against its own recording.
- **1:48** · The rain comes back through the gaps in the electric piano.

## Open the song

From a dev checkout, pick a new output folder and run

```sh
python3 docs/demos/glasshouse/make_session.py build/dev/host/engine/steppe-engine build/glasshouse
```

Open `glasshouse.json` in Steppe and press Play. There's a stereo mix
beside it. Move the project with its `media` folder. All the scores and
their settings live in the project. The audio plays without Script
Player or this checkout.

The **Instruments** folder holds twelve playable voices. In a new song
choose **Item → New music code… → Library… → Open instrument…**. Open
**Mouth** and try **Add phrase**. For held notes, choose **Make playable…
→ New instrument track** and play C4 on a MIDI keyboard. Play softly,
then hold a harder strike. **Word** sets how long the vowel takes to
change. Put **Shards** on a track the same way. Hold A4 for a couple
of seconds, then turn **Speed** down through zero while the key is
still down. The tape travels back over what you just heard. For a short
backwards preview in the editor, start with **From** around 2 seconds.
The file contains the whole first hook, including the echoes.

## Change a note, a part or the mix

1. Double-click **Mouth · 13** in *First breath*. Or stop in the hook,
   select the Mouth track and choose **View → Music scores… → At
   playhead**. Open the score under the playhead. Click a note in the
   strip below the code. Right-click it to look inside and hear one
   vowel band. Find the first `{1.52,78,1.14,-2}` in the hook. Hold Ctrl
   (Cmd on a Mac) and drag the last number towards zero. Listen to that
   F♯ lose its upward slide. Turn **Scoop** to move the whole line.
2. Try **Make playable… → New track with piano-roll notes** here. Mute
   the original Mouth track before listening. The new track has one
   instrument and the individual notes still turn **Scoop**, **Word**
   and **Vowel**. Double-click the MIDI item and open **Turn** to edit
   one of those gestures. The shared room and echoes stay on the audio.
   Drag the new track into **Glass** to keep the dip on each kick.
3. Double-click **Tines · 29** in *Under glass*. Bring **Tone** down.
   Preview in the mix and keep it as a **New take**. Sections overlap
   by six beats to let the old chord ring under the next attack.
   Right-click **Tone** and choose **Set in other scores…**. Enter 1.25.
   Check that the bridge stays unticked. Update the other eight scores
   together, listen to the transition and try **Undo update**.
4. The muted **Foot** is a piano roll. Move one kick. The drum and the
   two drawings called **Room for the kick** still use their saved
   readings. Click **3 scores…** in the roll. Look for **Kick** and the
   volume drawings on **Glass** and **Sub**. Choose **Update 3 scores**.
   **Undo update** lets you hear the old timing again. **Depth** sets
   the dip in dB. The bass gives way more than the chords do.
5. **Shards** reads a recording. To cut up a different hook, pick one
   of the full Mouth sections as **Material** and listen to the reply.
   Keep the earlier take to compare the two.

With an agent, try [changing the nine Tines scores together](../../../skill/guides/music-code.md#make-one-change-across-a-song).
A brighter default leaves your darker bridge alone. Likewise
`music.revise` can update the drum and both dips in one undo step.

## How it was made

The original piece used a Python synthesizer. Here all ten audible
parts, the foot and both volume curves are scores. Python arranges them
through MCP. It sets the key, tempo, chord ruler, regions, routing and
faders. It joins small Lua files so each saved section can play by
itself. [Mouth](mouth.lua) has a four-bar keyboard example. The session
keeps that instrument and gives it the [full part](lead.lua).
[Changes](changes.lua) lets the piano, droplets, strings and bass find
their chord shapes again after an edit to the ruler.

The builder closes the engine, reopens the song and checks three
performances against the saved audio, including the sampler that reads
the singer. A third engine opens just the instrument files. The same
key must give the same samples and each voice must generate the same
plug-in as it did in the song. Omit the output folder to run all these
checks in a temporary directory.
