# Eddy

[Eddy](../../plugins/eddy/script/eddy.cpp) moves two channels around a path you
draw. The horizontal coordinate controls the left sweep and the vertical
coordinate the right. Start with **Two lights** on keys, **Cross zero** on a
sustained chord or **Floating key** with a drum loop on the sidechain.

## Draw the motion

Click the drawing to give it the keyboard. Each lap runs through twelve
knots, one every 30 degrees. Pull a knot or draw a closed stroke in the
empty area. Alt starts a stroke even on top of a knot. Releasing the
mouse joins the two ends and spaces the knots at equal distances around
the result. Escape abandons an unfinished stroke. The left and right
curves between knots are monotone cubics. A flat run stays flat.

The two lanes at the right show the same coordinates in time order.
They separate knots that coincide in the drawing. Drag across a lane to
paint just that side, or hold Ctrl to write both. The two ends of a
lane are the same knot. Swap exchanges the lanes and Reverse plays the
path backwards from knot 1. The six shapes replace both lanes. Every
coordinate is a parameter and travels with a saved patch.

| Gesture | Result |
| --- | --- |
| Shift-drag a knot | Constrain the move to the first axis of travel. |
| Ctrl-drag a knot | Reduce movement to a fifth. |
| Tab, Shift-Tab | Next or previous knot, or control if editing a value. |
| Arrows | Move the selected knot or adjust a value. Shift gives smaller steps. |
| X, R | Swap lanes, reverse time. |
| Drag the degree scale | Move Start. Shift snaps to knots. |
| Alt-drag a lane | Park and scrub the lap. |
| P, I, H | Toggle Park and Free, reverse wet polarity, open or close the guide. |
| Click a control, type, Enter | Set a value. Use k for thousands. Escape cancels. |
| Double-click | Restore the control, knot or lane coordinate to its default. |

**Free** measures laps per second. A note value uses the song position
during playback, including seeks and loop jumps. A bar uses the current
metre. A continuous tempo change preserves phase. Drift bends the spacing
of the knots over a second, slower cycle. Set it to zero for an exact
repeat. Start offsets the lap. Separation moves the right sweep toward
the left as it falls to zero.

**Park** holds at Start. Follow lets the input or a separate key move
the path even when parked. The higher of the two absolute channel levels
drives one envelope with a 5.5 ms attack time constant. Settle is the time
to fall by 20 dB. An envelope of 0.12 moves the position by half of Push,
approaching the full angle on loud signals. An unconnected key is silent.

## What moves

**Chorus** places up to five voices around the path. Travel is the peak
excursion of each reader about its resting delay. Fan spreads those delays
over a fraction of Time. For vibrato use one voice and 100% wet. The
voices average together before blending. Power normalizes the dry and wet
coefficients to a sum of squares of one. Switch it off for a linear blend.

**Flange** moves one reader on each channel by Reach on either side of
Offset. The **Through** switch reserves eight milliseconds in all four
modes and reports that latency to the host. This lets the reader move
ahead of the dry signal. With feedback off, Low cut off, Invert on and
Mix at 50%, equal times cancel. Dragging snaps to zero Offset and half
Mix unless you hold Shift. Sweeps that run short of history stop
at four frames behind the actual input.

**Phase** sends the signal through two first-order all-pass sections per
notch. A pair turns the phase through half a cycle at its tuning frequency.
Spacing distributes these frequencies in octaves around Centre. Each
section rotates its input and its stored state together. Interpolating
between rotations can lose energy but cannot add it.

**Pulse** acts on level. Gain moves between silence and unity and Bipolar
between opposite polarities at full Amount. Pan rotates a stereo pair by
up to 45 degrees in either direction according to the difference between
the two coordinates. Use **Oppose** for the full swing. Pan leaves mono
unchanged. Pulse has no feedback.

Turn rotates the stereo pair on each pass through the return. At 90 degrees
a left impulse returns on the right, then inverted on the left. Damping
acts inside this loop. Feedback is linear up to full scale and bends toward
twice full scale above that. Low cut filters the wet path before Invert
and Mix. Output trims the result.

## Timing and checks

Eddy runs at the project rate. It adds no latency with Through off.
Control points are eight samples apart on one uninterrupted clock.
The [delay reader](../../plugins/eddy/script/paths.h) uses eight-point
Lagrange interpolation. Its delay changes by at most a quarter frame per
frame, so a sudden move cannot reverse the read direction.

[Processor tests](../../plugins/eddy/tests/motion.cpp) check the clock
through metre, tempo and playback changes, the interpolator across the
buffer seam and the energy balance of a moving all-pass pair.
[Response tests](../../plugins/stock/response/eddy.py) measure cancellation,
feedback rotation, sweep timing and editor gestures. See also the
[stock guarantees](stock-plugins.md#what-all-of-them-promise).
