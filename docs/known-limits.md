# Known limits

What doesn't work, or works differently than you would expect. When you fix one,
delete its line.

## Recording and playback

- Recording needs the master playrate at 1. Following an external clock turns
  off rendering ahead and stops on reverse playback, and takes drift by however
  far the clock is from 1.
- Recording a track's output (`record.mode` `output`) is refused at record start.
- A crash can lose up to the last 5 s of a take.
- Changing the loop range while loop recording is not handled.
- Plug-ins see stereo at most on their main ports. A wider plug-in, or an effect
  with no main output, passes audio through; only `engine.status` says so.
- An unmonitored output is smoothed when playback cuts. A channel that carries
  live input as well can click.
- A MIDI port slower than the audio device delays all audio, up to 1 s.
- On Windows, two identical MIDI devices cannot be told apart.
- There is no PipeWire or ALSA backend; Linux uses JACK, which PipeWire provides.

## Launcher and stretch

- A stretched clip launched without warning (a relaunch, a new loop, a switch
  just before the bar) prepares its stretcher in the audio callback, which can
  overrun a small block.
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
- Projects saved before pan laws could be chosen play louder. Nothing corrects it.
- AIFF and Ogg Vorbis can be rendered but not imported.
- Merging a branch that pasted items needs the clipboard it pasted from. If
  Steppe says it is gone, undo the paste on the branch and copy again.
- The undo history of the main branch is saved only when a save asks for it.

## Racks and modulation

- Rack clocks don't follow a track's playrate envelope.
- Cables reach CLAP plug-ins only, the first voice, 16 parameters per plug-in.
- Parallel paths inside a rack are not aligned for latency.

## Plug-ins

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
- A project with the first Drumlin (the drum machine) opens with it silent.
  Remove it and add Drumlin again.
- Yarrow has no linear-phase mode.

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
