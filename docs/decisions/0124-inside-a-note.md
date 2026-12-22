# ADR-0124. Look inside one note, and change the score from there

A breath is audible on one note. Is it the recording, the filter's ring or the saturation behind it? To find out one
has to hear that strike, with its own pitch, touch and noise, at several points of the voice.

## Decision

- **Measure the strike the score has.** Same player, same random streams, all operations running; only what is
  listened to changes. Readings are the raw signals, and listening goes through the note's level.
- **Address operations by source and wiring**, before equal ones are shared. An address that could mean another
  operation after an edit fails.
- **The text is the only instrument.** A trial (another filter, new harmonics, another word on a note) is a change of
  the source that is compiled and played. The reply offers the edit when a comparison of the two whole programs proves
  that it changes what was tried and nothing else, and names every note it reaches. Otherwise the trial can be
  heard and the author edits the code.

## Alternatives

- **Compile a smaller expression for a solo.** It would draw other random numbers and destroy the evidence.
- **Record every wire.** The cost is the length times the size of the voice. One pass keeps a few minima and maxima
  for each stage instead.
- **Patch the running graph, or save an edited graph.** Then there are two answers to what the instrument is, and
  changes the score cannot express.
- **Find the place in the text by its address alone.** A program can build a string, copy a note or use a spelling to
  choose a chord. Only running it again shows what an edit does.
