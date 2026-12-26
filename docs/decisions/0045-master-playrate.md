# ADR-0045: The master playrate changes sources, not the mix

## Decision

- **The graph always runs in device time.** The playrate, 0.25 to 4, moves a clock that items, MIDI,
  automation and transport read. Audio is resampled or stretched at its source, before effects and before it
  meets live input. Instruments and live input keep their pitch and timing; plug-ins see the played tempo.
- With pitch kept, stretching is Signalsmith's, with its work spread over 10 ms so that no block pays for a
  whole hop.
- **Moving the knob does not make a new plan.** Both executors get the same change for the same frame, and
  the rate glides. Everything else about the playrate goes through a prepared plan.
- **The rate that was asked for and the rate that is heard are two values.** The second follows after the
  audio already rendered.
- Stretchers are prepared before they are needed: an item's off the audio thread, a launched clip's a little
  in each block before its switch, and at a start, a seek or a new loop also off the audio thread.
- **A take gets the speed that undoes the rate it was recorded at.** So it lies on its beats at every rate, and
  the file holds what came in. Its pitch follows, as on tape, unless the playrate kept the pitch.
- At exactly 1 without an envelope the ordinary path runs, bit for bit.

## Why

Converting the finished mix would slow down what the player hears of their own playing and change the pitch
of instruments. Converting between strips would sit inside the console's encoding
([ADR-0019](0019-console9-strips.md)).

## Alternatives

- **Two graphs, for playback and for monitoring:** shared effects and sidechains would differ between them.
- **A new plan for each step of the knob:** the cost grows with the song, and a late one had to seek.
- **Skipping quiet passages in the stretcher:** cuts tails. Only exact silence is skipped.
- **Stretching apart what was recorded at once but doesn't hear each other**, such as a synth beside drums. A
  steady chord that is stretched alone leaves 29 dB between it and what doesn't belong to it, beside hits as loud
  as itself just as much, and 27 dB if they are 12 dB louder. Only beside something 20 dB louder or more is the
  quiet file heard to be purer alone. The mix, though, comes out further from what was recorded, for each of five
  instruments beside a kit, unless one is 24 dB louder. Nor does the sound tell the two apart: a microphone 80 m
  away, or one with a spill 30 dB down, agrees with the kit no more than a bass does that plays along. Someone who
  wants a file by itself says so with `audio.recording.detach`.
