# Known limits

What doesn't work, or works differently than you would expect. When you fix one,
delete its line.

## Recording and playback

- Recording needs the master playrate at 1. Following an external clock turns
  off rendering ahead and stops on reverse playback, and takes drift by however
  far the clock is from 1.
- Of all outputs only a master's can be recorded (`record.mode` `output`).
- A crash can lose up to the last 5 s of a take.
- Changing the loop while recording doesn't change how the takes are cut. They
  follow the loop as it was at the start.
- Plug-ins see stereo at most on their main ports. A wider plug-in, or an effect
  with no main output, passes audio through; only `engine.status` says so.
- An unmonitored output is smoothed when playback cuts. A channel that carries
  live input as well can click.
- A MIDI port slower than the audio device delays all audio, up to 1 s.
- On Windows, two identical MIDI devices cannot be told apart.
- There is no PipeWire or ALSA backend; Linux uses JACK, which PipeWire provides.
- The autosave, once a minute while there are changes, is written on the
  interface's thread. A big project can hold the interface for a moment. The
  sound goes on.

## Launcher and stretch

- A stretched clip launched without warning (a relaunch, a new loop, a switch
  just before the bar) prepares its stretcher in the audio callback, which can
  overrun a small block.
- A launch right after a change of the master playrate can be refused with
  `launch.later`. Launch again.
- `launch.commit` under a pitch-keeping playrate lays items whose stretch phase
  differs from what you heard, and warns. Render the performance with `as_heard`
  for the exact sound. A capture during which a plug-in failed cannot promise
  that.

## Editing

- Audio warp needs matching takes, straight slopes and an item that is not
  looped.
- `fx.copy` leaves envelopes and sidechain routes behind. Take FX have no
  sidechain. There are no FX containers.
- Pan automation does nothing in dual pan mode.
- A take's `pitch` envelope, which only a file can bring, is not played.
- Projects saved before pan laws could be chosen play louder. Nothing corrects it.
- AIFF and Ogg Vorbis can be rendered but not imported.
- A recording may be of any length, but what is made from it is put together in
  memory: a render ends at 93 minutes (at 48 kHz), a frozen track and an exported
  audio item at 46 minutes of stereo.
- Measuring a file (`analyze.*`, `branch.render-ab`) reads all of it into memory.
- Merging a branch that pasted items needs the clipboard it pasted from. If
  Steppe says it is gone, undo the paste on the branch and copy again.
- The undo history of the main branch is saved only when a save asks for it.
- `project.media.collect` without `job` holds up everything else until the files
  are copied. The interface collects instruments, not recordings.

## Racks and modulation

- Cables reach the parameters of CLAP plug-ins only, 16 per plug-in. A parameter
  the plug-in cannot modulate per note follows the first voice.
- The piano roll offers no words for a voice inside a rack.
- Parallel paths inside a rack are not aligned for latency.

## Plug-ins

- Where one plug-in runs can be chosen only by command (`fx.set` with
  `isolation`). The preference covers all that don't say.
- Third-party preset lists (CLAP preset discovery, VST3 programs) are not shown.
- Plug-ins are not told when they render offline. One with a separate quality
  setting for exports uses the one for playing.
- With no audio device running, a plug-in that applies its editor's changes only
  while processing loses them when the editor closes.
- A plug-in that changes its own state without telling the host is saved
  correctly but makes no undo step.
- Bridging protects Steppe from a plug-in's crash. It is no sandbox against
  hostile code. A bridged plug-in on a monitored track costs a round trip per
  block.
- Projects using the first Drumlin drum machine or the Alder electric piano
  retain their settings and open with those parts silent. For a new part
  try [Cairn](specs/cairn.md) or [Firefly](specs/firefly.md). The acoustic
  Drumlin kit has a [session reader](specs/session-readers.md).
- [Cirrus](specs/cirrus.md) and the Yarrow session reader have no
  linear-phase mode.
- The displays of the Lichen and Pollia session readers start empty when
  the audio restarts.

## Music code and scripts

- A score has a [render budget](specs/music-code.md#budgets). A portable instrument may carry 64 MiB of
  recordings. A delay holds 2 s, and a voice 8 s across all its delays.
- A component has no branches, loops or arrays; a score may use 16 of them.
- A live track needs Script Player, and a copied MIDI part cannot carry every
  nuance of an audio score.
- A script plug-in may allocate 1 GiB. Exported source does not include its
  audio files.

## Not measured

Capacity, latency and hybrid-CPU scheduling have been measured on one Linux
machine ([benchmarks](benchmarks.md)). CoreAudio, WASAPI, ASIO, CoreMIDI and
WinMM pass tests against stand-in devices; systematic trials on physical
hardware are still to do, as are windows across monitors with different scaling.
