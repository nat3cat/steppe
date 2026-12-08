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

- **modes**: up to 14 decaying partials, each with a frequency, a ring time,
  a phase, how much of it is common to both channels (`side`), how far its
  pitch glides and how much stronger it starts (`early`). They carry
  everything below about 1 kHz: a drum's body, a cymbal's low cluster.
- **bands**: up to 22 bands of noise, each with its own noise per channel,
  a centre, a width, and two decaying parts (`fastMs`, `slowMs`). They carry
  everything above the modes. A two-pole band cannot follow a steep edge, so
  a piece's lowest band sits above its modal range and a high-pass (`hp`)
  keeps the noise out of it. At the top a four-pole low-pass, the **lid**
  (`lidHz`, `lidMs`), is wide open at each stroke and closes after it to
  where the sustain's spectrum ends: without it the top bands' skirts hold
  the highest octave 15 to 20 dB too loud in every tail.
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
| `window <before> <longest>` | seconds compared before the hit, and at most after it (`0.010 2.0`) |

Field names: `m3.hp`, `m3.lidHz`, `m3.lidMs`, `m3.pan`, `m3.offsetMs`, `m3.shimmer`, `m3.chokeMs`,
`m3.common1`, `m3.ildFast2`, `m3.mode4.hz` (`.ms`, `.phase`, `.wire`, `.side`,
`.glide`, `.early`), `m3.band7.hz` (`.q`, `.part`, `.fastMs`, `.slowMs`),
`r7.track`, `r7.l2.level` (`.vel`, `.volume`, `.contact`, `.bend`, `.bendMs`,
`.damp`, `.dampMs`, `.thump`, `.thumpMs`, `.bloomFast1`, `.mode4`, `.fast7`, `.slow7`),
`hat.fast<step>.<band>`, `hat.slow<step>.<band>`, `hat.modeMs<step>`,
`room.low`, `room.high`, `room.wet`, `room.cut`, `room.floor`, `tap<j>.ms`, `tap<j>.db`,
`sym.<from>.<to>`, `wiresym.<from>.<snare>`, `human.level<family>` (`.hit`,
`.body`, `.bands`, `.decay`, `.pitch`, `.place`). An amount below -119 dB is
silent and stays so under `near`.

## Verbs

```
drumlin-fit seed <spec> [--rounds N] [--moderounds N] [--parts 012] [--taus 0|1]
                        [--modes 0|1] [--blooms 0|1] [--step X] [--threads T]
drumlin-fit fit <spec> [--evals N] [--seed S] [--sigma X] [--threads T]
drumlin-fit score <spec>           the kit as the spec leaves it, scored
drumlin-fit render <spec> <dir>    its renders, as WAVs
drumlin-fit listen <spec> <dir>    a recording, then the render, twice over
drumlin-fit floor <spec>           each recording scored against the next
drumlin-fit emit <spec>            the kit as the script's code
drumlin-fit bench <spec> [--rate Hz] [--block frames] [--seconds S]
```

`seed` and `fit` write `<spec>.best` (the spec's pieces and strokes, and any
other field the fit moved); a later spec `load`s it. Renders are made with
the room on, and humanizing and the velocity law off: a target is its
recordings' own level. The drums do not answer each other unless
`--sympathetic 1` is given (any verb): then a stroke's render holds the
other drums' answers too, which is how a guest partial is fitted (below).

`bench` times the engine a block at a time (96 kHz in 128-frame blocks
unless told otherwise): a busy bar of every piece, every piece struck at
once, and six pieces struck together twice a second. Run it on the Debug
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
