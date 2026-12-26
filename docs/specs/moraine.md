# Moraine

[Moraine](../../plugins/moraine/script/moraine.cpp) plays one mono or stereo
recording as a pitched instrument, a set of slices or a cloud of grains.
It has sixteen voices, zero latency and the
[stock guarantees](stock-plugins.md#what-all-of-them-promise).
Its [factory recordings](../../plugins/moraine/samples/recipes.json)
come from scores played through the stock instruments and effects. A saved patch
plays the embedded FLAC. The score documents how to make it. For a byte comparison
with `cinders.flac`, use the clarinet in Zephyr and the horn in Aurora from the
commit that adds the recording. Find it with
`git log --diff-filter=A -1 --format=%H -- plugins/moraine/samples/cinders.flac`.
The [renderer](../../tools/factory-samples/render.py) accepts the folder of built
modules with `--plugins`. Its `--check` compares a private render with the shipped
file and preserves the sound of saved projects when an instrument changes.

## The part that plays

The loader converts to the project rate, measures attacks and prepares
[lower octaves](dsp-scripts.md#running-as-a-plug-in). The editor and the
instrument use this same clock. In and Out are fractions of the recording.
The interval includes In and excludes Out, so reverse starts one frame
before Out. A and B use the same coordinates. When the trim moves past a
loop point the loop stays inside the trim with at least two frames. A
one-frame trim cannot loop.

On each key press the voice takes the current trim, direction, loop,
motion and key mapping. Subsequent edits to these apply to the next note.
A replacement file fades out voices from the old file. They cannot start
reading the new one partway through. Lifting a key releases its envelope.
One shot ignores the lift and plays through the end, with loops and
Freeze disabled. A new slice with Choke on releases the other slices
even in One shot.

Tape moves the head as fast as the pitch requires, up or down six octaves.
At unity, with the filter open and level and envelope at unity, the samples
pass through exactly. Repeat blends the last Splice frames with the first
ones, then resumes past that overlap. Subtract the overlap from the loop
length to find the period. Return reverses at each end. Both endpoints
play once, giving a period of twice the distance between them.

## Two clocks

Stretch and Cloud move a transport head at Speed. The reading heads
follow pitch. With a tempo division, the trim spans the selected number
of quarter notes at the host tempo. A slice takes its share of the time.
Freeze stops the transport at Scan, measured inside the whole trim or
current slice, even past the end of a loop. The reading heads keep moving.

Stretch prepares each handover before the start of the overlap. If the
two clocks already agree it keeps reading. Near a detected attack, both
windows aim to play that attack on the same output frame, including
across a repeat. Otherwise the louder channel guides the choice for
both channels. The search compares irregularly spaced probes, first
preferring matches near the clock, then refining the phase without
that preference. Leaving a distance penalty in the last step pulls the
pitch of sustained bass notes toward the transport speed. Work on
candidates is spread over successive output frames. The window size is
set at note-on. Short windows follow transients and long ones favour
low notes. Extreme ratios can smear attacks or repeat part of a sound.

Cloud starts a grain roughly every quarter window. New grains can take
different pitch intervals, lengths, stereo positions and offsets from
the transport. They reflect at the trim instead of reaching into a
neighbouring slice. Each grain keeps its own pitch interval while
following bends. The grain windows meet at zero with zero slope, and
there is room to finish old grains as the length changes.

## Finding and editing a sound

Drag in the waveform to trim. Alt-drag draws a loop. Shift bypasses
zero-crossing snap and gives fine control of a handle. The wheel zooms
about the pointer. Shift-wheel and Ctrl-drag pan. The overview stays
on the full file. Zoom far enough to see individual samples and the
four position fields switch from seconds to frame numbers. Select a
field and type a value. Enter applies it and Escape cancels.

After clicking the drawing, use Tab or Shift-Tab to select an edge.
Left and Right nudge it one sample or ten with Shift. Z fits the trim,
F fits the whole recording, R reverses, M changes motion and H shows
the guide. Shift-click a piano key to set the root. A estimates the
root and fine adjustment from a periodic passage near the start of the
trim. L looks near B for the waveform that best matches A in both
channels and sets up a repeat without overlap. Audition a join by
holding the play button or a key.

S finds up to 31 interior attacks in the trim using Sensitivity, and
G divides the trim evenly. Each cut is stored relative to the trim,
with zero following the even grid. Crossing two cuts by automation
collapses intervening slices to silence. Double-click to split and
Alt-click a flag to join. Drag across pads to play the new order.
The piano roll names the slices in order from Root through MIDI key
127. In pitched mode it marks the root alone.

[Response measurements](../../plugins/stock/response/moraine.py) check
identity, single-frame accuracy across wraps, pitch, freeze, slice
gates and editor gestures. [Voice tests](../../plugins/moraine/tests/heads.cpp)
cover changes of file and control timing across block sizes.
