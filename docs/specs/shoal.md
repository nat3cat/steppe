# Shoal

[Shoal](../../plugins/shoal/script/shoal.cpp) plays sixteen mono or stereo
recordings from a drum grid or a keyboard. It has a stereo main mix, eight
stereo pairs, zero latency and the [stock guarantees](stock-plugins.md#what-all-of-them-promise).

For a kit start with **Brine**. Play keys 36 through 51, from the bottom
left across each row and then up. **Turnstones** puts two takes on each
of the first eight keys. **Two tides** switches with velocity instead.
For a pitched part try **Ocean drums**, with two strikes at each of two
dynamics in each of four registers. **Start** gives the whole keyboard
to a single pad. Select any other pad and press M to bring it in.

The forty-eight [factory sounds](../../plugins/shoal/samples/recipes.json)
are original synthetic recordings. The [percussion score](../../tools/factory-samples/percussion.py)
combines resonant strikes, rattling beads, vibrating metal and air bursts.
The recordings ship in the plug-in. Loading a user file replaces one pad
and retires any voices using that recording. Other layers keep playing.

## Build a playable map

Click a file strip to choose a recording, or drop one on it. Click a
pad's heading to select it quietly. Hit the waveform to play the key
through the map, lower for louder. The key is the root confined to the
pad's range, and the velocity stays inside its layer. This includes
other layers and alternate takes. Press S to isolate a pad. Click its
name above the large waveform to choose a piano roll label.

Use Ctrl-click to link individual pads and Shift-click for a contiguous
range. The four buttons above the map work on the linked pads. With just
one selected they lay out **all sixteen**, including muted pads.

| Button | Result |
| --- | --- |
| Pads | Consecutive keys starting at the first selected root, shifted down if needed to fit. |
| Keys | Fill the keyboard halfway between successive roots, keeping velocity and cycle settings. Equal roots share a range. |
| Layers | Divide velocities 1 through 127 on the active pad's keys. Neighboring layers blend at each boundary. |
| Alternates | Share the active keys, velocities and root. Use the first free cycle group, or group 1 if all eight are in use. |

Drag a range in the map to move it with its root. Hold Shift to leave
the root in place. Pull an edge to change a key or velocity boundary.
Alt-drag draws a new rectangle for the active pad. Identical rectangles
occupy separate rows so each take remains selectable. The numbers at
the foot give the actual limits. Scroll to zoom around the pointer,
Shift-scroll or Ctrl-drag to pan, F to fit the unmuted pads. Drag across
the keyboard to audition. Shift-click a key to set the root.

The endpoints are inclusive and can be set in either order. Fade is
measured in keys and Blend in velocity steps, on each side of a boundary.
For two adjacent layers, set the second minimum one above the first
maximum and use equal widths. The squared gains follow complementary
cubic curves centered halfway between the endpoints. Stick to widths
no greater than half each layer's span to keep its opposite fades apart.
The key and velocity weights multiply. Track at 100% moves the recording
one semitone per key. At zero the entire zone has one pitch.

## Strikes and tails

Cycle zero stacks every matching layer. Groups 1 through 8 play one
eligible pad each, in pad order or shuffled without immediate repeats
where possible. Each key remembers its last pad in each group. Missing,
muted and out-of-range recordings do not take a turn. Shuffle and Scatter
repeat the same sequence after a reset.

The members of a Choke group release previous strikes together, even
when several new layers belong to that group. Choke time can shorten a
release already in progress. A stroke caught before its first frame,
including during Delay, stays silent. Zero leaves the group. A note
takes one of 32 voices and one player per audible layer out of 40 total.
When all players are busy, those in release go first, then older and
quieter layers. A short fade on the original output suppresses discontinuities.

Drag across the waveform to trim, Alt-drag to set a loop, or pull a
flag. Hold Shift for fine control without Snap. A selected flag moves
one frame with Left or Right, ten with Shift. R reverses playback.
A estimates the recorded pitch and sets Root and Tune. L matches the
loop end to its start and sets Repeat with no overlap. These edits and
the [sample reader](../../plugins/common/script/sample_region.h) use the
same project-rate frames as [Moraine](moraine.md#the-part-that-plays).

Shot plays through key-up. Gate releases at key-up. Repeat wraps with
an optional overlap, shortening the period by the overlap. Return
alternates direction without doubling either end frame. Release fades
a loop in place. Attack and Delay precede the natural sound. Decay
specifies a 60 dB fall during playback, or zero to keep the recorded decay.

Routing, trim, loop, direction, mapping, attack, decay and delay latch
at the strike. Pair zero goes to the main output. Mirror pairs adds
each routed pad to the main mix as well. Output trims all nine buses.
The strip below Output follows the gain even in silence. Drag horizontally
to ride it. The white marker catches at unity unless you hold Shift.
Leave Mirror pairs off if the receiving mixer sums every pair.

## Editing

Click the drawing to give it the keyboard. H opens the guide and Esc
closes it. Arrows select pads. M mutes, S solos and Ctrl-A links all.
A drag on a control moves linked values relative to their starting
positions. Shift slows the drag. Double-click to restore defaults.
Tab and Shift-Tab visit editable fields. Type a number and press Enter
to set a common value, or Esc to cancel. Use k for thousands. Pitch is in
semitones and keys take MIDI numbers. The waveform and map gestures,
auto tuning and loop matching affect only the active pad.

[Audio and editor checks](../../plugins/stock/response/shoal.py) measure
each layer with a distinct tone. [Processor tests](../../plugins/shoal/tests/routes.cpp)
reassemble the dry mix from the eight pairs and check file replacement,
choking and voice stealing across block sizes.
