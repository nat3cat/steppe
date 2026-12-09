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

- **modes**: up to 64 decaying partials (14 for drums and cowbell, 12 to 56
  for cymbals), each with a frequency, a ring time, a phase, how much of it
  is common to both channels (`side`), how far its pitch glides and how much
  stronger it starts (`early`). On drums they carry the shell and head; on
  cymbals they carry the low body modes (and dedicated bell/ping partials up
  to 5.5 kHz on rides and 10 kHz on the accent bell), each with a stereo
  phase offset (`turn`) measured from the overhead cross-spectrum and an
  optional passive bloom rise time (`riseMs`, emitted via `setRise`).
- **bands**: up to 28 bands (22 on drums/cowbell, 28 logarithmic bands on
  cymbals), each a two-pole resonator over white noise (`fastMs`, `slowMs`).
  On drums they carry everything above the modes, bounded by a high-pass
  (`hp`) and a four-pole Butterworth **lid** (`lidHz`, `lidMs`). On cymbals
  they carry the zero-latency fast attack bridge while the IFFT sheet rises.
- **Weyl sheet & turbulent continuum** (all ten cymbals, when `sheetModes`
  is not 0): up to 1,400 procedural, un-kicked damped partials distributed
  with constant modal density (`sheetModes`, `sheetSigmaDb`, `sheetQSpread`,
  `sheetSeed`) paired with a turbulent spectral continuum (`turb`, `turbMs`),
  synthesized via an inline 2048-point overlap-add radix-2 IFFT (512-sample
  hop at 48 kHz, scaling with sample rate, 3-term minimum-sidelobe 6-bin
  kernel and Hann post-window) with per-band decay (`slowMs`, `turbMs`),
  stereo ILD (`bandIld`), physical bloom (`bloomMs`, `beta`, 4–140 ms), a
  passive per-layer, per-band decay scale (`decay`, 0.2–4×, emitted via
  `setDecay` only where it is not 1), at least 12 partials a band with none
  over 15 % of its power, and a per-hop L/R phase drift on partials above
  3 kHz (`sheetDrift` scales it, emitted via `setSheetDrift` when not 1).
  On the hi-hat, `hatSlow`, `hatTurb`,
  `hatFast` and `hatModeMs` interpolate damping smoothly across all nine
  pedal steps.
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
drumlin-fit fit-cymbals <oh_dir> [--rounds N] [--threads T]   fit all 10 cymbals & emit code
drumlin-fit sheet-check [--seconds S]      IFFT null test & 44.1–192 kHz passivity check
drumlin-fit seed <spec> [--rounds N] [--moderounds N] [--parts 012] [--taus 0|1]
                        [--modes 0|1] [--blooms 0|1] [--step X] [--threads T]
drumlin-fit fit <spec> [--evals N] [--seed S] [--sigma X] [--threads T]
drumlin-fit score <spec>           the kit as the spec leaves it, scored
drumlin-fit render <spec> <dir>    its renders, as WAVs
drumlin-fit listen <spec> <dir>    a recording, then the render, twice over
drumlin-fit floor <spec>           each recording scored against the next
drumlin-fit judge <spec> <dir>     other renders (r<recipe>_l<layer>.wav) scored as its own
drumlin-fit cuts [<spec>] [--seconds S]    a tick cut in two plays the same, checked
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

## Cymbal fitting (`fit-cymbals`)

All ten cymbals (40 dynamic layers across hi-hat, rides, crashes, chinas,
splash and accent bell) are fitted directly from the overhead WAV directory
with `drumlin-fit fit-cymbals <oh_dir>` (six rounds unless `--rounds N`):

1. **Body & bell modes:** peaks are picked per piece with tailored ceilings
   (10 kHz / 48 modes on Accent Bell; 24 body + 24 bell modes to 5.5 kHz on
   Rides 1 and 2; 24 open-hat plus up to 16 foot-splash modes to 2.4 kHz on
   Hi-Hat; 12–14 low body modes below
   900–950 Hz on Crashes, Chinas and Splash so upper shimmer blooms purely in
   the Weyl sheet), with cross-spectral stereo turns and discrete raised-cosine
   contact-pulse compensation.
2. **28-band sheet/continuum decomposition:** each band splits its residual
   energy into Weyl-sheet sustain (`slow`, `slowMs`), turbulent continuum
   (`turb`, `turbMs`), fast attack bridge (`fast`, `fastMs`) and physical
   bloom (`bloomMs` capped to 4–140 ms only where the band genuinely rises).
   Multi-articulation pieces (Rides 1 and 2) assign per-band decay ownership
   to whichever non-bell articulation excites that band cleanly and still
   falls (a band at its recording's floor, or hum, owns nothing); every
   other layer gets its own per-band `decay` (0.25–4× the shared ring, in
   bands within 30 dB of its loudest). A band's measured ring is capped at
   1.5× its own decay within 45 dB of its peak, 0.6 s below that. Body modes
   are kept only where they stand 12 dB over their ±1/6-octave median in
   the layer's own late window (on rides, found separately on bow, edge and
   bell). The hi-hat enforces monotonic physical step caps (95–2200 ms) from
   closed to open, and `hatModeMs[8]` follows its slowest measured mode.
3. **Closed-loop refinement:** six rounds render every layer through the
   real C++ engine, adjusting `slow`, `turb`, `fast`, `fastMs`, bloom,
   `mode` (on bells and mode-dominated bands) and each layer's `decay` (within 0.55–1.35× of what
   was measured; on the hi-hat, each step's loudest stroke retimes its
   step's tables and every other hat layer retimes its `decay`, down to
   0.3× and against its 140–460 ms fall on short steps or where the late
   span is silent, and against its 12–32 ms splash burst where a short-lived
   layer blooms strongly into transition) across click (0–12 ms), transition (12–32 ms), mid
   (30–160 ms), late (0.2–1.5 s), tail (1.5–2.5 s) and onset (0–25 ms, for
   the bands below 500 Hz) spans. Along the way it picks each piece's noise
   high-pass (`hp`, by 80–200 and 200–500 Hz over the first 150 ms), its
   `sheetDrift` (by 12–20 kHz coherence) and the foot splash's resting step
   (`hatSplashTo`).
4. **Verification:** splice the emitted code between the marker lines, then
   run `drumlin-fit sheet-check` (IFFT null test and 44.1–192 kHz passivity)
   and `drumlin-fit cuts` (sample-for-sample block-split invariance).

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
