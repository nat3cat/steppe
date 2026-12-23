# Rill

[Rill](../../plugins/rill/script/rill.cpp) trims, aligns and places a pair
of channels. It also compares a track with an external reference. A fresh
instance passes each finite sample through unchanged with zero latency.
The [stock guarantees](stock-plugins.md#what-all-of-them-promise) apply.

## Line up a pair

Put the earlier microphone on either side. Play a distinct attack and
press **P** or click Hold. The display retains an isolated hit through
silence. Each new sound after a long gap starts a fresh view. A display
marked Last remains live for the next sound.

In **A / B** the drawing shows the two inputs with polarity and timing
edits. The lower strip suggests a signed Skew in samples or milliseconds.
Positive delays B, negative delays A. The number beside it estimates
correlation at that lag, including the current polarity switches.
**Match pair** or **A** applies the suggested time and, if needed,
reverses B relative to A. The measurement never edits the sound on its own.
Listen in mono before and after. The difference in arrival between the
sides of a stereo recording can be part of its image.

To align two tracks, route the reference to the sidechain of the track
being moved. Enable **Precision**, then select **Key / Mix**. The upper
line shows the reference in mono. The lower one shows the input pair
after trims, inversion and Skew, summed to mono. With Decode on it shows
the mid input. Width, Balance and the listening switches do not bias the
measurement. **Match track** changes Offset and can invert both inputs.
Negative Offset advances the track through host latency compensation.

A match requires one clear arrival within 2048 frames on either side of
zero. Repeating tones, unrelated channels and a close reflection can give
several plausible positions. If Rill declines a match, try another attack
or move a wave by hand. An estimated lag says nothing about how well the
phase will agree at every frequency.

| Gesture | Action |
|---|---|
| Drag either waveform | Change its timing relative to the other |
| Shift during a drag | Fine movement |
| Ctrl during a waveform drag | Snap to whole frames |
| Wheel over the waves, Z or Shift+Z | Zoom around the common event |
| P or double-click a wave | Hold or resume the display |
| T, Left or Right | Type a time or nudge one frame in the current view |
| Shift+Left or Shift+Right | Nudge 0.01 frame |
| Drag a time value with Alt | Move eight frames per pixel |
| Drag across the fan or up | Change Balance or Width |
| Hold Alt or Ctrl during a fan drag | Lock Width or Balance respectively |
| M, S or Escape | Listen to mono, side or stereo |
| G or a digit | Type output gain |

Click a value to type, use Tab or Shift+Tab to move between fields and
Enter to commit. Escape cancels an unfinished entry. Double-click a
control to reset it. The time fields accept up to three decimal places in
the unit shown. Patches store frame counts, which keep sample alignment
at a new rate and change the corresponding time in milliseconds.

## Signal path

A and B have separate trims and polarity switches. Decode reads A as mid
and B as side and sends A+B left and A−B right. Swap exchanges those
outputs. The **M / S** monitor reverses the convention exactly, emitting
half the sum and half the difference. It can feed another processor with
independent left and right settings. Insert a second Rill with Decode on
to get back to stereo.

Mono bass puts a two-pole Butterworth high-pass on the side signal.
Width then scales the side from zero to twice its original level. Both
operations leave the mono sum alone. Balance attenuates the opposite
channel. Gain acts on both. The correlation meter averages the two powers
and cross-product with a 180 ms time constant here. Listen can send either
speaker, half the sum or half the difference to both outputs. Mute fades
down without clearing the drawing. The output meters follow Listen and
Mute, hold for 380 ms and fall at 24 dB per second. A mono port feeds
both inputs and receives the first output.

## Timing and measurement

The [delay paths](../../plugins/rill/script/path.h) use an exact ring read
at whole frames. At fractional times Live uses as many samples as fit on
both sides, up to a 32-tap Blackman-windowed sinc. Fewer than 16 taps use
Lagrange interpolation. A shift under one frame uses linear interpolation,
which loses treble. Precision reserves 2064 frames for the host, leaving
the full kernel even at maximum advance. Skew and Offset each reach
±2048 frames. Moving a read point hands over between two fixed delays
over 5 ms. Further moves during that fade take effect when it ends.

The audio path keeps three 8192-frame histories. The [editor](../../plugins/rill/script/survey.h)
packs two signals into a complex transform and recovers their cross
spectrum from mirrored bins. It takes the full-band correlation and a
partially whitened one in the same return transform. The latter reduces
the influence of a strong fundamental. Its largest absolute peak must
stand above competing peaks and agree in sign with the full-band result.
The slope and curvature of the continuous correlation near that peak give
a fractional correction. The [checks](../../plugins/stock/response/rill.py)
play known offsets through the editor, including a reversed microphone
and a separate key file, and measure both gain and phase after correction.
