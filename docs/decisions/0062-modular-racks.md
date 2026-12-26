# ADR-0062: Racks of modules inside the mixer

The contract is [rack](../specs/rack.md).

## Decision

- **Racks, modules and cables are objects of the project**, with undo, branches and commands. A rack lives on
  a channel.
- **A module is a DSP script** of its own kind ([ADR-0032](0032-dsp-scripting.md)), in one file, so it can be
  shared as one. Modules are MIT, like plug-ins.
- **A cable can go to an input or to any knob.** No module needs an input for each parameter. Signals have
  documented ranges, and a mismatch is a warning, never a refusal.
- **Modules run in order, without delay along cables.** Inside a loop they run frame by frame, and the cable
  that closes it carries the last frame. Control values are read on a 32-frame grid fixed to the song, so a
  patch renders the same everywhere, whoever wrote its modules.
- An edit keeps the state of what it did not touch. A seek restarts everything, as it does for plug-ins, but in
  a rack someone plays into only what keeps time with the song.
- **An Out feeds a channel as its input, or is added to a buss or master after decoding**, linearly, since it
  was never encoded. It follows its home channel's mute and solo.
- **A channel has one input:** audio, MIDI or a rack. A keyboard plays a rack through a MIDI send.
- Latency of plug-ins in a rack is reported and compensated, at its outputs and between parallel paths inside
  the patch: that delay is the computer's, and nobody patched it. Loops keep their own timing. A rack can turn
  it off, and those made before have it off, since they would sound different.
- **Stock modules expose the signals between their stages**: notes, control voltages and what happens inside
  a circuit are cables. Oversampling is a switch, off by default. Cables carry signals one way; there is no
  circuit solver.

## Alternatives

- **The rack as a plug-in:** its patch would be outside undo, merging and commands.
- **One frame of delay in every cable:** simple, but ten modules lag ten frames, and running frame by frame
  everywhere costs several times as much.
- **Leaving block-size independence to module authors:** each would have to get it right.
- **Audio and MIDI inputs together on a channel:** a singer's take was not recorded because a keyboard was
  still selected.
