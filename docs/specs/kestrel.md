# Kestrel

[Kestrel](../../plugins/kestrel/script/kestrel.cpp) applies a stereo ceiling
after input gain. The default detector measures samples at the project rate.
Live and Sample together give zero latency.

## A ceiling with a smooth attack

Every input frame travels with its own gain and ceiling. Divide the driven
signal by that frame's ceiling. Express the peak of this ratio in dB. At a
hard knee the necessary reduction is the positive part of that number.
A soft knee rounds the corner from above, with continuous first and second
derivatives. It never asks for less than the hard knee.

Let the lookahead be *N* frames. Keep the largest request over the last
*N + 1* frames. The working envelope can stay higher during recovery. Pass
it through three moving averages with lengths that sum to *N + 3*. Their
convolution is nonnegative, sums to one and spans exactly *N + 1* frames.

A request made at *t* survives in the maximum from *t* to *t + N*
inclusive. At *t + N* **every term** in the smoothed reduction is at least
the request at *t*. That is when frame *t* leaves the delay. This holds for
an irregular train of transients and the very first frame of a render.
The [processor test](../../plugins/kestrel/tests/processor.cpp) checks the
bound before the final roundoff clamp.

The [peak windows](../../plugins/common/script/crest.h) and
[averages](../../plugins/common/script/window_mean.h) do bounded work per
sample. Each average collects its next complete sum as it walks the ring.
It never pauses to add the whole buffer or accumulates error indefinitely.

## Release and stereo image

Release sets the exponential return in dB. Weight looks at mean square
energy over 32 ms before the peak hold. It scales that power by up to five
and applies the same knee. The result can sustain reduction up to the
largest request in that window. A sustained low note can keep an almost
constant gain through a half cycle. A single high sample contributes only
one frame of energy.

Two envelopes travel through identical smoothing. One contains the peaks
alone. The other includes recovery. Their ratio sets the balance between
Impact and Return for stereo linking. Linking moves the lighter reduction
towards the heavier one. It can never release either channel too soon.

## Optional intersample detection

**4x ISP** estimates peaks between samples. The audio stays at project rate.
The [detector](../../plugins/kestrel/script/reconstruction.h) evaluates
three intermediate phases with 16, 48 and 96 taps. All three Kaiser-windowed
sinc interpolators have unity DC gain. A parabola through neighbouring
magnitudes refines each local maximum. Disagreement between reconstructions
and energy near Nyquist increase the margin at that peak. A separate
48-tap interpolator measures the listening output.

The detector needs 48 frames to see the centre of its longest kernel.
Allow another 48 on each side of the peak in the hold window, and add 48
to the length of the gain ramp. The additional latency is 144 frames,
including with Live selected. Changing detector or lookahead restarts
processing. No factory sound selects 4x ISP.

The sample ceiling in Limit mode is a bound. Intersample peaks are
estimates. A different converter, resampler or lossy encoder can give a
different peak. Leave headroom for the delivery format.

## Monitoring

Equal gain undoes the input gain. Removed subtracts that result from the
latency-aligned dry signal. Adding these two auditions restores the input,
checked by the [response test](../../plugins/stock/response/kestrel.py).
Audition changes crossfade over four milliseconds. Only the settled Limit
output has a ceiling. The numeric peak and 400 ms K-weighted loudness
follow the audition. The drawing always compares the driven signal with
the limited one. Its dashed lines mark the selected ceiling.

Freeze holds a private copy of the waveform and both reduction histories.
Audio and metering continue. Moving the pointer over the graph reads the
time and reductions in that column. Each column shows the extrema of every
frame it spans, including the shorter transients at the widest time scale.
