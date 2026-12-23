# Scree

[Scree](../../plugins/scree/script/scree.cpp) turns down individual
frequencies. Start with the problem you hear. Select **Removed** and
turn up Depth until you can hear what the detector is picking out.
Narrow the painted area or adjust Threshold if you hear parts to keep.
Return to **Result** and ease back Depth. The
[stock guarantees](stock-plugins.md#what-all-of-them-promise) apply.

## Four detectors

| Mode | Try it on | Listen for |
|---|---|---|
| Tame | A ringing snare, room mode or brittle string section | Contrast asks how far a tone sticks out above both sides of the spectrum. Raise Protect to let attacks and moving tones through. |
| De-ess | A voice, overheads or a breathy instrument | Drag the blue Edge. Lower Excess until noisy consonants come through in Removed. A pitched note in the same range should stay in Result. |
| Make room | Backing parts behind a lead | Send the lead to the sidechain. Select Mid to leave the edges of the backing untouched. With no key a fresh instance passes audio unchanged. |
| Hush | Steady background noise | Play a few seconds of the noise alone. Click Print noise. Lower Floor if the music leaks into Removed. Flat forgets the colour of the print. |

In Hush, **Attack** lets new sounds rise out of the background and
**Release** brings the noise reduction back. In the other modes Attack
applies the cut and Release lets it go. Spread widens the area around a
cut, or around a protected note in Hush. All these controls act inside
the painted contour.

The light line shows input level. The orange line descends from zero
on its own scale. Blue shows the external key or the expected noise
level. Freeze keeps a picture for inspection and printing. The sound
continues to follow the live input.

## Paint a contour

Drag across the spectrum to select an interval. Alt-click for a single
narrow peak. The lower strip sets the percentage of Depth available at
41 points from 20 Hz to 20.48 kHz, a quarter octave apart. The two end
values extend to DC and Nyquist.

| Gesture | Action |
|---|---|
| Drag through the lower strip | Paint across points. Shift holds the height, Ctrl erases and Alt selects an interval. |
| Wheel over a point or the spectrum | Adjust that point or Depth. Hold Shift for fine steps. |
| Z, R or I | Swap the last two contours, restore all weights or invert them. |
| 1 to 4 | Choose a detector. |
| P or L | Freeze or resume, or print the displayed background in Hush. |
| D, X or K | Toggle Removed, Dry or Key. Escape returns to Result and resumes the display. |
| G or T | Type Depth or Threshold. A positive threshold entry is a distance below zero. |

Click a slider to type. Tab and Shift+Tab move between numbers. **k**
enters thousands for Edge and Release. Enter commits, Escape cancels
an entry and double-click resets a slider. Drag up or right to increase.
Hold Shift for fine adjustments.

## What the processor measures

- A tone between transform lines advances by a constant angle on each
  hop. Scree compares successive rotations. For Tame it also checks the
  relative phase of neighbouring lines. The sides of a Hann-windowed
  partial have opposite phase to its centre. Letting the cut follow
  those lines avoids changing its depth as the note moves between bins.
- De-ess needs enough high-frequency energy relative to the voice,
  spread across several lines, with an unpredictable phase advance.
  Pure whistles are better targets for Tame. Bright unpitched instruments
  can trigger De-ess alongside a singer.
- Make room follows the stereo power of the key at each frequency.
  Opposite phases count just as strongly as identical phases. Stereo
  applies one mask to both channels. Mid and Side transform the half-sum
  or half-difference and subtract only that component.
- Hush tracks line power and phase separately. A prompt path protects
  new arrivals. A neighbourhood that still matches the print needs
  stronger evidence before a random peak can open it. The print stores
  41 density offsets in dB and one equivalent white-noise RMS level,
  referred to 20.48 kHz of bandwidth. It uses a rolling power average
  with a time constant of 470 ms. Frozen and live prints both travel with
  the patch. Signals and noise sharing the same time and frequency can
  be hard to separate. Try a modest cut first.

The processor works at project rate. At 48 kHz the four windows have
512, 1024, 2048 or 4096 frames. The size scales in powers of two with
project rate, up to 8192 frames. A hop is one quarter window. Analysis
and synthesis use the same periodic Hann, with a synthesis gain of ⅔.
The window plus one hop of reported latency leaves a hop to distribute
the transform and detection work. Longer windows reveal closer bass
notes and can spread a sharp edit across an attack.

Only the rejected signal makes the transform round trip. With a steady
monitor selection, **Result** plus **Removed** reproduces **Dry** at
every Mix setting. [Response measurements](../../plugins/stock/response/scree.py)
check this sum through the plug-in, including the first and last frames.
[Detector checks](../../plugins/scree/tests/analysis.cpp) cover phase
wraps, single tones, noise and abrupt spectral edges.
