# Undertow

Undertow is a compressor for individual tracks, groups and masters. It
starts at the project rate with no added latency. **Kit • Keep the crack**
lets the leading edge through. **Kit • Parallel crush** catches it and
blends the compressed body back in. **Key • Kick makes room** expects an
external send.

## Listening and editing

The transfer plot shows the steady, fully wet curve. Drag its gold point
to set Threshold and drag the orange point vertically to set Ratio. The
faint line continues toward the ratio handle when Range caps the curve.
Scroll to soften the knee. Ctrl-scroll changes Range. The small moving
point pairs the current key level with the actual reduction. During an
attack or release it can leave the curve.

In the lower history the blue area shows input peaks and the white line
shows what drives the compressor. Set Threshold by clicking or dragging
here. The upper history shows gain reduction in orange. Drag there to
limit reduction. The dashed guide marks this limit when in view. Click
the dB selector to choose 3, 6, 12 or 36 dB of travel for the plot and
the two reduction meters.

Pause or press **P** to inspect a passage while listening. Scroll on the
history to show two, four or eight seconds. Point at a moment to read the
three levels in legend order. Each column retains the highest input,
detector level and reduction in its interval. The input follows the audio
delay so a lookahead can show gain changing *before* a hit.

- **K** listens to the filtered key. Move its two orange points horizontally
  to change the passband. Drag the gold point up for more treble, down for
  more bass. Fully opening either end removes that cut. With External and
  no send the key is silent.
- **D** plays what compression removed. Add this to the result before
  matching and output trim to reconstruct the delayed input.
- **B** bypasses at the same delay. **Esc** returns to Result or cancels
  an unfinished edit. **M** switches power matching.
- Click any numeric control to type, or press **T** for Threshold. Type
  `1.8k` for 1,800 Hz. Tab and Shift-Tab commit and move. Enter commits
  and closes. Up and Down nudge. Hold Shift for fine changes when
  nudging, dragging or scrolling. Double-click a control to reset it.

## Gain and time

[The gain computer](../../plugins/undertow/script/dynamics.h) reads peak
power over 2.5 ms at the left end of RMS and the output of two cascaded
7.5 ms power integrators at the right. In between it blends those
energies. A steady 1 kHz sine reads its peak at one end and 3.01 dB
below peak at the other.

The straight part of the reduction curve rises by `1 − 1 / Ratio` dB
per dB over Threshold. Integrating the smooth transition `3u² − 2u³`
gives a knee with continuous first and second derivatives. Subtracting
a shifted copy eases the slope back to unity as reduction reaches
Range. Even overlapping bends give monotone output.

Attack and Release give the time to cover about 63% of a step in dB.
Hold counts from the last increase. Memory charges a slower envelope
over 180 ms. The share of the current reduction it can support stretches
recovery, up to four times the base time. With Memory at zero a held
note and a brief hit recover identically from the same reduction.

Lookahead delays the main audio and key monitor by a whole number of
samples and reports this to the host. The detector retains the highest
request through the arrival of the corresponding audio. Attack still
sets how far the gain can travel in that time. A hit may exceed the
steady curve. The [sliding maximum](../../plugins/common/script/crest.h)
works in bounded time per sample, building one suffix of a complete
block while filling the next.

## Image and level

Stereo uses individual left and right detectors. Mid + Side uses half
the sum and half the difference. Each domain keeps its own history.
Link pulls the lighter of a pair of reductions toward the stronger in
dB. At 100% both channels move together. Mid or Side alone leaves the
other component unchanged. For a mono source Side is silent.

Mix blends linearly against the aligned dry signal. Match compares
input and blended power over 1.25 seconds and restores up to 12 dB
before Output. Allow headroom when matching a slow attack. A sharp
transient can pass at full level while makeup is still raised.

[Processor tests](../../plugins/undertow/tests/processor.cpp) check the
timing, filters, curves, sliding windows and stereo relationships.
[Response tests](../../plugins/stock/response/undertow.py) also drive
the editor, isolate the key, check individual impulses at five rates
and null the removed signal against the mix.
