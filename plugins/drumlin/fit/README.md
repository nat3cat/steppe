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

- **modes**: decaying partials. A drum or the cowbell has up to 14, each
  with a frequency, a ring time, a phase, how much of it is common to both
  channels (`side`), how far its pitch glides and how much stronger it
  starts (`early`); they carry the shell and head. A cymbal's are its
  strokes' **bodies** (`fittedBody<n>`, one for each of its 40 recorded
  layers, up to 48 modes each): the clean low and bell modes that stand out
  of the wash, each with a frequency, a ring, a rise (`riseMs`), a level, a
  place between the channels (`side`, radians from all left to all right,
  past the piece's own place) and the right channel's lead (`turn`), all
  measured from that one recording. They ring in the piece's pool of 96
  voices, found by frequency.
- **bands**: up to 22 bands on drums and the cowbell, each a two-pole
  resonator over white noise (`fastMs`, `slowMs`), which carry everything
  above the modes, bounded by a high-pass (`hp`) and a four-pole
  Butterworth **lid** (`lidHz`, `lidMs`).
- **Weyl sheet & turbulent continuum** (all ten cymbals, when `sheetModes`
  is not 0): up to 1,400 procedural damped partials distributed with
  constant modal density (`setSheet`: `sheetModes`, `sheetQSpread`,
  `sheetSeed`), of which each of up to three **draws** (`setDraw`: a count
  and a level spread in dB) sounds its own share, paired with a turbulent
  spectral continuum and synthesized via an inline 2048-point overlap-add
  radix-2 IFFT (512-sample hop at 48 kHz, scaling with sample rate, 3-term
  minimum-sidelobe 6-bin kernel and Hann post-window). Every cymbal layer
  carries its own 28 bands' amounts (`fast`, `slow`, `turb`), rings
  (`fastMs`, `slowMs`, `turbMs`), level difference between the channels
  (`ild`) and bloom (`bloomMs`, `beta`), and names its body and its draw
  (`setStrike`). The attack and the bridge under the first IFFT frame are
  band-passed noise over exactly each band's edges. On the hi-hat,
  `hatSlow`, `hatTurb`, `hatFast` and `hatModeMs` are the pedal's law: how
  a ring changes when the pedal moves under it, from each step's hard
  stroke, rising from closed to open.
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
`.strike`, `.place`, `.bloomRing1`, `.ring7`, `.heat`, `.simmer`, `.simmerMs`, `.tip`,
`.sheetMix`, `.click`, `.common1`),
`hat.fast<step>.<band>`, `hat.slow<step>.<band>`, `hat.modeMs<step>`,
`hat.plateMs<step>`,
`room.low`, `room.high`, `room.wet`, `room.cut`, `room.floor`, `tap<j>.ms`, `tap<j>.db`,
`sym.<from>.<to>`, `wiresym.<from>.<snare>`, `human.level<family>` (`.hit`,
`.body`, `.bands`, `.decay`, `.pitch`, `.place`). An amount below -119 dB is
silent and stays so under `near`.

## Verbs

```
drumlin-fit fit-cymbals <oh_dir> [--renders DIR] [--verbose 1]   fit all 10 cymbals & emit code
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
with `drumlin-fit fit-cymbals <oh_dir>`. It takes some 20 seconds and
writes the whole fitted block to standard output, a report to standard
error.

A layer is fitted from one recording, its first take (`<name>_1.wav`), and
from nothing else: takes are not averaged (two takes of one stroke can
differ by 15 dB in a band, and their mean is neither), a piece's layers
share no table, nothing is refined against a render, and the room is not
in the loop. This is the measuring of the Python prototype the cymbal
engine was designed with, line for line; what the engine plays dry is then
that prototype's sound, and the fit of a layer can be checked by hand
against its recording.

1. **Alignment.** From 48 frames before the onset (the first frame over
   5 % of the peak), for at most 2.8 s and 60 ms short of the file's end.
2. **Body modes.** Lines of the spectrum between 80 ms and 1.4 s (8 to
   280 ms for the closed hat and the chick) that stand 12 dB (13) over the
   median about them, strongest first, none within 18 Hz or 1.5 % (25 Hz,
   2 %) of one already taken, up to the articulation's count and ceiling
   (the table `kCymTargets`: 16 modes to 2.8 kHz on the closed hat and the
   chick, 24 to 1.6–2.4 kHz on the other hat strokes, crashes and splash,
   20 to 1.6 kHz on the chinas, 32 to 2.4 kHz on the ride's edge, 48 to
   3.8 kHz on the rides' bows, to 4.5 kHz on their bells and to 10 kHz on
   the accent bell). Each mode is then measured in five windows (four) over
   its own surroundings: its ring from a line through the windows' levels,
   a rise where its second or third window is the loudest, its two
   channels, the right one's lead from the cross-spectrum. A band's modes
   are scaled down wherever they would hold more than 0.72 of the band in
   any of four spans of windows.
3. **Bands.** The 28 quarter-octave bands' power in ten windows to 2.6 s
   (eight to 650 ms for the short sounds), less 0.9 of the body's and never
   under 0.05 of the recording's. The continuum's share of a band and its
   ring against the partials' come from how peaky the band's spectrum is
   early and later (95th percentile over median). Partials and continuum
   are then fitted together to the band's power over time on a grid of 28
   rings about a first estimate (a weighted line through the windows from
   the band's loudest on), with a bloom where the band peaks in its third
   window or later; what the first two windows hold over the fit is the
   stroke's fast attack and its time; the channels' level difference is the
   band's over the second to the seventh window, within ±3.5 dB. Above
   15 kHz no ring is longer than the air allows, and a top band whose tail
   has flattened has that floor taken off first.
4. **Two laws.** The crashes, the rides' bows and edge, the splash and the
   open hat are measured under Hann windows throughout (law `b`). The other
   hat strokes, the chick, the foot splash, the bells and the chinas (law
   `c`) are measured with a first window that is flat for its first third,
   so the onset is whole, slightly earlier windows, and a continuum that
   may ring nearly as long as the partials where the spectrum is smooth;
   the closed hat and the chick (`brief`) with windows that end at 650 ms
   and no bloom.
5. **Draws.** Each layer is measured for one draw of the sheet (a count of
   partials and a spread of their levels, in `kCymTargets`); a piece's
   distinct ones become its `setDraw` lines.
6. **Shared voices.** A piece's layers keep their own bodies. Modes of
   different layers within 0.15 % (1 Hz at least) of each other are given
   the loudest one's frequency, so a stroke of one adds to the other's
   voice instead of beating against it. Step 9's lines never move a mode:
   a line takes the frequency of a body mode within that distance, and
   lines left over pool among themselves, so a layer with `sheetMix` 1
   comes out the same whatever lines the short strokes have.
7. **The pedal.** The hi-hat's step tables are each step's hard stroke's
   rings as step 3 measured them (before step 9 touches a short stroke's),
   made to rise from closed to open (the nearest rising list, in the
   logarithm). A stroke rings as its own layer says; the tables only say
   how that changes when the pedal moves.
8. **The decay-time rule.** How much of a stroke its sheet rings
   (`sheetMix`) is read off how long its recording rings, and off nothing
   else: no articulation is named. The measure is the stroke's **decay
   time**: from 48 frames before the onset, the time after which what is
   left of its energy (both channels, every frequency; Schroeder's backward
   integral) is 40 dB under the whole. The recording's own floor is taken
   off first (the mean power of its quietest 20 ms after the onset) and the
   integral stops at the first 20 ms after the loudest that are within 6 dB
   of that floor, so a long file's noise adds nothing. Then

       sheetMix = clamp((decay − 240 ms) / (1250 ms − 240 ms), 0, 1)

   (`kDecayNoiseMs`, `kDecaySheetMs`): a stroke gone in 240 ms is all noise
   in time, one that rings 1250 ms or longer is all sheet, and in between
   the sheet's share rises evenly with the time. The reasons for the two
   numbers: a frame of the sheet is 43 ms and a partial rings 15 ms at the
   least, so nothing over in a quarter of a second has partials to show;
   and from a second and a quarter on a stroke's partials are heard as
   partials. 40 dB is used and not 30 because it parts this library's
   strokes cleanly (closed strokes and chicks 201 to 238 ms over every
   take, the first half-open step 294 and up; step 4 at most 999, the
   splash 1200 and up, step 5 1339 and up), where at 30 dB a hard step 4
   and a hard splash measure the same.

   | stroke (first take) | decay time, ms | `sheetMix` |
   |---|---:|---:|
   | closed hat, soft / hard | 201 / 214 | 0 / 0 |
   | pedal chick | 218 | 0 |
   | hat step 1 (`SemiOpen1`), soft / hard | 385 / 294 | 0.14 / 0.05 |
   | hat step 2, soft / hard | 632 / 710 | 0.39 / 0.46 |
   | hat step 3, soft / hard | 568 / 743 | 0.32 / 0.50 |
   | hat step 4, soft / hard | 881 / 976 | 0.63 / 0.73 |
   | hat step 5, soft / hard | 1492 / 1339 | 1 / 1 |
   | hat steps 6 and 7 | 2535 to 4571 | 1 |
   | open hat (three layers), foot splash | 6463 to 7309 | 1 |
   | splash, soft / hard | 2088 / 1295 | 1 / 1 |
   | rides, crashes, chinas, bells | 3514 to 10080 | 1 |

   A stroke between two layers or two pedal steps has a `sheetMix` between
   theirs: the default Half Open (45 %: 0.4 of step 3 and 0.6 of step 4)
   plays 0.51 (soft) to 0.64 (hard) through its sheet.
9. **In time.** A layer with `sheetMix` under 1 is measured once more, in
   time, because that is where it is heard: step 3's windows are 8 ms and
   longer, and run back to the stroke from them a closed hat's attack came
   out 5 dB over the recording's for its first millisecond and decayed at
   once where the recording holds level for 15 ms, and a chick, whose
   plates take 10 to 20 ms to meet, started at full level (11.7 dB RMS from
   its recording over the windows; 4.8 now).
   - *Onsets.* For each group of bands (low, mid, high), how long its
     power takes to come within 6 dB of its loudest in the first 80 ms
     (Hann windows of 1024, 256 and 128 frames, 8 apart, a tenth of a
     window allowed for). A stick is there in 0 to 4 ms; the chick's
     groups take 7 to 15 ms. Nothing else tells the two apart, and no
     articulation is named.
   - *Lines.* Band noise has no pitch, and a struck hat has: the closed
     hat's spectrum over its first 100 ms holds two to three dozen lines
     up to 16 kHz, the same ones take after take (4.93, 5.95, 10.1,
     11.8 kHz…), and a fit without them sounds like paper (its
     twelfth-octave ripple from 2.5 to 16 kHz was 1.0 to 1.2 dB against
     the recordings' 2.1 to 2.7). In every group whose onset is 6 ms or
     less (`kLineOnsetMs`), the spectrum of the first half decay time (60
     to 500 ms, from 1 ms after the onset, Hann) is searched from 150 Hz
     to 16 kHz (`kLineLowest`, `kLineHighest`) for peaks standing 9 dB
     (`kLineStands`) over the median within 5 % (80 Hz at least),
     strongest first, none within 0.5 % (2.5 bins at least) of a mode or
     line already taken, until the body holds 48. Of each:
       - its *ring*, from the same span moved later by 0, ¼, ½, 1, 2 and 4
         of its length: a line through the log level of the spans it still
         stands over its surroundings in (within 30 dB of the first), never
         longer than what the later spans' whole power allows, 15 ms to
         0.35 s (times decay time / 210 ms where that is over 1). Shorter
         windows cannot be used: they do not part lines 20 to 150 Hz
         apart, and a ring read off two of them came out half as long;
       - its *rise*, 1.5 to 30 ms on a grid of eight (no shorter than 1.45
         of its group's onset, the longest stretched like the ring): the
         one for which a unit line gives the ratio the recording has
         between the line under the Hann span and under a window falling
         from the onset. The lines are not there at the stick; run back to
         the stroke as plain decays they came out 5 to 14 dB too loud and
         whistled over the attack;
       - its *level*, what the Hann span holds of it (five bins, less the
         median about it) for a unit line of that ring and rise, times
         √(1 − `sheetMix`); its two channels and the right one's lead as
         for a mode.
     Step 2's cap and step 3 are then made again with the lines in the
     body, the cap counting the first windows too, so the bands give up
     what the lines hold. The pedal law (step 7) keeps the rings of the
     first pass, so it is what it was. 9 dB is where the count stops
     following the takes: at 10 the soft closed hat keeps 17 lines of the
     29 peaks its recording shows, at 8 the hard one takes on peaks its
     second take does not have.
   - Each band's power under Hann windows as short as its width allows
     (three bins in the band: 128 frames above 6 kHz, 2048 below 700 Hz),
     an eighth of a window apart, over 2.2 decay times (0.3 to 1.6 s). The
     body's modes and lines, played as the engine plays them and measured
     under the same windows, stand beside the noise: the two together are
     set against the recording.
   - Against it, the band's envelope as the engine makes it: tick by tick
     (16 frames), amounts arriving through their swells in power, the
     reservoir as the engine steps it, then under the same windows. The
     difference is in dB, every frame of the first 30 ms and ever fewer
     after (one in a twelfth of the time since the stroke), down to 50 dB
     under the band's loudest.
   - *Swells.* For each group of bands (low, mid, high) the pair of swells
     (attack, body; 0 to 40 ms) its bands lie nearest the recording with,
     each band at its best attack decay (1.5 to 28 ms) and ring (0.5 to 2
     times step 3's), the louder bands counting more; a swell is taken only
     where it buys more than its length costs (a quarter of the difference
     for 40 ms), and an attack's swell is no longer than three times its
     group's onset (`kSwellPerOnset`): without that a hard closed hat's
     high bands were given 16 ms to arrive, where the stick is there in
     0.1 ms, and the chick's 22 and 30 ms are untouched. They are the
     layer's `setBloom` lines.
   - *Bands.* Under those swells each band's attack (amount and decay) and
     body (level and rings) again. In the measure the stroke is noise
     (1 − `sheetMix`) the fit is free with what only the sheet can tell
     apart: the partials' amount against the continuum's (24 dB either way
     at `sheetMix` 0), the continuum's ring against the partials' (down to
     0.3 of it), and both rings longer (to four times), so a short stroke's
     low, late tail is fitted and not cut off. What the sheet rings keeps
     the balance its spectrum showed.
   - *Click.* A stick's click is a quarter of a millisecond and nearly all
     above 12 kHz (85 to 99 % of its energy on these recordings), under
     anything a band's window can show. In the bands from 11.6 kHz up, the
     recording's loudest third of a millisecond in its first two (32 frames
     under a Hann window) is set against the loudest of the fit's first
     three ticks: past 4 dB (2.5 times) it is a click, what is over 2 dB is
     its power, the attack of those bands gives up that energy (0.6 of its
     own at most), and `click` is how many times the attack that is left
     the stroke's first sample stands over it (8 at most), falling back
     over one tick.
   - *Channels.* `common`, for each group: the correlation of the two
     channels' spectra over the stroke (its decay time, 100 to 600 ms), at
     no lag, 0.95 at most. The recordings' are 0.73 to 0.95; noise from two
     generators has none.
   A layer with `sheetMix` 1 skips all of this and is emitted as it always
   was; one under 1 has a `setGrain(l, sheetMix, click, common…)` line.
10. **Level.** Each layer as the engine plays it, dry, is set as loud as
    its recording over their first 1.5 s.

Three things here are not the prototype's. A band with a single window
above its floor has no fit to make (every ring matches one point), and the
prototype's amount for it, run back to the stroke from that window, can
come out thousands of times too large; such a band keeps the first
estimate of its ring and stays under what was measured in every window.
The prototype plays a layer at whatever level its fit comes to, up to a
few dB over its recording for a short hard stroke; step 10 levels it. And
the prototype rings every stroke through its sheet; steps 8 and 9 are for
the strokes too short for one, and leave every other stroke's numbers as
the prototype's.

The report on standard error gives, per layer, its modes and lines and the RMS
difference between the engine's dry render and the recording over the
fit's own windows and bands (those within 45 dB of the loudest), with the
mean difference in three ranges; then its decay time and `sheetMix`, and
for a layer under 1 the RMS difference in time (step 9's own measure), how
far the recording's loudest tick stands over the fit's, its click, its
swells (attack/body for each group), its groups' onsets and its `common`. `--renders <dir>`
writes each layer's
render and aligned recording (`<name>_fit.wav`, `<name>_ref.wav`);
`--verbose 1` adds every fitted number (`BAND` and `MODE` lines).

**Verification:** splice the emitted code between the marker lines, run
`tools/ci/format.sh`, build, then run `drumlin-fit sheet-check` (IFFT null
test and 44.1–192 kHz passivity) and `drumlin-fit cuts` (sample-for-sample
block-split invariance).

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
