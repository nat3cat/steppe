# Marram

The stock synthesizer: four oscillators, two filters, three envelopes, three LFOs and free routing
between them, in one script, `plugins/legacy/marram/script/marram.cpp`. What every stock plug-in promises
is in [session readers](session-readers.md#what-all-of-them-promise); the parameters are described in
the script.

A script has a fixed list of parameters, so every slot exists and has a type that can be `off`.
The parameters' activity conditions say what a patch uses, and descriptions and the editor show
only that. Marram has no effects of its own: saturation, delay, reverb, EQ and chorus are stock
effects after it in the chain. `plugins/legacy/marram/recipes.json` holds example patches.

The keys `drive.type`, `drive.amount`, `drive.bias` and `drive.mix` belonged to an earlier version
and are never used again.

## A voice

```
 note ── osc1..osc4 ──(each: filter 1, filter 2, both, or direct)──┐
        (unison copies, FM between them, hard sync to osc1)         │
                                                                    ▼
          filter 1 ─┬─ serial: into filter 2 ─┬─ amp (env, velocity, pan) ── voices summed
          filter 2 ─┘  parallel: summed       ┘
```

Voices run at the oversampled rate, are summed and brought down once. Only the way down delays the
sound, so the latency is 0, 1 or 2 samples. Up to sixteen voices play; a stolen one fades over a few
milliseconds. The output is untouched below −1 dBFS and bends toward full scale above.

**Modulation runs on a grid of 16 samples of the voice's own life**, and what it moves glides in
between. Counting from the voice's start, and not from the block's, is what keeps a render
independent of the block size.

**Chance is counted.** Free phases, unison and drift, and noise are seeded by the order of the notes.
Random and drifting LFOs draw from a hash of the cycle's number. The same notes always sound the
same.

## Oscillators

They are computed from the fourth to the first. A higher one modulates a lower one in the same
sample; the other way round it is a sample late.

- *Analog* waves are band-limited at their corners. At C7 what lies between the harmonics is 34 dB
  down at 1x, 55 dB at 2x and 66 dB at 4x (measured).
- *Wavetables* are made when the plug-in starts, from recipes of harmonics; no table comes from
  recorded data. A table is 16 frames, each in 9 copies with fewer and fewer harmonics, so that
  nothing passes 20 kHz. Every frame is as loud as a saw, and a sweep keeps its level.
- *Harmonic ramp* and *digital* begin as the analog saw itself, sample for sample, and cancel
  against it at position 0.
- *FM* moves the phase by the source oscillator's wave before its level. An oscillator turned all the
  way down is silent and still modulates.
- *Noise* is made at the session's rate and held across the oversampled frame, so it sounds the same
  at every oversampling.
- *Unison* copies are scaled by one over the root of their number.
- *Hard sync* needs oscillator 1 running. Its wrap is noted per copy and cleared by whoever reads
  it, also when oscillator 1 stops on that very sample.

## Filters

- *Ladder*: four trapezoidal one-poles with the feedback solved without a delay, the input
  saturated. It oscillates by itself near full resonance. `stock-marram.tests` compares the solve
  with the plain recurrence, to 1e-9 RMS over sweeps of cutoff and drive.
- *State-variable*: low, band, high and notch.
- *Comb*: tuned to the cutoff, with a low-pass in its loop; negative feedback leaves the odd
  harmonics.
- *Formant*: three band-passes on averaged adult vowels. Their Q is held to 6, and key tracking moves
  them with the note.

## Modulation

Three envelopes, each with segments that last exactly their time and that restart from where they
are, so that a retrigger never clicks. Env 2 also moves cutoffs, pitch and FM depth by fixed
amounts, the quick way to a classic patch. Everything else goes through the patch's
[routes](semantic-params-extension.md#the-patch), whose amounts add to the fixed ones and are kept
within the destination's range.

An LFO is each note's own, or one for all voices. A free one counts whole frames from an anchor, so
its phase is the same however the host cuts its blocks:

- following a playing song, the anchor is the song's position. It is taken again when playback
  starts, when sync or the division changes, and when the position jumps. A difference of less than
  1e-9 beats from what was expected is rounding, not a jump;
- a change of tempo alone keeps the phase and goes on from there;
- when playback stops, the LFO runs on by itself.

Choices, switches, unison, glide and the output are not destinations.

The reported tail is the longest release any voice may have, routes included, plus 20 ms.

## Loudness

The factory patches lie between −20 and −11 LUFS on `dsp.test`'s notes, most of them between −18
and −14 (measured). [Coppice](coppice.md)'s and [Pollard](pollard.md)'s factory samples were rendered
from an earlier Marram and [stay as they are](coppice.md#the-sample-and-the-factory-samples) when
its sound changes.
