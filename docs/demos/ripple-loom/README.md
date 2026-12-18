# Ripple Loom

Four bars at 108 BPM. A six-note figure slips one step at each bar line.
Every fourth triplet gets a stronger accent. Listen for the bass answering
those accents, then for the harmony dropping a fourth in bar three.

Build the song in a new folder from the repository root.

```sh
python3 docs/demos/ripple-loom/make_session.py build/dev/host/engine/steppe-engine "Ripple Loom"
```

Open the resulting project and use `music.bring` to install the collected
Reed if the studio doesn't have it. The builder does that in a second
empty studio and checks that the rendered WAV is byte-identical.

## Follow one gesture

1. [Shuttles](wheel.cpp) reads the rack transport. Its pitch, gate and
   touch play the [Reed](reed.lua). The same Bend processor that rounds
   off the reed’s sawtooth also shapes Light in the rack. The builder
   installs it with `music.module`. Its output sweeps the cutoff via a cable
   to the instrument's named inlet.
2. Two calls to `rack.capture` print the 34 notes and the continuous
   Light signal separately. Both stay linked to the rack. After a patch
   edit, open **Linked captures…** to see which takes need a refresh.
   The builder checks that both list Weft as a current consumer on reopen.
   Leave the Light track muted. This slow
   control voltage is data and should stay out of the speakers.
3. [Weft](answer.lua) reads the first item with `part()` and the second
   with `buffer.input(0)`. It looks up Light at each strike and pans the
   answering chime in the opposite direction. Change the sign of
   `side` to switch sides.
4. The [builder](make_session.py) saves the project, checks the dependency
   list with `project.collect` and uses the returned hash to collect it.
   Keep the project, media and modules together when moving the song.
