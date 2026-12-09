# drumlin-fit

Fits Drumlin's kit to recordings of an acoustic drum kit. Drumlin plays no
samples: each piece is a struck object (a cluster of decaying partials, bands
of filtered noise above them, a room around them), and this tool finds the
numbers that make it sound most like a set of recordings.

It renders with Drumlin's own engine, the script compiled here as C++ just as
the stock plugin compiles it, so what it fits is what the plugin plays. It is
built with the tests (`cmake --build build/release --target drumlin-fit`;
build it optimized, as the release preset does) and never run by them: the
recordings are not part of the repository, and nothing taken from them may
be. Only the fitted numbers go into the script, between its
`// --- fitted models begin ---` and `// --- fitted models end ---` lines.

`analyze.py` (numpy only) is the same measuring in Python: it dissects a
folder of recordings into levels, partials, decays and stereo measures, and
its `score` is the one this tool computes, so a single pair can be checked by
hand.

## The recordings it expects

One hit a file, 48 kHz stereo (a pair of overhead microphones), named
`<articulation>[_OH]_<layer>_<n>.wav`: the dynamic layer (`PP` … `FF`,
`Ghost`) and the hit's number among that layer's round-robin takes. A target
is a whole layer: every take of it, since no two hits of a drum are the same
and a render should sit among them, not on one.

## The kit it fits

The script's opening comment and `docs/specs/drumlin.md` describe the engine.
What the fit sets, per piece (`m<object>`) and per stroke (`r<recipe>`, with
up to four dynamic layers `l<n>`):

- **modes**: up to 64 decaying partials (14 for drums, 22 to 64 for cymbals),
  each with a frequency, a ring time, a phase, how much of it is common to
  both channels (`side`), how far its pitch glides and how much stronger it
  starts (`early`). They carry everything below about 1 kHz: a drum's body,
  a cymbal's low cluster. A piece with a plate also has its strongest early
  and late partials above that as modes, each pair of a doublet as two modes
  at their measured frequencies, and each with a `turn`: how far round the
  right channel hears it ahead of the left, in radians. Two microphones apart
  hear a partial at two points of its turn, the same in every recording of
  the piece (the cross spectrum at a ride's partials agrees to 0.9 and more
  over all its strokes); with every partial in step the pair is mono where
  the recordings are wide.
- **bands**: up to 22 bands of noise, each with its own noise per channel,
  a centre, a width, and two decaying parts (`fastMs`, `slowMs`). They carry
  everything above the modes. A two-pole band cannot follow a steep edge, so
  a piece's lowest band sits above its modal range and a high-pass (`hp`)
  keeps the noise out of it. At the top a four-pole low-pass, the **lid**
  (`lidHz`, `lidMs`), is wide open at each stroke and closes after it to
  where the sustain's spectrum ends: without it the top bands' skirts hold
  the highest octave 15 to 20 dB too loud in every tail.
- **plate** (the metals, when `plateMs` is not 0): eight delay lines a few
  milliseconds long that feed each other through a matrix that loses
  nothing and sends no line into itself, each with an allpass for the fraction of its length, an allpass
  that holds its low partials back, a nested allpass and its losses. What
  goes in rings as some hundreds of partials that are harmonics of nothing,
  as a cymbal's do; noise through a band has no partials at all. `plateMs`
  is the mean line (the partials' density), `plateStiff` the dispersion,
  `plateLowMs`, `plateMidMs`, `plateHighMs` and `plateAirMs` the ring below
  700 Hz, above it, at 8 kHz and at 12 kHz, `plateUneven` how far the lines'
  losses differ (a ring that dies in two stages), `plateDriveMs` how long a
  stroke's noise goes in, `plateIldLow`, `plateIldHigh` and `plateCommon`
  its two channels, `plateWander` and `plateWanderHz` a slow turning of the
  lines into each other. A layer gives it the stroke's contact (`strike`),
  where the stroke lands (`place`: which lines take it), each band's drive
  (`ring<band>`) and the drive's swell (`bloomRing<part>`). Its losses
  follow the piece's decay and the hand's choke; nothing in it gains.
  Struck hard, bronze's partials feed each other, and three more numbers of
  a layer say how hard that stroke was (the recordings are each at their
  own level, so the signal does not): `heat`, in dB, is how far pairs of
  lines are turned into each other by the product of two other lines'
  sound over the lines' power (energy moving between partials at the rates
  they beat at; a turn for any angle, so nothing is gained), `simmer` the
  level at which the plate goes on taking the bands' noise, swelling over
  `simmerMs` and falling with the heat: a crash's bloom, which comes after
  the stroke. The piece's `plateHeatMs` is how long the heat lasts,
  `plateHeatHz` how fast a turn can follow the lines and `plateSimmerTilt`
  the simmer's tilt in dB an octave.
- **tip** (when `tipHz` is not 0): the stick's tip on the metal, a few
  milliseconds (`tipMs`) of noise through one wide band (`tipHz`, `tipQ`)
  straight to the output at each layer's `tip` dB: the "tah" at the front
  of a ride's stroke, which the plate's own drive, a few milliseconds
  round its lines, comes too late and too high for.
- **parts**: the bands in three ranges (below 300 Hz, to 3 kHz, above), each
  with a level difference between the channels for the fast and slow parts,
  how much of its noise the channels share (`common`), a choke rate and a
  swell (`bloomFast`, `bloomSlow`) per layer.
- **layers**: the velocity a layer was played at, its level, its place in the
  velocity law (`volume`), the stick's contact time, the pitch bend and the
  extra damping of a hard hit, the stroke's own push on the air (`thump`,
  `thumpMs`: one cycle a few milliseconds long, the wide thud of a drum's
  first 12 ms that no mode or band is short enough for), and every mode's
  and band's amount in dB.
- **the kit**: the room's taps and decay, what each drum excites in the
  others, and how far successive hits differ.

## Specs

A spec is a text file, one statement a line, `#` for comments:

| Line | Meaning |
|---|---|
| `object <n>` / `recipe <n>` / `kit` | what the following lines are about |
| `set <field> <value>` | a field held fixed |
| `load <file>` | `name value` pairs: an earlier fit's `.best`, or a generated base |
| `free <pattern> <low> <high> [log]` | fields the search moves within a range (`*` matches any run; `log`: a ratio scale) |
| `near <pattern> <minus> <plus>` | fields free within that much of their present value |
| `near <pattern> <ratio> log` | the same, as a ratio either way |
| `target <recipe> <layer> [open=<0..1>] [weight=<w>] <wav>...` | a stroke's layer and the recordings of it (`*` in a file name); `open` is the hi-hat's pedal |
| `weights <hit> <body> <level> <fine> <crest> <stereo> <ring> <velocity> [<wave> [<tone>]]` | the score's parts (default `1 1 1 1 1 1 1 0.5 0 0`) |
| `window <before> <longest>` | seconds compared before the hit, and at most after it (`0.010 2.0`; `0.010 7.0` for a plate's piece) |
| `texture <weight>` / `tail <weight>` | two more parts that average with the six (default `0`) |
| `attack <weight>` / `wash <weight>` / `flutter <weight>` | three more of them, for a plate's piece (default `0`) |
| `ring rank [<slack>]` / `ring bin` | the ring's rule: by rank as well (slack 6 dB), or by bins alone (the default) |

Field names: `m3.hp`, `m3.lidHz`, `m3.lidMs`, `m3.pan`, `m3.offsetMs`, `m3.shimmer`, `m3.chokeMs`,
`m3.common1`, `m3.ildFast2`, `m3.mode4.hz` (`.ms`, `.phase`, `.wire`, `.side`,
`.glide`, `.early`; `.turn` on a piece with a plate), `m3.band7.hz` (`.q`, `.part`, `.fastMs`, `.slowMs`),
`m8.plateMs` (`.plateStiff`, `.plateLowMs`, `.plateMidMs`, `.plateHighMs`,
`.plateAirMs`, `.plateUneven`, `.plateDriveMs`, `.plateIldLow`,
`.plateIldHigh`, `.plateCommon`, `.plateWander`, `.plateWanderHz`,
`.plateHeatMs`, `.plateHeatHz`, `.plateSimmerTilt`, `.tipHz`, `.tipQ`, `.tipMs`),
`r7.track`, `r7.l2.level` (`.vel`, `.volume`, `.contact`, `.bend`, `.bendMs`,
`.damp`, `.dampMs`, `.thump`, `.thumpMs`, `.bloomFast1`, `.mode4`, `.fast7`, `.slow7`,
`.strike`, `.place`, `.bloomRing1`, `.ring7`, `.heat`, `.simmer`, `.simmerMs`, `.tip`),
`hat.fast<step>.<band>`, `hat.slow<step>.<band>`, `hat.modeMs<step>`,
`hat.plateMs<step>`,
`room.low`, `room.high`, `room.wet`, `room.cut`, `room.floor`, `tap<j>.ms`, `tap<j>.db`,
`sym.<from>.<to>`, `wiresym.<from>.<snare>`, `human.level<family>` (`.hit`,
`.body`, `.bands`, `.decay`, `.pitch`, `.place`). An amount below -119 dB is
silent and stays so under `near`.

## Verbs

```
drumlin-fit seed <spec> [--rounds N] [--moderounds N] [--parts 012] [--taus 0|1]
                        [--modes 0|1] [--blooms 0|1] [--step X] [--threads T]
drumlin-fit plate <spec> [--rounds N]
drumlin-fit fit <spec> [--evals N] [--seed S] [--sigma X] [--threads T]
drumlin-fit score <spec>           the kit as the spec leaves it, scored
drumlin-fit render <spec> <dir>    its renders, as WAVs
drumlin-fit listen <spec> <dir>    a recording, then the render, twice over
drumlin-fit floor <spec>           each recording scored against the next
drumlin-fit judge <spec> <dir>     other renders (r<recipe>_l<layer>.wav) scored as its own
drumlin-fit passive <spec> [--seconds S]   the plate's passivity, checked
drumlin-fit cuts <spec> [--seconds S]      a tick cut in two plays the same, checked
drumlin-fit emit <spec>            the kit as the script's code
drumlin-fit bench <spec> [--rate Hz] [--block frames] [--seconds S]
```

`seed`, `plate` and `fit` write `<spec>.best` (the spec's pieces and strokes, and any
other field the fit moved); a later spec `load`s it. Renders are made with
the room on, and humanizing and the velocity law off: a target is its
recordings' own level. The drums do not answer each other unless
`--sympathetic 1` is given (any verb): then a stroke's render holds the
other drums' answers too, which is how a guest partial is fitted (below).

`bench` times the engine a block at a time (96 kHz in 128-frame blocks
unless told otherwise): a busy bar of every piece, every piece struck at
once, six pieces struck together twice a second, and the rides led (both
rides' bow, bell and edge with the kick, the snare and the hat, twice a
second: two plates ringing). Run it on the Debug
build with nothing else running; the plugin's own measure is
`clap-worstblock` (plugins/FITTING.md).

- **seed** sets the amounts directly, engine in the loop, before any search.
  The modes first: each mode's amount from the recordings' level in a narrow
  slot around it (the render with that mode alone against the render without
  it), then its ring time. Then every band: its fast and slow amounts and
  times, by a small simplex search on the band's own level over time, from a
  render of that band alone and one of everything else. Bands share nothing,
  so they are done in parallel and repeated a few damped rounds, as each
  leaks a little into its neighbours. A band may be no louder than four
  times what the recordings hold there, and nothing is chased further than
  60 dB under the sound's loudest moment.
- **plate** shares what each band of a plate's piece holds from 0.3 s after
  the stroke between its drive into the plate and its slow noise, by how the
  recordings sound there: a third of an octave whose partials stand apart
  (its prominences spread 8 dB or more) is the plate's, one that is smooth
  (3 dB or less) stays noise. Then it moves both, a few damped rounds, until
  the render's level in the band is the recordings' mean. A band the
  recordings hold 45 dB under their loudest is their floor, and left alone.
- **fit** is CMA-ES over the free fields, every candidate rendered and scored
  on `--threads` threads. The cost is the weighted score below plus the
  velocity term.
- **floor** scores each recording of a target against the rest of its set
  as if it were a render. That is the least a render could score: it is as
  like the drum as the drum's next hit is.

## The score

Each render is lined up with the recordings at the hit and compared with
every one of them, the parts averaged over the set, each in dB:

- **hit**: band levels (28 bands) in 6 ms frames around the hit;
- **body**: band levels (44 bands from 25 Hz) in 43 ms frames, later frames
  counting less;
- **level**: the level in 8 ms windows every 2 ms;
- **wave**: one minus the waveform's correlation at the hit, times ten
  (reported; weighted 0 unless asked for). Two hits of a cymbal differ in it
  as much as a render does, but a drum's waveform repeats from hit to hit
  (a kick's to 0.1), so give the drums a small weight (0.15): it sets the
  modes' phases, and a render above 10 is upside down;
- **fine**: the body's spectrum in 23 Hz bins: what the bands blur;
- **crest**: the peak over the RMS in 5 ms windows through the hit;
- **stereo**: the level difference between the channels, and six times their
  correlation, in three ranges (40 to 300 Hz, to 3 kHz, to 16 kHz), at the
  hit and in the sustain; a range counts in full when it holds a hundredth
  of the recording's energy there or more, and not at all at a ten
  thousandth (what a small cymbal has below 300 Hz is its stand's rumble);
- **ring**: narrow tones the render has and none of the recordings does
  (below);
- **texture** (weight 0 unless asked for): in the spans of the ring from
  60 ms on, how far the render's prominences, sorted within each third of an
  octave from 300 Hz to 12 kHz, lie from the recording's, rank by rank.
  It hears what no other part does: whether a third of an octave is partials
  standing apart or smooth noise, wherever the partials are. A ride's old
  fit of bands scored 6.6 to 8.1 here; two takes of the ride, 1.1;
- **tail** (weight 0 unless asked for): the levels of twelve bands in 43 ms
  frames from 2 s after the hit to the window's end, down to 40 dB under
  the tail's loudest. The body's frames count less the later they are, so a
  tail hardly counts there;
- **attack** (weight 0 unless asked for): seven bands from 1.1 to 21 kHz in
  four spans of the stroke's first 15 ms (to 1 ms after the hit, to 3.5 ms,
  to 8 ms, to 15 ms), each the mean of 2.7 ms frames half a millisecond
  apart, down to 40 dB under the loudest. The hit's frames are 5 ms apart
  and its bands a third of an octave: a tip that comes 2 ms late, or an
  octave too high, costs it nothing, and is the first thing heard. (Frame
  by frame, the bands of a few milliseconds of noise are chance: a score
  of them is 5 dB at best and moves no search);
- **wash** (weight 0 unless asked for): the tail's bands from 30 ms to 2 s,
  frame by frame, down to 50 dB under the loudest and every frame the same
  weight: where a crash blooms (including its 30–150 ms rise) and how its top
  holds on, which the body's falling weights let go;
- **flutter** (weight 0 unless asked for): how far each third of an octave
  from 1 to 8 kHz moves about its own smooth decay (a parabola in dB)
  between 0.3 s and 3.5 s, against the recording's: a wash that stands
  still and one that churns have the same levels and the same partials;
- **velocity**: how far the steps between a stroke's layers differ from the
  recordings': each layer's brightness at the hit and in the body, its
  crest and its centroid, against the hardest layer's;
- **tone**: the same four measures, each layer's own against its
  recordings' (`score` prints them as `TONE` lines). A fit of one layer
  alone has no velocity term, and the band maps let its hit drift duller or
  brighter than the drum's by several dB: give such a fit a tone weight
  (0.6).

Levels below the loudest by 60 or 70 dB count as that floor; the level over
time's floor is 50 dB, since below it is the room dying away for a second
after a drum: many frames, and with them in the count a search covers them
with a ring twice too long, at the cost of the stroke's first third of a
second. The total is the mean of hit, body, level, fine, crest and stereo,
plus the ring.

## Rings: the fault every fit has to be kept from

A **ring** is a thin, whistling tone in a render that the drum does not
have. A listener hears it at once; the other parts of the score do not: the
band maps are too coarse to tell a tone from noise, and the fine spectrum is
a mean over some thousand bins, which one loud bin hardly moves.

- **What makes it.** A part of the model that is a pure tone where the
  drum's sound is noise: a mode put on a partial that the recordings smear,
  a mode that outlasts the noise around it, or a band narrower than the
  ridge it stands for.
- **The ring part.** In four spans after the hit (5 to 60 ms, 60 to 250 ms,
  250 ms to 1.5 s, 1.5 to 6 s) it takes the spectrum of the render and of
  every recording of the set, as fine as the span allows (up to 8192
  points), and measures how far each bin stands above the mean of its third
  of an octave. The recordings' largest, widened a bin either way, is what
  the drum may do; the ring is where the render stands out more than that by
  over 10 dB (a noise seed's own random peaks reach about that), as the RMS
  over the worst handful, the worst span counting. A partial that any take
  really has costs nothing.
- **By rank.** A cymbal's sustain is hundreds of partials, a little
  elsewhere in every cymbal, and a plate's lie where its lines put them, not
  where the recorded cymbal's are. By bins alone such a render cannot pass,
  and no more can a real one: a second ride scores 20 to 26 against a ride's
  recordings, and a take of the ride itself played 3 % higher 40 to 50. With
  `ring rank` a peak is also allowed where it stands out no further than the
  recordings' peaks of the same rank in its third of an octave do, by more
  than 6 dB: the most prominent peak of the third against the recordings'
  most prominent, the second against their second. A recording left out of
  its own set then scores 0, the second ride 2, the ride played higher 0.9,
  and a whistle 24 dB under the peak that the recordings have nothing like
  6.8. `score` prints both (`ring`, the rule in use, and `ringbin`). Use it
  for a plate's piece only, with the texture part: a lone tone on a bed of
  smooth noise is as prominent as a partial among partials, and it is the
  texture that tells them apart.
- **Reading it.** A render with no ring scores under 1. Up to 2 passes;
  above that, listen for it and refit. Read every layer's ring before its
  numbers go into the script.
- **How to keep it out.** Give modes only the partials the recordings ring
  with, found from the recordings (`analyze.py`), below about 1 kHz, and a
  cymbal's few stable ones above. Everything else is noise bands, never
  narrower than their spacing. Keep a mode's ring time near the measured one.

## The order that works

A search over a whole piece at once does not converge: a piece has some 200
numbers. Fit in stages, each with few free numbers and many evaluations.

1. `floor` for each piece: what there is to reach.
2. A base per piece from the measurements: the picked partials as modes, the
   bands spaced by a constant ratio above them, the stereo measures as the
   parts' level differences and shared noise, the layers' velocities.
3. `seed` all layers of the piece's main stroke together, then its other
   strokes with the times held (`--taus 0`).
4. The room, once the driest pieces are seeded: `room.wet`, `room.low`,
   `room.high`, `room.cut` and the taps' levels against the cross stick, the
   closed hi-hat, the cowbell and the kick. Load it into every later spec.
   `room.floor` is set, not fitted: the early reflections carry only what
   is above it. A first reflection a few milliseconds late is a comb whose
   first notch falls among the drums' fundamentals (3.75 ms: 133 Hz, where
   the rack tom sounds), and the recordings show none: their low partials
   reach both channels in phase. With every frequency in the reflections, a
   drum on the notch is fitted far too strong to make up for it, and is
   wrong at once when it is tuned away or the room is changed.
5. The shared scalars over every target of the piece: the modes' ring,
   `early`, `phase` (drums), `side` (metals), the parts' stereo, the pan,
   the lid, and each layer's contact, level, bend, damping and thump. Then
   `seed` the bands again (`--modes 0 --blooms 0`), since the scalars moved
   what they sit on.
6. Each layer alone against its own target: its mode and band amounts
   within a few dB (`near`), its swells and its stroke's scalars. One target
   an evaluation, so 4000 evaluations cost little. Then once more with a
   tone weight, so that each layer's brightness and crest are its
   recordings' and the steps between the layers follow.
7. Guests. A drum's recording holds the partials of the drums that answered
   it (a rack tom's fundamental under a snare). Take that mode out of the
   piece, load the other drum's fit, and search `sym.<from>.<to>` in stage 5
   with `--sympathetic 1`: the partial is then the other drum's, it follows
   that drum's tuning, and it is counted once.
8. The hi-hat: the nine pedal steps are one object. Smooth each step's
   decays over the bands and make them grow step by step (isotonic, in the
   log), `seed` the amounts again on them with `--taus 0`, and keep
   `--taus 0` from there on.
9. `score` every final spec and read each layer's ring. `listen`, and hear
   it: the score is a guide, not the judge.
10. `emit`, and put its output between the script's two marker lines; build
    again and `score` the targets with no `load` at all, so that what is
    scored is what the script holds.

## A piece with a plate

A ride's bow is a ping and then partials, nothing else; fitted with bands
alone it is noise with the ride's levels. The order that works for it:

1. Modes from the recordings: the strongest partials of each stroke of the
   piece (some forty; step 7 adds the high ones), each at its measured
   frequency and ring, doublets as two. `side` never negative (the partial
   would cancel in mono) and `early` 0 (the stroke's extra damping is for a
   drum's modes). Each
   partial's `turn` and `side` from the recordings: the phase and the level
   between the channels of the cross spectrum at the partial, summed over
   every recording of the piece, the turn kept within 2.2 radians so the
   mono sum loses 7 dB at most. They are measured, not searched: the stereo
   score is by wide bands and cannot place forty phases.
2. The bands afresh: the fast part a ping (60 ms at most), the slow part at
   the measured ring of its third of an octave.
3. `seed --parts 9 --taus 0 --blooms 0` with the slow noise silent: the
   modes' amounts alone. A mode whose partial a layer does not have is
   seeded from its slot's noise; put it back to the layer's median.
4. `plate`, then the modes and the plate once more.
5. The contact short and held: no longer than 1000 / (the top partial's Hz)
   ms, so every partial sits in the pulse's main lobe. The pulse has nulls
   past 2 / its length; a partial seeded through one gets an amount 30 to
   60 dB too large, which clicks at the stroke and comes loose the moment
   the pulse's length changes (Stick, another rate). `score` and `fit`
   print a `NULL` line for every partial more than 12 dB down the pulse.
6. `window 0.010 7.0`, `ring rank`, `texture 1`, `tail 1`, the fine part at
   half weight (it is by bins). Search the plate's numbers, the bands' times
   and every layer's drive and slow noise together; then each layer's
   amounts alone; then both once more in a narrower range.
7. The high partials. The strongest partials of a ride are below 4 kHz, and
   the first forty modes go to them; but between 3.4 and 10 kHz a ride's
   first second and a half is still partials, a few in each third of an
   octave standing 30 dB over the rest, and noise or the plate alone is
   smooth there (the texture's largest part). Take the strongest that
   stand 12 dB over their neighbourhood in most takes, five a third of an
   octave at most, up to the 64 modes a piece may have; each at its
   measured frequency, ring, turn and side, its amounts from a render with
   them at -10 dB against the recordings' level at the partial. Shorten
   the contact for the new top partial (step 5) and move the old amounts
   by what the pulse's spectrum changed. Then each layer's amounts again,
   the new modes free by 12 dB and the noise and the plate's drive free to
   come down 14 dB under them.
8. The stroke's hardness last, with `attack 2`, `wash 1` and `flutter
   0.5` as well: the tip, the heat's time and rate, and each layer's `tip`,
   `heat`, `simmer` and `simmerMs` with the plate's numbers; then each
   layer's alone. Start the heat low (-14 dB for the hardest strokes, -30
   for the rest) and the simmer lower (-45 and -60): a heat near 0 dB
   drains the top and flattens the partials, and a simmer above -20 dB is a
   noise generator. `passive` after any change to the plate: with its
   losses taken out, what the plate holds must stay what it was to
   rounding (16 strokes at full velocity, the heat pinned at its most, at
   44.1 to 192 kHz), and with them it must only fall. `cuts` as well: the
   same strokes with every control tick cut at an odd frame must come out
   the same sample for sample.
9. The first milliseconds alone, every layer of the piece together: a
   window of half a second, `attack 4`, `wash 0.5`, and only the tip's band
   and time, the bands' fast times and each layer's `tip` and fast amounts
   free. The long window cannot place a stick's first millisecond (the
   rise came out 2 ms late on one ride); this pass can, and gives up a
   little of the long score for it. Score the long window afterwards and
   keep the earlier numbers for any layer that lost more there than its
   attack gained (both rides' bell layers did).

## What a later pass has to hold

Two faults came back each time a finished piece was searched again, and both
are kept out by holding numbers rather than by the score.

- **The stage.** A search that moves a piece's tone moves its stereo numbers
  with it, since a wrong level difference in one part can be paid for by a
  right brightness. Keep the pan, each part's level difference and the shared
  noise within a narrow range of the piece's first fit (some 8 points of pan,
  2.5 dB and 0.3) in every pass after the first.
- **A snare's ring with the wires off.** The recording dies in two stages:
  the head's own ring over some 60 ms, then the shell and the room 40 to
  50 dB down for half a second. One decay time per mode cannot follow both,
  and a free search takes the second: a ring half as long again as heard and
  a stroke several dB too quiet. Hold the fundamental's ring at the time
  measured over the first 20 dB and search the rest around it.
