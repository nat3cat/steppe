# Coppice

The stock sampler: one sound, played three ways. *Classic* pitches it across the keys with a sustain
loop, *one-shot* plays it whole at any key, *slice* cuts it up, a slice a key. One script,
`plugins/legacy/coppice/script/coppice.cpp`; what every stock plug-in promises is in
[session readers](session-readers.md#what-all-of-them-promise).

Where Coppice has what [Marram](marram.md) has, it has the same keys, filters, envelopes, LFOs,
routes and look, so that whoever knows one knows most of the other. Zones, velocity layers, round
robin, time-stretching, recording and reading a file's root or loop points are left out.
[Pollard](pollard.md) plays sixteen pads with the same voice.

**The voice is shared** through `<supple/sampler.h>`
(`plugins/suite/runtime/include/supple/sampler.h`): reading a file, envelope, filters, LFO shapes
and finding hits. It is a public header of the script language, and the compiler carries its text.

## A voice

```
 note ── region (start..end, reversed or not) ── a playhead, its speed from the key,
         │                                       root, transpose, tune, env2, bend, glide
         │ classic: the loop, held while the key is
         │ one-shot: the region to its end      slice: slice k, trigger / gate / thru
         ▼
   read (cubic, oversampled) ── filter ── amp (env × velocity × volume, pan) ── voices summed
   ── down to 1x ── −9 dB ── output ── safety limit
```

- A file arrives resampled to the session's rate and already measured, so slices, the waveform and
  Normalize are right in the first block that has it. A voice reads as many channels as the file
  has.
- At 2x a sound can go up an octave without aliasing, at 4x two. Latency is 0, 1 or 2 samples.
- Control runs every 16 samples of a voice's life, as Marram's.
- A region's last millisecond fades out. Its start does not, which keeps a drum's attack sharp; a
  start in the middle of a sound wants some `amp.attack`.
- When the file changes, every voice fades out over a few milliseconds.
- The fixed −9 dB leaves room for a chord: factory samples peak at −3 dBFS.
- The tail is the longest release, or what is left of a note that plays on without its key, plus
  20 ms.

An end before the start plays the frames between them. Reversed, the loop runs backwards too.

## Loop and slices

`loop.snap` moves each end to the nearest rising zero crossing within 5 ms. The crossfade is
equal-gain and at most half the loop. With `loop.release` a released note leaves the loop and plays
to the region's end.

**Transients** are found in the region's level: a hop that jumps over the ones before it by a ratio
the sensitivity sets, stands above a floor under the loudest hop, and comes at least 50 ms after
the last. Each is then placed to the frame, and moved back to the zero crossing before it. There
are at most 64, and the region's start is always the first. A key past the last slice is silent.
In mono each slice cuts off the last, the classic chop.

## Modulation

Marram's, with two envelopes and two LFOs. `sample.start` is a destination too, read as a note
starts: `"velocity>sample.start": {"amount": "20 %"}` starts harder notes later.

## The sample and the factory samples

The file is the property `sample`: a path, or `factory:<name>` for one inside the plug-in
([semantic params](semantic-params-extension.md#the-patch)). A new instance plays
`factory:keys.flac`.

The factory samples in `plugins/legacy/coppice/samples/` are first-party and CC0, 48 kHz and 16-bit, each
peaking at −3 dBFS. They were rendered from Marram out of `recipes.json` there, by
`tools/factory-samples/render.py`. The break is made of Marram's kick, snare and hats.

**Their names and their audio are permanent**, because saved projects point at them. A changed sound
ships under a new name beside the old file, and `render.py` leaves a file that exists alone. A
render of the recipes today has the level of the files that ship but not their samples, because
Marram's sound is free to change and the files are not.

The Script Player has no factory files: the default shows as missing there, and a `factory:` path is
refused.
