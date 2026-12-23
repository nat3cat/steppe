# Ibis

[Ibis](../../plugins/ibis/script/ibis.cpp) gates, expands, ducks or
shapes a stereo pair from one key. A captured example can favour one
sound over another even if it is much quieter. Both profiles start empty.

## Learning the key

Drag across the coloured history to teach **Keep**. A click takes a short
window around a nearby attack. Select **Reject** or Alt-drag to teach a
competing sound. Ctrl-drag mixes a second example into the selected
profile. The editor averages their relative powers, with equal weight for
each example's strongest band. Draw across the bars to adjust individual
bands. Delete clears the selected profile. **P** freezes the view.

The coloured history takes a snapshot every 1/256 second. A drag keeps
its own snapshot even during playback. A captured example contains only
twelve relative band levels, normalized to a maximum of 0 dB, with a
floor at −60 dB. Each level is an ordinary saved parameter. No audio
travels with a preset.

The grey area shows the filtered key peak. The white line includes
matching and anticipation. Drag the gold line to set the opening threshold
and the dashed one to put the closing point below it. The bottom strip
shows the applied gain and marks new attacks. **K** auditions the
filtered key, **E** solos the difference and **D** plays aligned dry.
**Esc** cancels numeric entry or returns to Result. A missing external
send gives silence in Key and unity in Result.

## Separating two examples

The [analysis bank](../../plugins/ibis/script/ear.h) reads the key before
the cuts. Two 12 dB per octave cuts act on the level path alone. Changing
them preserves the meaning of stored examples. The twelve bandpasses
have Q 1.6. Their centres rise in nine-semitone steps from 48 Hz, limited
to 46% of the sample rate. Integrate the mean square of left and right
through two exponential stages of 4.2 and 3.36 ms. Opposite polarity
cannot hide a note.

Every eight samples compare the current powers with those 13 ms before
the candidate onset. Subtract 90% of that background in each band,
retaining at least 5% of the current power. This discounts sound already
ringing through the onset without erasing a steady tone.

Work with vectors of band amplitudes. Weight the squared distance in each
band by 0.05 plus its relative amplitude in Keep. Without Keep, all bands
count equally. Normalize the weighted vectors to unit length. Let *y*
and *n* be the cosines with Keep and Reject, and *c* the cosine between
the profiles.

- Keep alone deducts `190 × (1 − y)` dB from the key level at full
  Selectivity.
- With both profiles, remove the part of Keep that can be explained
  by Reject. For `k = min(0.98, c)` the support for Keep is
  `(y − k n) / (1 − k c)`. This projection has unit response for
  Keep and stays conditioned when the examples almost coincide.
  Limit support to 0.01 through 1 and deduct another
  `−50 log10(support)` dB.
- Reject alone starts attenuating when *n* passes 0.6, reaching
  144 dB for an exact match.

Cap the deduction at 144 dB and multiply by Selectivity. The white
curve is a decision level. It cannot separate overlapping instruments
once the gate opens.

## Timing

Lookahead delays the main signal and key monitor by the same number of
frames. Allow two thirds of this time, rounded to the nearest frame, for
recognition. Compare both the first third of that interval and its end.
A poor early match can increase the final deduction, with full weight
at 36 ms Lookahead. The 2 ms peak detector retains its original sample
timing through recognition. Hold the strongest resulting decision across
the remaining anticipation interval. A hit can then open the gate in
advance. Live adds no delay and has no future information.

The [envelope](../../plugins/ibis/script/wing.h) starts motion on the
crossing sample. The opening phase rises by one over the attack length
and falls by one over the release length, with a smooth cubic from zero
to one. Reversing midway preserves the phase. Gate and Duck interpolate
between unity and the floor in opposite directions. Expand holds unity
above Threshold and adds `Ratio − 1` dB of loss per dB below it up to
Range. Its time constants apply to the change in dB.

Shape moves from Strike to Body over Length. It also recognizes a new
rise above the preceding 23 ms envelope during sustain. A second such
rise must wait at least Hold and 12 ms. The same opening phase blends
the contour into the unprocessed signal. Shape returns to unity in gaps.

The [response test](../../plugins/stock/response/ibis.py) teaches the
editor from two tones, swaps their relative levels, and checks the saved
settings on the new pair. It also checks timing at the first frame of
a render and the exact frame a gate leaves Hold.
