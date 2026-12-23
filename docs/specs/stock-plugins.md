# Stock plug-ins

A stock plug-in is a [DSP script](../../skill/guides/dsp-language.md)
compiled into a self-contained module. The [build list](../../plugins/stock/CMakeLists.txt)
and the [plug-in guide](../../plugins/README.md) describe how to build and
test one. Plug-ins with retired IDs live in [session readers](session-readers.md).

## What all of them promise

Each processor starts at the project rate. A factory sound must not enable
oversampling. A display may decimate an analysis copy. This leaves the
signal path and the conversion of time constants at the project rate.

The display name is the capitalized folder name and the CLAP ID is
`com.suppleaudio.<folder>`. Both, every saved parameter key and all factory
asset names are permanent. Hosts read physical ranges, units, value text,
activity and help from the parameters in the script.

**The host's block size changes nothing.** Output is the same bit for bit in blocks of 1 to 4096
frames, automation included. Whatever moves on a grid counts frames, never blocks.
`plugin.<name>.blocks` plays 400 parameter jumps both ways.

**A render depends only on the settings.** After `reset()`, and after a second activation at any
rate, an instance plays what a new one would, meters included and a held pedal or bent wheel
forgotten. The [runtime](dsp-scripts.md#running-as-a-plug-in) sees to that, so a script clears nothing by hand.
Only a display that scrolls goes on over an activation. What a script must do is start its own glides at their targets, since the first `update()`
comes before the host's settings. `plugin.<name>.reset` compares with a new instance, and
`reset-stepped` does it again with every switch and choice moved and a signal on the key input, so that a plug-in whose defaults
pass the input through shows its state as well. Randomness comes from fixed seeds.

**Any saved bytes are safe to load.** A damaged state is refused whole, or accepted and then saves
and loads the same again. `plugin.<name>.state` damages each state 600 ways.

Every effect replaces a non-finite input sample with zero before storing it
in a filter, delay, meter or detector. A processor running at unity without
an active stage preserves the input samples, apart from its reported
latency. A change that needs different latency requests a restart.

## Equalization

[Cirrus](cirrus.md) combines sixteen bands, independent stereo placement,
external and internal keys, detector solo and a three-window spectrum.
