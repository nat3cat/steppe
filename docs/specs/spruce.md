# Spruce

The stock concert grand: 88 keys in one script, `plugins/legacy/spruce/script/spruce.cpp`, with no samples
and no impulse responses. What every stock plug-in promises is in
[session readers](session-readers.md#what-all-of-them-promise). It is built as [Larch](larch.md) is, a
bank of decaying partials with two decays; this file says where it differs.

The curves were fitted to the Salamander Grand Piano V3, a modern grand recorded by Alexander Holm (CC
BY 3.0, [credited in THIRD_PARTY.md](../../THIRD_PARTY.md#recordings-the-instruments-were-fitted-to)):
a key every minor third, sixteen strengths of strike, a spaced pair close to the strings. Only equations and compact tables are in the script
([fitting](legacy-fitting.md)). *Hammer* and *Duplex* at 50 % and the others at 100 % are the measured
piano.

## A voice

- **A strike has a strength**, placed between the sixteen measured layers. The level comes from a
  table per key and layer, which *Dynamics* scales. The brightness comes from the felt: above a
  corner that rises with the strike, partials fall away. At *Dynamics* 0 % every strike is as loud
  and still as bright as it was struck.
- **The spectrum** is the hardest layer's at the measured keys on either side. The felt's roll-off is
  counted from there.
- **Strings**: the lowest four partials sound once per string, a cent or two apart. The next few are a
  pair, the rest a single phasor that meets both decays after 0.4 s.
- **Decay** is a grid over key and frequency, fitted to the recording's partials and then corrected
  against renders of the whole engine.
- **Tuning** is a smooth measured stretch and each key's own scatter, both adjustable. The recording's
  mistuned C8 is left out.
- **A spaced pair** hears bass alike and treble unlike. So one group of partials reaches the right
  microphone in phase and the other turned, and more of the bass is in the first. In the top
  octaves the right microphone hears the sound up to 1 ms earlier.
- **Dampers** let the fast share fall quickly and leave a residue that fades later. From F6 up there
  are none.
- **The action** is a thump at the strike and a thud at the release, through the body.

The limit under which a partial is dropped is set at the strike, so it does not depend on the block
size. A stolen voice plays its last 3 ms backwards under a fade.

## The stage

- *Duplex*: sixteen resonances of the undamped top strings, set going by every strike.
- *Sympathetic*: twelve open bass strings, open while two or more keys ring undamped.
- *Lid*: closing it darkens the direct sound and its early reflections and narrows the pair.
- *Studio*, *hall* and *close* are early reflections and an eight-line network, *dry* is neither.
  The recording already holds its own room, so the engine was fitted dry.

There is no latency.

## Fit

Rendered at the measured keys and measured by the same script as the recording: pitch within 1.4
cents RMS, level across velocity within 0.4 dB, the attack's spectrum within 2.6 dB dry, the
envelope from 0.25 to 5 s within 4 dB, the level between the channels within 4 dB. The seventh octave
is the weakest: it has one to three partials to measure, and a noise floor after a second.

`plugin.spruce.response` holds the character: the range between soft and hard in level and
brightness, lid, hammer, stretch, beating, dampers, and rooms in the right order.
