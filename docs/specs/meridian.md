# Meridian

[Meridian](../../plugins/meridian/script/meridian.cpp) compares a mix with
another signal or with an earlier pass. All controls affect measurement
and display only. Finite input passes through unchanged, including during
Reset, with zero latency. The [stock guarantees](stock-plugins.md#what-all-of-them-promise) apply.

## Compare two passes

1. Insert Meridian after the last processor. Play the first mix. Choose
   **1 s** or **5 s** to take a longer average of its spectrum.
2. Press **A** to pin the current spectrum, stereo curves and numbers.
   Reset with **R**, change the mix upstream and play the same passage.
   In Spectrum, the bottom strip shows mix minus pin in dB.
3. **Match** or **M** shifts the purple spectrum and history by the
   difference in integrated loudness, up to 30 dB each way. The strip
   includes that shift. The meters, table and cursor report actual levels.
   Check both views to separate changes in tone from changes in level.

Unpin to return to the sidechain input. Route another track there for a
live comparison. A pin lasts until Unpin or closing the editor. A reset
keeps the pin. Moving a track's fader after Meridian has no effect on
its readings.

**Always** includes every frame the host sends. **Play** starts a fresh
pass when the transport starts and stops measuring when it stops.
**Hold** or **P** pauses all measurements. Resume to include new audio
in the current pass. Click Target or press **G** to enter a loudness in
LUFS, with or without the minus sign. Drag or scroll for increments, hold
Shift for fine adjustment and double-click to restore −14.

## Find the cause

Click inside the editor for keyboard focus. Press **1**, **2** or **3**
to change views. Click a graph to track a frequency or event. Escape
releases it. Left and Right step in semitones or seconds. Shift divides
the step by ten. Scroll over the graph or use Up and Down to change
Range, Average or Time.

- **Spectrum** uses the three analysis windows of [Cirrus](cirrus.md).
  Shift snaps the cursor to a nearby summit. Tilt changes the displayed
  slope about 1 kHz. With no reference the lower strip shows mono loss.
- **Image** puts mid on the vertical axis of the scope and side on the
  horizontal. Orange segments have opposite signs. The curves show
  correlation and balance by frequency. Broad averages power and the
  cross term before computing either ratio. The mono strip always keeps
  full frequency detail. A narrow orange bar can reveal cancellation
  even in a positively correlated mix.
- **History** retains up to five minutes, one point per 100 ms. White
  shows short term, blue momentary, green integrated and orange the peak
  within each interval. Purple is the reference short term or the
  pinned integrated level. A locked cursor follows the selected event
  until it scrolls out of view. Check the correlation strip for a sudden
  change at the same instant.

## Read the meters

Momentary and short term use K-weighted energy in the last 400 ms and
3 s respectively. They use the available frames during warmup. The
integrated value starts with the first complete 400 ms block. It uses
a −70 LUFS gate followed by a gate 10 LU below the surviving mean
energy. Range takes the difference between the 95th and 10th percentiles
of the three-second windows with a 20 LU relative gate. Both distributions
advance by 100 ms. Meridian retains counts and exact energy sums in
0.025 LU intervals. It uses the mean of a cell at a gate or percentile
boundary. These approximations and different window placements can
produce small differences between meters.

**Sample** is the default in every patch. **4x ISP** also inspects the
three points between adjacent samples with a 48-tap windowed sinc and
refines local maxima with a parabola. Only the detector runs at four
times the project rate. Changing detector starts a new pass. Give the
filter 24 more frames to see the end of a transient. **SP** and **TP**
distinguish sample and estimated true peaks in the table.

PLR is the maximum peak minus integrated loudness. Headroom predicts
the peak margin to full scale after one gain change to reach Target.
For example, −18 LUFS and −2 dBFS at a target of −14 predict −2 dB of
headroom. Crest compares peak and unweighted RMS in the latest 400 ms.
DC shows the larger absolute channel mean over the same interval.

For channel powers L and R and mean product C, balance is (R−L)/(R+L),
correlation is C/√(LR) and side power is ½−C/(R+L). Mono loss is the
level change from stereo RMS to the half-sum. A hard-panned signal loses
3.01 dB, identical channels lose nothing and opposite channels cancel.

[Response tests](../../plugins/stock/response/meridian.py) check the
whole pass against offline analysis, including a silent break and a soft
coda. [Processor tests](../../plugins/meridian/tests/measure.cpp) check
the running gates against a sorted reference and separate simultaneous
centred, inverted, one-sided and quadrature tones at six sample rates.
