# Stock plug-ins

A stock plug-in is a [DSP script](../../skill/guides/dsp-language.md)
compiled into a self-contained module. The [build list](../../plugins/stock/CMakeLists.txt)
and the [plug-in guide](../../plugins/README.md) describe how to build and
test one. Plug-ins with retired IDs live in [session readers](session-readers.md).

## Signal and level

| Plug-in | Use | Try this |
| --- | --- | --- |
| [Rill](rill.md) | Channel trim, polarity, width, timing and reference matching | Align two mics and check their sum in mono. |
| [Cirrus](cirrus.md) | Equalization and dynamic bands | Pull a partial out of a chord or follow the level of a sidechain. |
| [Undertow](undertow.md) | Compression | Drag the threshold on a recorded peak and limit the gain reduction. |
| [Ibis](ibis.md) | Gate, expander, ducking and transient shaping | Teach the key the difference between a drum hit and spill. |
| [Scree](scree.md) | Spectral attenuation and de-essing | Paint where to listen for a ring, sibilant or masking signal. |
| [Kestrel](kestrel.md) | Limiting | Set the output ceiling and link the two releases. |
| [Cornice](cornice.md) | Mastering soft clipper | Round short peaks and colour sustained notes. Drag the joint to soften the attack. |
| [Meridian](meridian.md) | Loudness, spectrum and stereo comparison | Pin a mix and compare it with a second pass. |
| [Wren](wren.md) | Strobe tuner and reference tone | Watch the upper partials of a piano string move past the fundamental. |

## Colour and space

| Plug-in | Use | Try this |
| --- | --- | --- |
| [Silt](silt.md) | Saturation | Drive a set of slipping springs and listen to the change alone. |
| [Basalt](basalt.md) | Amplifier, speaker and microphone pair | Aim two mics at the same cone and inspect their combined response. |
| [Whorl](whorl.md) | Rotary speaker | Park the bass drum and move a pair of mics around the spinning horn. |
| [Eddy](eddy.md) | Chorus, flanging, phasing and tremolo | Draw one lap of a stereo movement. |
| [Estuary](estuary.md) | Delay | Paint a rhythm of echoes that repeats as a unit. |
| [Cavern](cavern.md) | Reverberation | Place a source and shape the reflections in a connected space. |

## Keys, strings and drums

| Plug-in | Use | Try this |
| --- | --- | --- |
| [Linden](linden.md) | Acoustic and prepared pianos | Open Workshop and place a bolt on just the upper half of a grand or upright. |
| [Firefly](firefly.md) | Electric keyboards | Strike a reed, pluck one or play an electric grand. |
| [Bayou](bayou.md) | Electric tonewheel organ | Sweep the drawbars, rewire the contacts and coast between two speeds. |
| [Grove](grove.md) | Pipe organ | Combine stops across the manual and pedal divisions. |
| [Strata](strata.md) | Electric bass | Move between frets and combine the two pickups. |
| [Cairn](cairn.md) | Acoustic drum kit | Play the heads, rims, wires and bronze through separate outputs. |

## Orchestra

| Plug-in | Use | Try this |
| --- | --- | --- |
| [Canopy](canopy.md) | Bowed and plucked strings | Play violin, viola, cello or double bass as a solo or a section. |
| [Dew](dew.md) | Concert harp | Pluck one string and damp the others as the harmony changes. |
| [Zephyr](zephyr.md) | Woodwinds | Connect notes on flute, piccolo, clarinet, oboe or bassoon. |
| [Aurora](aurora.md) | Brass | Shape notes on trumpet, horn, trombone or tuba. |
| [Flint](flint.md) | Concert percussion | Play bars, bells, timpani and the unpitched section. |
| [Rime](rime.md) | Bowed, rubbed, scraped and struck surfaces | Drag the bow towards the edge of a cymbal and listen for a change of mode. |

## Synthesis and sampling

| Plug-in | Use | Try this |
| --- | --- | --- |
| [Sundog](sundog.md) | Synthesizer | Draw partials and move them between stereo voices. |
| [Moraine](moraine.md) | One recording | Play it in tune, stretch it, scatter grains or trigger slices. |
| [Shoal](shoal.md) | Multisampler | Map pads, velocity layers and alternate takes to eight stereo pairs. |

## What all of them promise

Each processor starts at the project rate. A factory sound must not enable
oversampling. A display may decimate an analysis copy. This leaves the
signal path and the conversion of time constants at the project rate.

Stock editors keep the background, graphs and playable surfaces dark.
Bright marks pick out the signal, a control you can grab or a note in play.
A keyboard keeps the light and dark keys distinct even at rest.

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

**The tail it reports is true.** A second at full scale, or a chord let go, stays below -120 dBFS once the tail and
the latency are over, at any setting. It follows the settings, with the time constants of `plugins/common/script/decay.h`,
and is endless while something is frozen, feeds back without loss, hisses or plays by itself. A host may then
[leave the plug-in out](session-plugins.md#when-it-isnt-called), and what comes after sounds as if it had been called
throughout: free LFOs go on by the time that went by. What cannot be caught up with keeps a plug-in awake: a turning
rotor, a wind, a loudness meter that counts silence. So does a delay line, a loop or a grain memory until it is empty,
for as long as it lasts after the last echo written to it: at rest it stands still, and a longer time would bring back
what it holds. `plugin.<name>.tail` compares an instance that rests with one that doesn't, also while every parameter
is turned after the rest. With `--patient` the check tries every factory patch and many more values.

**Any saved bytes are safe to load.** A damaged state is refused whole, or accepted and then saves
and loads the same again. `plugin.<name>.state` damages each state 600 ways.

Every effect replaces a non-finite input sample with zero before storing it
in a filter, delay, meter or detector. A processor running at unity without
an active stage preserves the input samples, apart from its reported
latency. A change that needs different latency requests a restart.
