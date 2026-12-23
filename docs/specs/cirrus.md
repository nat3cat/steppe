# Cirrus

[Cirrus](../../plugins/cirrus/script/cirrus.cpp) is a zero-latency equalizer.
Each of the sixteen slots retains its identity when the nodes cross. Slot order
is signal order. Tab walks in pitch order without moving automation lanes.
Selecting more than one node moves pitches by a common ratio and levels by a
common dB offset, up to each control's limit. Selection, zoom, trace hold and
display slope belong to the view. Bypass, solo and the choice of signal to
analyze are parameters.

## What a node means

The node specifies static gain before Amount. The end of a dynamic node's
handle specifies the static gain plus Range. The line through the graph shows
the actual response, including Amount and the measured movement of each
detector. Amount leaves cuts, notches, band passes and all passes alone. Each
gain stage is limited to ±36 dB. The gain controls following the filters stay
out of the graph.

Each stereo choice defines a projection. A band on Mid acts on half the sum and
adds the change back to both channels. Side takes half the difference and adds
the change with opposite signs. Left and Right touch only their own channel.
For a chain mixing the two bases, filter order matters. The graph propagates
two orthogonal input vectors through the complex transfer matrices in order.
Each curve measures total output power for one of these inputs. Two filters in
different bases cannot in general be drawn by adding their responses in dB.

The filters use trapezoidal integrators. A bell at `f` and width `Q` reaches
half its dB gain on the low side at
`f / (hypot(1, 0.5 / Q) + 0.5 / Q)`. In squared tangent frequency, the
difference between numerator power and peak power times denominator power has
a double zero at the centre. Constrain DC to unity and Nyquist to the analogue
bell's value there. These conditions and the half-gain point determine the
coefficients. Reversing the gain exchanges numerator and denominator up to a
common factor. This keeps reciprocal bells inverse even near the high end.
Centre and corner frequencies stop at 45% of the project rate.

A cut at resonance 1 is Butterworth. The first-order section, when present,
precedes the pole pairs. Resonance affects only the least damped pair. A
6 dB/octave cut has no such pair. Shape, slope and channel changes fade out
the old filter before clearing its state. A fully bypassed filter retains no
charge to release when switched back in.

## Detection and monitoring

Each detector hears the unprocessed input or its external key through the
band's channel projection. A missing external feed is silent. The cutoff side
of a cut and the affected side of a shelf are isolated with a second-order
filter. Other detectors listen through a band pass. A stereo detector takes
the mean of the two powers so opposite polarities do not cancel. Threshold
is calibrated to the peak of a steady sinusoid. Level integration grows
longer toward the bass. A smooth knee starts at threshold and reaches full
signed range 12 dB above it. Attack and release govern the approach to more
or less movement. The eight-frame control interval continues across host
block boundaries.

Match compares input and filtered powers over about 1.25 seconds and moves
toward their ratio within ±12 dB. Manual output trim follows. Delta subtracts
the unfiltered input before both trims. Solo auditions a detector. The global
bypass always returns the input, including when a solo is stored.

## Spectrum

The [analyzer](../../plugins/common/script/spectrum.h) records three stereo
histories with cascaded half-band filters. Only the analysis branch decimates.
At 48 kHz the three Hann windows span about 85, 341 and 1365 ms. The bass
spacing is 0.73 Hz. At higher rates the tap points move to keep comparable
window lengths. All transforms run in the editor. Packing the two channels
as real and imaginary parts and adding mirrored powers preserves out-of-phase
energy. A stationary sine of peak one on both channels reads 0 dBFS, within
the interpolation error. The growing smoothing bandwidth gathers more bins
in the treble. A broadband noise reading is therefore a band level.

The trace blends overlapping windows in power and averages the bass more
slowly. Its optional display tilt pivots at 1 kHz. The cursor reads the
untilted signal. Peak placement uses local maxima within about two semitones
of the pointer, weighted for distance, with a parabolic fit in log frequency.
Holding the trace also holds the positions used for peak placement.

[Processor checks](../../plugins/cirrus/tests/response.cpp) compare the complex
response with rendered impulses and locate a low note in opposite polarity
across project rates. [Plug-in checks](../../plugins/stock/response/cirrus.py)
exercise the sidechain, monitor priority, slopes and editor gestures.
