# Pollard

The stock drum sampler: sixteen pads on sixteen keys from C2, the General MIDI map from kick to
ride. One script, `plugins/legacy/pollard/script/pollard.cpp`; what every stock plug-in promises is in
[session readers](session-readers.md#what-all-of-them-promise).

Each pad plays a region of its file through an envelope and a filter to the main output or one of
eight more. The voice is the one [Coppice](coppice.md) plays, without loops, slices and the ladder
filter. Velocity layers, round robin over several files, a sequencer, sends and effects are left
out.

## A hit

```
 key ── pad (key − first key; outside 0..15 silent) ── choke: the group's voices fade over 10 ms
        │ its variation: pitch, level, start
        ▼
   region ── read (cubic, oversampled, its speed from Tune) ── filter ── amp (env × velocity × level, pan)
        ▼
   the pad's output: its voices summed ── down to 1x ── −6 dB ── output ── safety limit
```

- **Voices**: 32 for all pads. A stolen one fades over a few milliseconds, and a region's last
  millisecond fades. The start does not, so an attack stays sharp.
- **Choke**: a hit in a group fades every sounding voice of the group, its own pad's too. A repeated
  open hat cuts itself off, as it cuts the closed one.
- **Vary** moves each hit's pitch by up to a quarter tone, its level by up to 2.5 dB and its start by
  up to 1 ms. The amounts come from the pad's count of hits since the plug-in started, so a render
  repeats.
- **Outputs**: a pad on an extra output leaves the main mix, and the main meter with it. In Steppe
  the track becomes 18 channels wide ([decision 0020](../decisions/0020-auxiliary-channels.md)). Each
  output is brought down once; one that has been silent for 4,096 samples rests.
- The fixed −6 dB leaves room for hits together: factory hits peak at −1 dBFS.
- The tail is the longest gated release, or what is left of a hit that plays on, plus 20 ms.

The cutoff has one default, 20 kHz, which leaves a low-pass open and a high-pass almost closed. A
patch that turns a filter on sets the cutoff too. The editor moves an untouched cutoff to the open
end of the type that is chosen.

**The keys have names**, "Pad 1" to "Pad 16" wherever the first key puts them, which a host shows in
its piano roll.

## Kits and factory hits

A pad's file is the property `padN`: a path, or `factory:<family>-<hit>.flac`. There are three
families: `analog-` and `fm-`, after drum machines, and `hand-`, percussion. The factory patches are
seven kits. The default, Analog Kit, is laid out on the General MIDI keys, with one tom at six
pitches.

The hits in `plugins/legacy/pollard/samples/` are first-party and CC0, 48 kHz, 16-bit and mono, and start
with a fade of 0.5 ms. They were rendered from Marram as Coppice's samples were, and like those,
[their names and audio are permanent](coppice.md#the-sample-and-the-factory-samples).

## The editor

Pads stand in four rows of four, pad 1 at the bottom left as on a drum machine. Pressing one selects
it and plays it, harder the higher it is pressed. Pads that share a file, as the toms do, show their
tune.
