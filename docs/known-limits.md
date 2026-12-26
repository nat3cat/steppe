# Known limits

What doesn't work, or works differently than you would expect. When you fix one,
delete its line.

## Recording and playback

- Recording needs the master playrate at 1.
- Following an external clock turns off rendering ahead and stops on reverse
  playback.
- Of all outputs only a master's can be recorded (`record.mode` `output`).
- A power cut can lose the last 5 s of a take.
- A note you hold into a rack ends when playback stops or seeks. On a track it
  goes on.
- A MIDI port slower than the audio device delays all audio, up to 1 s.
- There is no PipeWire or ALSA backend; Linux uses JACK, which PipeWire provides.

## Launcher and stretch

- `launch.commit` lays items whose stretch phase differs from what you heard, and
  warns, if the playrate kept the pitch or a warped clip was repeated: the clip
  goes round without a seam, and an item is stretched from its own start. Render
  the performance with `as_heard` for the exact sound. A capture during which a
  plug-in failed cannot promise that.

## Editing

- Audio warp needs matching takes and straight slopes.
- Imported files, and recordings from before projects noted which files were made
  together, are stretched each on its own. At another speed, microphones among
  them lose their phase. **Quantize audio** keeps it, but once one of them is
  printed or deleted, the others sound different. Print them all at once.
- Take FX have no sidechain from another track.
- There are no FX containers. Use parallel FX or a rack.
- A take's `pitch` envelope, which only a file can bring, is not played.
- Projects saved before pan laws could be chosen play about 3.5 dB louder for each
  strip on the way to the master. They say so when they open.
- Merging `main` into a branch is refused if items were pasted on `main` since
  the branch left it and the project was opened again since then. Merge the
  branch into `main` instead.
- The undo history of the main branch is saved only when a save asks for it.

## Racks and modulation

- Up to 32 cables reach one plug-in's parameters. A parameter the plug-in cannot
  modulate per note, as in every VST3, follows the first voice.
- A voice inside a rack has no words on the piano roll, since gates play it. Put
  it on the track to use them; **Try a word…** says so.

## Plug-ins

- What a plug-in changes without telling the host is an undo step once its editor
  closes or loses the keyboard. Outside its editor, or while automation or a
  modulation moves the effect, it is saved but makes no step.
- A plug-in by another maker that takes the keyboard for its window keeps every
  key, `Space` too, until you click outside it.
- Bridging protects Steppe from a plug-in's crash. It is no sandbox against
  hostile code. A bridged plug-in on a monitored track costs a round trip per
  block.
- Projects using the first Drumlin drum machine or the Alder electric piano
  retain their settings and open with those parts silent. For a new part
  try [Cairn](specs/cairn.md) or [Firefly](specs/firefly.md). The acoustic
  Drumlin kit has a [session reader](specs/session-readers.md).
- [Cirrus](specs/cirrus.md) and the Yarrow session reader have no
  linear-phase mode.

## Music code and scripts

- A score has a [render budget](specs/music-code.md#budgets). A delay holds 2 s, and a voice 8 s across all its
  delays.
- A component has no branches, loops or arrays; a score may use 16 of them.
- A live track needs Script Player, and a copied MIDI part cannot carry every
  nuance of an audio score.
- A script plug-in may allocate 1 GiB. It holds the first 10 minutes of a sample
  file and the first 20 seconds of an impulse response. Exported source does not
  include its audio files.

## Not measured

Capacity, latency and hybrid-CPU scheduling have been measured on one Linux
machine ([benchmarks](benchmarks.md)). CoreAudio, WASAPI, ASIO, CoreMIDI and
WinMM pass tests against stand-in devices; systematic trials on physical
hardware are still to do, as are windows across monitors with different scaling.
