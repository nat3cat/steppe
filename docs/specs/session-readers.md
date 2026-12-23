# Session readers

The 23 plug-ins in [plugins/legacy](../../plugins/legacy/Products.cmake)
keep the sound, factory assets, state tags and parameter keys of saved sessions.
Each builds as an independent CLAP with its own settings and sample search
history. An old instance can still be opened, edited and rendered. These
modules stay out of the stock browser and the optional install for other
hosts. [Packages](distribution.md) describes their private location.

An application scan keeps the readers in the internal catalogue for exact
ID lookup. The host derives this status from the module's resolved location,
including when a bridge or the scan cache supplies the descriptors. When
a build or an installation still contains an older copy of a reader in
the public folder, a scan of both skips that copy before opening any
modules. Copies outside the bundled folders keep their usual path priority.
Name lookup, suggestions and plug-in lists omit the private readers.
A shadowed copy of the same
ID cannot lead a browser selection to a hidden reader. An explicit scan of
the readers alone can still inspect them. The engine's
`test_plugin_describe` checks lookup and both listing paths.

This specification describes the sixteen effects. The seven instruments
have a spec each, [Marram](marram.md),
[Coppice](coppice.md), [Pollard](pollard.md), [Drumlin](drumlin.md),
[Rowan](rowan.md), [Larch](larch.md) and [Spruce](spruce.md).

| Effect | For | Latency |
|---|---|---|
| [Gain](#gain) | a level | none |
| [Hickory](#hickory-utility) | routing, width, polarity, delay | none |
| [Yarrow](#yarrow-equalizer) | eight-band equalizer with dynamic bands | none |
| [Sundew](#sundew-compressor) | six kinds of compression | the lookahead |
| [Sorrel](#sorrel-gate) | gate and expander | the lookahead |
| [Gorse](#gorse-transients) | onsets and tails | 1 ms and the clip's oversampler |
| [Treeline](#treeline-limiter) | true-peak limiter with loudness meters | 4.5 ms |
| [Teasel](#teasel-saturation) | twelve kinds of distortion | the oversampler |
| [Umber](#umber-tape) | tape machine | 8 ms, or 9 samples |
| [Hornbeam](#hornbeam-amp-and-cabinet) | guitar amplifier, cabinet and microphone | the oversampler |
| [Withy](#withy-chorus) | chorus, ensemble, vibrato | none |
| [Pollia](#pollia-phaser) | phaser with a barber pole | none |
| [Bracken](#bracken-delay) | echoes | none |
| [Ghyll](#ghyll-reverb) | a room built from its walls | none |
| [Lichen](#lichen-analyzer) | loudness, peaks, spectrum, stereo, key | none |
| [Sedge](#sedge-tuner) | tuner | none |

A parameter's range, unit and meaning are in the script, and every host and agent reads them
from the plug-in. How to change a script or add one is in the
[plug-ins README](../../plugins/README.md).

## What all of them promise

**Names are permanent.** The CLAP id is `com.suppleaudio.<folder>` and the display name is the
folder's, capitalized. Both, and every parameter key, are in saved projects. The plug-ins are
named after plants and landscape; Gain is named for what it does. An option's key starts with a
letter (`db12`, `ms5`, `x4`), while its label may start with a number.

**The host's block size changes nothing.** Output is the same bit for bit in blocks of 1 to 4096
frames, automation included. Whatever moves on a grid counts frames, never blocks.
`plugin.<name>.blocks` plays 400 parameter jumps both ways.

**A render depends only on the settings.** After `reset()`, and after a second activation at any
rate, an instance plays what a new one would, meters included and a held pedal or bent wheel
forgotten. The [runtime](dsp-scripts.md#running-as-a-plug-in) sees to that, so a script clears nothing by hand.
Only a display that scrolls goes on over an activation. What a script must do is start its own glides at their targets, since the first `update()`
comes before the host's settings. `plugin.<name>.reset` compares with a new instance, and
`reset-stepped` does it again with every switch and choice moved, so that a plug-in whose defaults
pass the input through shows its state as well. Randomness comes from fixed seeds.

**Any saved bytes are safe to load.** A damaged state is refused whole, or accepted and then saves
and loads the same again. `plugin.<name>.state` damages each state 600 ways.

**Bad samples do not stay.** Every effect but Gain replaces a NaN or infinite sample with 0 before
it reaches a filter, a detector or a delay line. `stock-nonfinite.tests` holds the ones with the
longest memory (Bracken, Ghyll, Pollia, Umber, Withy) to the same output as with zeros there.

**Changes do not click.** Levels glide in dB with a 20 ms time constant. Switches crossfade, from
what is heard at that moment if another fade is still running. A filter that a switch may bring
in runs all the time, or from just before it is needed, so that it never starts cold.

**What is off is exactly off.** A stage at rest leaves the sample alone; where an effect's defaults
do nothing, the output is the input's bits, delayed by the latency.

**Latency is exact and never moves while playing.** The settings that change it (lookahead,
oversampling, phase) ask for a restart. The dry signal is delayed to match.

**Readings are parameters.** Meters are read-only parameters, so the editor, a host's generic view
and an agent (`fx.meters`) see the same numbers.

**The editor draws the same model.** A curve on screen comes from the functions the audio uses,
or from values the audio code sends. Editor and audio code run in separate instances and share
only parameters and `Shared` members.

Sample rates from 22,050 to 384,000 Hz work; internal corners stop at 0.45 of the rate. Effects
take mono and stereo. `plugins/stock/response/<name>.py` measures each plug-in as built, and holds
the numbers given below as checked. A number given as measured was measured once, when the design
was chosen.

### The look

Warm and earthy, unlike the host's graphite: walnut panels lit from above, a soil-dark graph,
parchment text, clay and sage accents, names in Fraunces, labels in Inter, numbers in Plex Mono.
Two palettes hold the colours, `palette_earth.h` and `palette_moss.h` in `plugins/common/script/`,
beside the dials, panels and header meter the editors share. Dials drag vertically, finer with
Shift, turn with the wheel and return to their default on a double click.

## Level and routing

### Gain

One parameter, −32 to +32 dB, for a place in a chain that no fader reaches. The glide is the
framework's `.smoothed(20)`, as for every stock level: it runs in dB, so the ear hears an even
move, and a jump across the whole range steps a 50 Hz sine by less than 0.005 a sample (checked).
A fader can follow automation without a glide, because the engine's automation is a continuous
curve; a plug-in gets separate values and has to join them.

### Hickory: utility

Polarity, then routing, DC block, delay, width and bass mono, balance, gain and mute. Polarity
comes first so that `mono` with one side flipped sums the flipped pair. Swapping sides is one of
the routing options, which leaves no two ways to say the same thing.

- Bass mono takes the lows out of the side with a Linkwitz-Riley high-pass and never touches the
  mid, so the mono sum stays exact without latency.
- The delay is a whole number of samples, an exact copy. It is not reported as latency: moving a
  track against another is what it is for.
- The image, correlation and width by frequency in the editor are of the output.

## Equalizer

### Yarrow: equalizer

Eight bands: bells, shelves, cuts, notches and tilts, each on both channels, the mid, the side or
one channel, each fixed or dynamic.

**Filters match the analog curve up to Nyquist** without oversampling or latency. The poles are
where the analog prototype's are; the zeros are fitted to its magnitude at zero, at the band's
frequency and by least squares above it. A cut is the opposite boost inverted, so boosts and cuts
mirror each other. Bells with Q 0.3 to 4 lie within 0.35 dB of the prototype through 20 kHz at
±12 dB (measured); wide bells above 5 kHz are the worst.

**Bands move on a grid of 16 samples** counted across blocks: frequency and Q in octaves, gain in
dB. A band is designed again only while something moves. A new type, slope or channel fades the
band out, changes it and fades it in.

**A dynamic band follows its own region** at its input, through a filter of its shape. Above the
threshold it moves toward its gain, never past it; below, it rests at 0 dB. Auto gain is a static
estimate from the curve, weighted toward the middle; it does not follow the music.

The analyzer runs in the editor. The audio code keeps only a ring of the newest 32,768 samples.

## Dynamics

### Sundew: compressor

A character is a whole gain cell (detector, law and timing), not a preset. Ratio, attack and
release mean the same in all six.

| Character | What makes it |
|---|---|
| Clean | feedforward, peak detector: a steady tone gets a steady gain |
| Glue | a slow second release that takes over when compression has lasted |
| Opto | feedback; the attack quickens with the step, and a memory leaves a slow tail |
| FET | feedback; the release quickens with depth |
| Vari-Mu | the ratio grows with the level; two stages in series |
| Bloom | lifts what is under the threshold, and lets silence be |

**The feedback cells are solved, not delayed.** Their gain depends on their own output. Three Newton
steps on the implicit equation each sample keep the loop stable at any attack and ratio, and make
the static ratio the one on the dial.

**The key is never delayed.** The detector looks ahead because the audio waits. The lookahead in
use is always the one reported, since `prepare()` reads it.

- A change of character keeps the gain where it is and moves on from there.
- Colour adds the character's own second and third harmonics, more of them the harder it works.
- Match compares the power before and after and moves an offset until they agree. It starts from
  0 dB, so a render depends on the settings only.
- It is no limiter. A ceiling is Treeline's.

### Sorrel: gate

Its aim is to leave no trace on what it lets through. While every sample is over the threshold
the output is the input, bit for bit.

**It runs on two clocks.** The detector reads the key a lookahead ahead of the audio. A rising gain
looks at the highest target that is coming, a falling one at the current one. So the gate is open
a millisecond before an onset crosses the threshold, and starts to close exactly where the sound
ended.

- The detector holds the peak over 10 ms, so that no cycle of a 50 Hz note reads as a fall.
- *Follow* closes at the speed the sound itself was falling, within a quarter and four times the
  release: a ringing tom fades as it rang. It measures until 20 ms after the crossing, because a
  sound that stops dead is still loud when it crosses.
- *Suggested threshold* is measured from below: the commonest level among the quietest 30 % of the
  last ten seconds, and how far that noise reaches. Splitting the histogram in two, and walking up
  from the noise to a gap, both failed on real material, since decays fill every level between
  noise and sound. It needs a quiet stretch to work.

### Gorse: transients

Raises or softens a hit's onset and its tail, by the same amount at any level, one part at a time.

**The held level is the difficulty.** The key is held at its peak for at least one cycle of the
lowest tone in it, or a bass line and a kick's body would read as a row of onsets. A cycle is
counted between crests with a real dip between them; a leading low band is followed separately,
because a saw dips only once a cycle.

A fast and a slow follower run on that level, in dB. The fast one ahead is an onset, the slow one
ahead is a tail. A fall counts three times as readily, since a decay leads by a few dB where an
onset leads by tens. The slow follower stays within 30 dB of the fast one, so that a hit after
silence is as long as one over a bed.

The gain ramps over the 1 ms lookahead and has arrived when the onset plays. A soft clip at the
end runs at four times the rate and never passes 0 dBFS; its delay is in the latency even while
it is off. Checked: +6 dB of attack raises an onset by exactly 6 dB, at −12 and at −32 dBFS, and
the steady part passes at 0.0 dB.

### Treeline: limiter

The output's true peak never passes the ceiling. One gain serves all channels.

**The guarantee rests on two lengths.** Each attack curve is a running average no longer than the
time the lowest gain is held, and the audio's delay equals the broad curve's span. Change one of
them and the others go with it. There are two curves, over 4 ms and over 1 ms, both landing on the
same sample; a sudden moment uses more of the sharp one. A blend of two values that are low enough
is low enough.

- The detector reads three points between samples through 48 taps a phase and refines the top.
  With 32 taps it read 0.5 dB low on noisy hits. A second limiting stage after this one was tried
  and removed: it never took more than 0.001 dB.
- The release has two stages: quickly to the sustained part of the reduction, then slowly to rest.
- The bass guard lengthens the hold to a period of a leading bass line, so the gain does not
  follow its wave: distortion of a 50 Hz sine fell from 0.0055 % to 0.0003 % (measured).
- Loudness follows BS.1770-5 and EBU Tech 3341 and 3342. *Recent* covers the last 30 s;
  *accumulate* counts since it was switched on. Starting the transport restarts both, and a total
  holds only audio from after its restart.

Checked at 44.1, 48 and 96 kHz: a sine, a sweep, noise and an impulse driven 12 dB over a −3 dB
ceiling all peak at −3.0.

## Colour

### Teasel: saturation

Twelve curves from a trace of warmth to folding and crushing, with a tuned feedback loop.

**Everything runs at the high rate**: the band split, the clean bands and the dry signal too, so
nothing combs against the oversampling filters. The rate inside stops at 768 kHz.

- Only the middle band is driven. The low band takes the upper crossover's phase, so the three sum
  flat.
- A tilt before the curve and its exact inverse after it choose which end saturates.
- A curve's output at rest is subtracted at once. Left to a DC filter, a bias would step at the
  first sample and ring in the feedback loop for seconds.
- The feedback is scaled by the curve's steepest slope, which keeps the loop's gain under 1. After
  a second of digital silence it lets go; without that, fuzz rang and crush cycled for ever.
- Auto gain is a table over the drive, made for noise at −18 dBFS. It holds a reference level and
  does not follow the music.
- `thd` and `even` come from a probe sine through a second copy of the curve; `distortion` is the
  music's own, the share of the curve's output that is not its input scaled.

### Umber: tape

A tape machine modelled part by part and fitted to the datasheets of two current studio tapes, RTM
SM911 and ATR Master Tape. Their reference level, 320 nWb/m, is 0 VU: a sine at −18 dBFS RMS at
*Drive* 0. Levels below are over it.

| Target | 30 ips | 15 ips | 7.5 ips |
|---|---|---|---|
| third harmonic of 1 kHz at reference | 0.04 % | 0.10 % | 0.28 % |
| 1 % third harmonic at | +10 dB | +9 dB | +6 dB |
| 3 % third harmonic at | +13 dB | +12.5 dB | +10 dB |
| the most a sine gets out at 10 kHz | 11.5 dB | 10.5 dB | 0.5 dB |
| the most a sine gets out at 16 kHz | 9.0 dB | 7.5 dB | −3.5 dB, at 12.5 kHz |

A-weighted noise is about −60 dB, print-through −56 dB, and a magnetized head's noise −56 dB (SM911's
sheet). Bias past the recommended point costs the highs the sheets' ΔS10: 1.5, 3 and 6.5 dB. 3.75 ips
is carried on from these by the wavelength. Heads and transports follow common figures: a bump near
4 Hz for each ips, 0.03 to 0.05 % weighted wow and flutter. The amplifiers' harmonics, the scrape's
level and crosstalk have no published figure and are judgements. Changing the oxide, the amplifiers
or the highs' stage moves the fit; `plugin.umber.response` holds its main points, and sweeps of a
sine find the rest.

**The path**: record amplifier and equalization, oxide, highs, the moving read (wow, flutter,
azimuth), playback amplifier, the head and playback equalization, then print-through, hiss,
dropouts, crosstalk and hum. The amplifiers, the oxide and the read run oversampled.

**The highs saturate by themselves.** The flux is split; the highs meet a curve of their own and are
taken from the lows. Lifting the highs into the oxide, as a real recorder does, let a cymbal squash
the middle with it: 8 dB more distortion between 500 Hz and 4 kHz on music than Ferric, a
Jiles–Atherton model with a bias carrier. A slope limit after the oxide aliased.

**The oxide's step is exact.** The hysteresis is Jiles and Atherton's, around the two-state Langevin
curve. It is stiff when its loop is narrow, and an explicit solver diverges. Each step relaxes toward
the curve by the exact exponential instead, stable for any loop.

- Wow and flutter are scaled to fit the read's reach, never clipped. Clipping turned deep wow into
  jerks. Low latency leaves 9 samples of reach, so it allows less.
- Azimuth averages eight reads across the tilted gap, which has the nulls a low-pass lacks.
- Speed and equalization change in silence: 4 ms out, every stage cleared, 4 ms in.
- Transport and noise count frames from `prepare()`, so an offline render matches the live one.

### Hornbeam: amp and cabinet

**No recorded data, by rule.** The cabinet is a physical model and stays one: no impulse responses,
no convolution, no measured curves, nothing from other cabinet simulators. Airwindows' Cabs2 was an
example of the kind of plug-in; none of its code or constants is used.

- *Preamp.* Two to four triode stages by voice, each with its coupling, cathode and grid current,
  then the passive three-knob tone stack, solved with its source and load. The knobs lean on each
  other as real ones do.
- *Power amp.* A push-pull pair under a supply that sags, then the output transformer, whose
  harmonics are the bass's and so run at the session's rate.
- *Speaker.* A coil and a cone of five masses on springs, solved into five modes: the lowest is the
  cone as a piston, the others are its breakup. Force and stiffness follow the excursion, so
  cranked lows compress.
- *Microphone.* Each ring of the cone reaches the mic by its own path, together with the box's other
  speakers, its edge or open back, and the floor. A pattern is a share of pressure and of gradient,
  which gives the proximity effect at every path's own distance.

**The plot is the audio.** `cabAt()` evaluates exactly the filters `front()` and `hear()` run. Change
one side and the other with it.

**The level trims are fitted.** `Voice::trim`, `kOutFull`, `kOutAmp` and the factory patches' output
hold every voice at one level across the gain's travel, for a guitar's DI. After changing a stage
or a curve, fit them again.

`mono` processes the left input once and is the default; stereo costs nearly twice as much.

## Motion

### Withy: chorus

**The interpolator is the sound.** A moving read crosses samples hundreds of times a second. A
linear or cubic read is duller between samples than on them, so it would tremble in the highs at
that rate. Withy reads 16 taps of a windowed sinc from a table whose rows each sum to 1.

- Depth is in cents. The swing of the delay follows from it and from the rate, so a slower sway
  bends the pitch no less. `detune` and `sweep` read what the voices do after the 25 ms limit.
- A glide must stop at its target. One that stepped down on arriving flipped each sample, and was
  audible at 12 kHz.
- *Bloom* slows every motion at an onset and lets it return, so a note starts in tune.
- The voices' levels and the mix law were set on noise from 30 Hz to 18 kHz. Noise down to 1 Hz
  misleads, since the voices and the dry are the same there.
- *Low keep* sends the lows around everything through a crossover that sums flat.

### Pollia: phaser

Four motions: a sweep, a photocell's throb, and notches that rise or fall for ever; an envelope can
move each of them.

**The barber pole is a turn, not a crossfade.** The usual way fades between several sweeping chains,
and the notches grow shallow in between. Pollia keeps the chain still and turns the wet's phase
against the dry's with a 90-degree pair, which moves every notch at full depth. The dry passes the
same pair, since only the turn may differ between them. The pair is one table for every sample
rate, 90° ± 0.34°.

- The stages are integrators whose state still means something when their corner moves, so a fast
  sweep and a stepped one do not ring.
- The loop closes around the chain, before the turn, so feedback sounds the same in every motion.
  Part of the level it adds is taken back.
- The photocell answers light quickly and darkness slowly, on a logarithmic scale; that is where
  the lopsided throb comes from.

## Space

### Bracken: delay

**A loop is two halves.** Groove moves every second echo while each pair stays on the beat, which
one line cannot do. Two lines in a ring can, and each echo still passes the tone and the medium
once.

- Each half reads before the loop writes, so a time of T samples gives T back.
- Freeze reads whole samples and hands them on untouched, so a held loop never gets duller.
- One pair of crossfading read heads does the pitch shift and the fade to a new time. Reverse has
  its own heads and plays one slice at a time: two overlapping backward heads would play each slice
  twice.
- Diffusion's own delay is taken off the read. It spreads an echo without making it late.
- The loop is guarded: what goes round eases toward full scale. Clean, tape and bucket brigade
  differ in what each pass takes away.
- `decay` and the reported tail follow from the loop's losses, the tempo included. Frozen, the tail
  is endless.

### Ghyll: reverb

**A real room, from its walls.** Reflections, the decay of each octave, the modes and the level all
follow from the room's size, its surfaces and the two places in it.

- *Reflections* are the 62 mirror images off one, two and three surfaces, in three bands, heard
  through the microphones chosen.
- *The tail* is sixteen lines and a fast transform between them. Each octave decays in Eyring's
  time.
- *Modes*: below the frequency where a room's resonances stand apart, they replace the tail.

**Levels are physical.** The tail's gain is the reverberant energy for that distance less the
reflections', and the modes share it by their density. A change to the lines or to how sound enters
them needs that calibration measured again: an impulse, `late` alone, energy in the 500 Hz and
1 kHz octaves.

The audio code and the editor each keep a `Room` built by the same function. Settled reads fall on
whole samples, since a read in between would dull them by up to 4 dB at 16 kHz. Checked: `distance`
reads 10.002 m for two places 10 m apart on the plan, and `rt60` reads Eyring's 5,276 ms for a 10 m
concrete cube.

## Listening

### Lichen: analyzer

It reads the audio and never writes it; `plugin.lichen.stereo` and `mono` compare the bits.

**Readings cover the play**, from where the transport started to where it stopped, and then hold.
Without `accumulate` only the last minute counts. `momentary` and `short_term` follow the audio
now. An offline render plays the transport, so its readings are the render's.

**They mean what the offline analysis means** ([core-analysis](core-analysis.md)): the named bands, the
tilt, the centroid, width, balance and mono loss have the same definitions, so a live reading and a
report of the same audio agree. Loudness is Treeline's.

- Everything runs on the audio thread and is cheap there: histograms instead of history, and the
  true peak interpolated only near the highest peaks.
- The key is the one of 24 whose profile fits the pitch classes best, and `none` until the fit is
  good enough. It named 22 of 24 test progressions; the misses were close relatives.

### Sedge: tuner

It passes the audio through untouched unless `mute` is on.

**Kept simple on purpose.** One detector, one window that trades a quick answer for a long listen, and
a display that holds while nothing is pitched. It finds the lag at which the sound repeats best,
then reads the fundamental alone at the full rate: a string's overtones run sharp and fade first,
so a reading of all of them starts sharp and sags. Three rules were added after tests showed the
need, and nothing else should be without such a test:

- the low-pass before the fine reading, for the overtones;
- a new note shows only when a second reading agrees, or a weak fundamental flashes octave errors;
- a reading counts only while the sound still sounds at the window's end, over whole periods.

The work of a reading is spread over the frames until the next, in shares small enough for the
Script Player's loop budget. Every temperament keeps A at `reference`.
