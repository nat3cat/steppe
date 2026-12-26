# Cornice

[Cornice](../../plugins/cornice/script/cornice.cpp) rounds the tops of
waveforms at the end of a mix. Drive feeds the bend. Ceiling sets the
maximum sample level. Shoulder sets how far below it the bend starts.
A narrow shoulder leaves more of a drum hit on the straight line. A
wider one starts rounding sooner. The
[stock guarantees](stock-plugins.md#what-all-of-them-promise) apply.

## Read the peaks

The left side draws output level against input level. The dots continue
the straight line past the joint. Drag the line for Drive, the violet
joint for Shoulder or the blue horizon for Ceiling.

The right side shows about half a second of audio. Each column holds the
highest absolute sample across both channels in about 2.5 ms. Amber is
the input after Drive, blue is the output and the band between them is
what came off the peak. The two traces line up after the processing delay.
The numbers compare maxima over the visible span. Point at a column to
read just that interval. Hold and drag to inspect a frozen picture while
the sound continues. The three host meters report the last complete
interval. All these levels are sample peaks.

Drag or scroll a control. Hold Shift for fine moves. Double-click to
reset. Click a value or use **D**, **C** or **S** to focus it, then type
a number. Enter accepts and Escape cancels. Tab and Shift-Tab move the
focus. The arrows nudge, Page Up and Page Down take larger steps and
Home restores the default.

## The shoulder

For positive driven input `x`, let `C` be the ceiling in linear units,
`J` the joint, and `h = C - J`. Up to `J`, the
[curve](../../plugins/cornice/script/shoulder.h) returns `x` exactly.
Above it, a right triangle has legs `x - J` and `h`. The horizontal
projection of its unit hypotenuse gives the fraction of headroom used.

```text
z = (x - J) / h
y = J + h z / sqrt(1 + z²)
```

The slope starts at one with zero curvature and falls towards zero
without changing sign. The negative half is an odd reflection.
Steady levels follow this curve. No attack, release or gain envelope
links one crest to the next.

Evaluating the curve only at the sample points folds high harmonics
back into the mix. Where a chord crosses the bend, Cornice takes the
mean on part of each adjacent chord. The integral above the joint
uses the length of the hypotenuse. Taking the difference of its
squares over the sum of its lengths keeps nearly equal inputs stable.
The correction for a straight chord fades out as more area goes into
the bend. A symmetric tenth difference softens the very highest
frequencies in that same region. On an untouched stretch, unity Drive
preserves every sample, including treble, after the reported delay.

## Between samples

A sequence of equal positive pairs alternating with equal negative
pairs describes a sine at a quarter of the sample rate. Its crests
reach `sqrt(2)` times the sample magnitude. Both samples can sit below
the joint while the crest exceeds the ceiling.

The [detector](../../plugins/cornice/script/ridge.h) and audio run at
the project rate. Windowed derivatives of sinc estimate the slope and
curvature at each sample. The nearest 31 samples on either side have
individual weights. Farther out, sinc changes sign at each sample
while the size of its lobes changes slowly. Overlapping triangular
windows sum alternating samples out to 175 places in each direction.
They preserve the sign of the distant contribution. At a phase reversal
hundreds of small contributions can reinforce the same crest.

A quintic matches the values, slopes and curvatures at both ends of
an interval. Two shorter windows estimate how much the slopes change
when the outer lobes contribute less. The largest estimate in each
direction and a margin for fast changes give an allowance that falls
to zero at the samples. The margin accounts for both isolated bursts
and sustained treble. The control points rule out small peaks. Near
the ceiling a bounded Newton search on the derivative locates a
possible crest. There is no higher-rate audio stream.

The fractional position steers a four-sample quadratic correction.
For a large, steep crest, the samples reinforcing it share the work.
The more the estimates disagree, the wider this correction can reach,
up to 22 samples. Changes update the surrounding derivatives.

Rolling off the highest frequencies can make a crest taller, even
exactly at a sample. Thirteen samples later Cornice checks the edited
interval with a second model. A short Blackman window centred on the
interval and a sinc with its cutoff at 94% of Nyquist give a new height,
slope and curvature at each end. The search includes both endpoints.
Any exposed peak gets another local correction before a final check
with the full bandwidth. Both reconstructions stay in the detector.
Only the corrections enter the signal path. Each channel keeps its
own history. A hit on one side leaves the other alone. Identical and
opposite channels retain their symmetry.

The delay is 200 samples at every rate. Up to five more samples can
follow the last input. Crest corrections taper to zero at a zero
crossing. A smooth projection keeps each change within the remaining
headroom. Lowering Ceiling also maps samples already in flight into
the new range.

**The reconstructed peak is an estimate.** At the initial settings,
the [processor check](../../plugins/cornice/test/processor.cpp) allows
0.03 dB above the ceiling on impulses, a sweep, tones, attacks, driven
noise, bursts and abrupt phase reversals at Nyquist. It reconstructs
the output independently with three normalised sinc kernels. A 32-tap
Kaiser (β = 8.6) checks four phases per sample at 94% of Nyquist.
Two full-band kernels check 16 phases. On samples alternating at 60%
of the ceiling and changing phase every 1021 samples, the 256-tap
Blackman reads about 1.97 dB below the ceiling and the 512-tap Kaiser
(β = 10) about 0.39 dB below.
Longer kernels can pick up contributions beyond the detector's reach.
On that same reversal a 1024-tap Kaiser with the same β and phase
count reads about 1.56 dB **above** the ceiling. Leave headroom and
check the delivered signal after sample-rate conversion or encoding.
