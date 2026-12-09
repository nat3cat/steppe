# Spec: Drumlin — the stock acoustic drum kit

**Status:** DSP and editor complete. Implemented: the synthesis engine,
its fit and closed-loop calibration, ten factory patches, the plugin's
scaffolding (phase 2A) and the drawn, playable kit editor (§4, phase 2B).
Drumlin was a drum machine until 2026-12-08; ADR-0108 records the
replacement and what it means for sessions saved before it.
**Plugin:** `plugins/drumlin`, CLAP id `com.suppleaudio.drumlin`,
instrument, 32 hit slots playing into 18 persistent pieces. A DSP script
compiled natively (ADR-0047), `plugins/drumlin/script/drumlin.cpp`. State
tag `WkjN`, AU subtype `Drml`, features `drum-machine`, `synthesizer`.
Eight extra stereo outputs, `Out 1` to `Out 8`, beside the main one. No
latency at any setting (1×, no oversampling).

Drumlin is an acoustic drum kit synthesized from fitted physics, with no
samples and no impulse responses: an 18×18 birch stave kick played with a
hard or a round beater, a 14×5 birch stave snare with mahogany stripes and
a 14×6 birch and mahogany stave snare with a dry head (each with its wires
on or off), a 14×14 floor tom and three rack toms, a 14-inch hi-hat with a
continuous pedal, a bright and a dark 20-inch ride, three crashes, two
chinas, an 8-inch splash, a 6-inch accent bell and a cowbell, as a stereo
pair over the kit hears them. Each piece is one object that goes on
ringing: a stroke adds energy to what is already sounding, a hand or the
pedal stops it, the snares' wires answer the other drums, and no two
strokes are quite alike. The recipes are fitted to measurements of a
Creative Commons licensed stereo overhead recording library of such a kit
(§6); no audio and no spectrum of it is in the repository.

## 1. Parameters

Sixty-one parameters in ten groups. Every `*_tune` is in semitones, −12 to
+12, 0 by default. Every `*_decay` is 25 to 200 %, 100 % the fitted ring.
Every `*_level` is −60 to +12 dB, 0 dB by default, smoothed over 20 ms and
off at its minimum. Every `*_output` chooses `main` (the default) or `out1`
to `out8`.

| Group | Key | Name | Range | Default | Notes |
|---|---|---|---|---|---|
| Kick | `kick_tune` | Kick Tune | ±12 st | 0 | Modes move; the noise's bands stay (a head's tension, not a clock) |
| | `kick_decay` | Kick Decay | 25–200 % | 100 | |
| | `kick_beater` | Kick Beater | 0–100 % | 50 | Soft to hard: contact time × 2^(−1.5·(b−0.5)), attack tilted 12·(b−0.5) dB per three octaves about 1 kHz |
| | `kick_level` | Kick Level | −60…+12 dB | 0 | |
| | `kick_pan` | Kick Pan | ±100 % | 0 | Added to the fitted place (−6 %) |
| | `kick_output` | Kick Output | main, out1–out8 | main | |
| Snare | `snare_tune` | Snare Tune | ±12 st | 0 | Both snares |
| | `snare_decay` | Snare Decay | 25–200 % | 100 | Both shells |
| | `snare_wires` | Snare Wires | 0–200 % | 100 | The first snare's wire bed; 0 throws the wires off for every key |
| | `snare_wire_tension` | Snare Wire Tension | 0–100 % | 50 | Both snares' wires: ring × 2^(1.6·(0.5−t)), tilted 8·(t−0.5) dB. Inactive with Snare Wires at 0 |
| | `snare_level` | Snare Level | −60…+12 dB | 0 | The first snare |
| | `snare2_tune` | Snare 2 Tune | ±12 st | 0 | Added to Snare Tune |
| | `snare2_wires` | Snare 2 Wires | 0–200 % | 100 | As Snare Wires, for the second snare |
| | `snare2_level` | Snare 2 Level | −60…+12 dB | 0 | |
| | `snare_pan` | Snare Pan | ±100 % | −3 | Both snares: their fitted places (−9 and −1 %) move by its distance from the default |
| | `snare_output` | Snare Output | main, out1–out8 | main | Both snares |
| Toms | `toms_tune` | Toms Tune | ±12 st | 0 | The four toms |
| | `toms_spread` | Toms Spread | 50–150 % | 100 | The interval between them, about 108.6 Hz: each tom moves 12·log2(f0/108.6)·(s−1) st |
| | `toms_decay` | Toms Decay | 25–200 % | 100 | |
| | `toms_bend` | Toms Bend | 0–200 % | 100 | The fall of pitch after a hard stroke |
| | `toms_level` | Toms Level | −60…+12 dB | 0 | |
| | `toms_width` | Toms Width | 0–150 % | 100 | Scales their places (+46, +10, −25, −33 %) |
| | `toms_output` | Toms Output | main, out1–out8 | main | |
| Hi-Hat | `hat_tune` | Hi-Hat Tune | ±12 st | 0 | Modes and noise bands move (as for every metal) |
| | `hat_decay` | Hi-Hat Decay | 25–200 % | 100 | |
| | `hat_half_open` | Hi-Hat Half Open | 0–100 % | 45 | Where the pedal stands for key 26, and follows while that stroke rings. A modulation target |
| | `hat_tightness` | Hi-Hat Tightness | 0–100 % | 50 | The foot's pressure when closed: decay rate × 2^(2·(t−0.5)·(1−open)²) |
| | `hat_level` | Hi-Hat Level | −60…+12 dB | 0 | |
| | `hat_pan` | Hi-Hat Pan | ±100 % | −23 | The fitted place (−5 %) moves by its distance from the default |
| | `hat_output` | Hi-Hat Output | main, out1–out8 | main | |
| Ride | `ride_tune` | Ride Tune | ±12 st | 0 | Both rides |
| | `ride_decay` | Ride Decay | 25–200 % | 100 | |
| | `ride_bell` | Ride Bell | ±12 dB | 0 | The rides' modes (the ping) against their wash |
| | `ride_wash` | Ride Wash | 0–200 % | 100 | The slow part a bow stroke builds |
| | `ride_level` | Ride Level | −60…+12 dB | 0 | |
| | `ride_pan` | Ride Pan | ±100 % | 0 | Added to the fitted places (−10 and +33 %) |
| | `ride_output` | Ride Output | main, out1–out8 | main | |
| Crash | `crash_tune` | Crash Tune | ±12 st | 0 | Crashes, chinas and splash |
| | `crash_decay` | Crash Decay | 25–200 % | 100 | |
| | `crash_bloom` | Crash Bloom | 0–200 % | 100 | How long the wash takes to swell after the stroke |
| | `crash_level` | Crash Level | −60…+12 dB | 0 | The three crashes and the splash |
| | `china_level` | China Level | −60…+12 dB | 0 | The two chinas |
| | `crash_width` | Crash Width | 0–150 % | 100 | Their places and the time between the two channels |
| | `crash_output` | Crash Output | main, out1–out8 | main | Crashes, chinas and splash |
| Perc | `perc_tune` | Perc Tune | ±12 st | 0 | Accent bell and cowbell |
| | `perc_decay` | Perc Decay | 25–200 % | 100 | |
| | `perc_level` | Perc Level | −60…+12 dB | 0 | |
| | `perc_pan` | Perc Pan | ±100 % | 10 | The fitted places (+42 and +33 %) move by its distance from the default |
| | `perc_output` | Perc Output | main, out1–out8 | main | |
| Kit | `humanize` | Humanize | 0–200 % | 100 | The measured stroke-to-stroke spread (§2.4); at 0 % equal strokes differ only in their noise |
| | `dynamics` | Dynamics | 0–200 % | 100 | How much quieter a soft stroke is; 0 % plays every velocity at the hardest level, with its own tone |
| | `stick` | Stick | 0–100 % | 50 | As Kick Beater, for every other piece |
| | `sympathetic` | Sympathetic | 0–200 % | 100 | The drums' and wires' answer to each other (§2.5) |
| Space | `width` | Width | 0–150 % | 100 | Mid-side on every output and the room; 0 % is mono. Smoothed over 20 ms |
| | `space` | Space | studio, booth, live_room, hall, dry | studio | The room (§2.6) |
| | `space_mix` | Space Mix | 0–150 % | 100 | The room's level against the measured one. Inactive with Dry |
| | `space_decay` | Space Decay | 50–200 % | 100 | Inactive with Dry |
| Bus | `tone` | Tone | ±6 dB | 0 | A tilt about 1 kHz: low shelf −t/2, high shelf +t/2 |
| | `punch` | Punch | 0–100 % | 0 | Lifts attacks by up to 6 dB |
| | `glue` | Glue | 0–100 % | 0 | A bus compressor, up to 3:1 |
| | `output` | Output | −36…+12 dB | 0 | Every output's level. Smoothed over 20 ms |

Tune, Pan and Level reach strokes that are already ringing; Beater, Stick,
Dynamics and Humanize are read when a stroke lands.

Factory patches, each with the mod wheel routed to `hat_half_open` (a full
wheel lifts it 55 %): Studio Stave Kit (the defaults), Dry Close Booth
(booth at 60 %, Width 70 %, shorter toms and crashes), Tight Funk Kit (a
short hard kick, tight high snare, tight hats, Punch 35 %), Open Live Room
(live room at 110 %, longer kick and toms, Sympathetic 140 %), Wires Off
Tribal (both snares' wires at 0, low bending toms, a soft stick, live
room), Soft Jazz Kit (soft stick and beater, a higher open kick, loose
wires, Ride Wash 140 %, Dynamics 140 %), Heavy Rock Punch (a hard low kick,
low long snare, blooming crashes, Dynamics 70 %, Punch 60 %, Glue 45 %),
Deep Vintage Thud (everything 2 to 3 st down and short, Tone −3 dB, Glue
30 %), Low-Tuned Ballad Hall (hall at 80 %, snares and toms 4 st down and
long, Humanize 120 %) and Separate Outs (kick, snares, toms, hi-hat, rides,
crashes and percussion on `out1` to `out7`).

Telemetry (drawn by the editor): `energy`, eighteen levels from 0 to 1, a
piece each; `hatOpen`, the pedal from 0 closed to 1 open; `wires1` and
`wires2`, the two wire beds' levels; `outLeft` and `outRight`, the main
output's peaks in dB, falling back over 0.3 s.

## 2. The synthesis engine

### 2.1 Pieces and strokes

The kit is eighteen persistent pieces: kick, snare 1, snare 2, floor, low,
mid and high tom, hi-hat, ride 1 (bright), ride 2 (dark), crashes 1 to 3,
chinas 1 and 2, splash, accent bell and cowbell. A note is a **stroke**,
one of 32 slots, which delivers its energy into a piece over a few
milliseconds and is then done; the piece keeps what it was given and rings
it down by itself. A second stroke therefore adds to the first, in the
phase the piece is in, and nothing is cut off or started again. A stroke
whose slot is taken while it is still delivering (33 at once) gives up
what it has not yet delivered, without a click. A note-off does nothing:
drums play out.

A piece is built from up to five elements driven by its strokes:

- up to 64 **modes** (up to 14 on drums and cowbell, 12 to 56 on cymbals),
  each a complex phasor `z ← z·r·e^{jω} + stroke`, for the shell's and the
  metal's steady partials, with a pitch that can bend down after a hard
  stroke, an optional two-stage early damping (`early`), and on cymbals a
  per-partial stereo phase offset (`turn`) so overhead-spaced partials keep
  their measured stereo width without collapsing in mono plus an optional
  passive bloom rise (`riseMs`) that cancels the mode's initial step so
  blooming body partials swell smoothly after the stick strike;
- a **procedural Weyl-sheet and turbulent continuum** on all ten cymbals
  (hi-hat, both rides, crashes 1 to 3, chinas 1 and 2, splash and accent
  bell): up to 1,400 procedural, un-kicked damped bronze partials
  (`sheetModes`) distributed with constant modal density (*Weyl's law*,
  log-normal amplitude spread `sheetSigmaDb`, Q spread `sheetQSpread`) and
  a paired turbulent spectral continuum (`turb`, `turbMs`), synthesized in
  the frequency domain via an inline 2048-point overlap-add radix-2 IFFT
  (scaling to 4096 at 88.2/96 kHz and 8192 at 176.4/192 kHz, 512-sample hop
  at 48 kHz, 3-term minimum-sidelobe 6-bin kernel and Hann post-window,
  staggered across the cymbal slots to bound per-frame work). Each of 28
  logarithmic bands carries independent decay (`slowMs`, `turbMs`), stereo
  level difference (`bandIld`), and physical post-stroke bloom (`bloomMs`,
  `beta`), plus a passive per-layer, per-band decay scale (`decay`, 0.2–4×
  the piece's ring, 1 by default; set with `setDecay` only where it is not
  1) so each articulation and dynamic rings for its own time (a soft crash
  damps its high shimmer faster than a hard one; on the hi-hat, each pedal
  step's loudest stroke owns the monotonic step table at `decay = 1` while
  softer strokes, pedal chick and foot splash scale over their step table).
  Overlapping strokes merge their scales per band
  by energy. Every band holds at least 12 partials (`kSheetFloor`) and no
  partial carries more than 15 % of its band's power (`kSheetMost`), drawn
  once at load from `sheetSeed`. Above 3 kHz each partial's right channel
  drifts in phase against the left by a fixed, deterministic rate (ramping
  in to 0.6–1.5 Hz either way from 8 kHz, times the piece's `sheetDrift`,
  0–4; 0 on the hi-hat, 2 on the rides), a unitary rotation that keeps the
  partial's level in each channel but lets its two channels' coherence fall
  as the recordings' does. A zero-latency SVF bridge carries the first
  milliseconds while the IFFT frame rises; the noise's high-pass (`hp`,
  fitted per piece, 0 to 340 Hz) keeps the bridge's and the attack's
  two-pole skirts out of the low octaves a cymbal's onset leaves nearly
  silent. On rides, `Ride Wash` scales the bow's sheet and continuum drive;
- up to 28 **bands** of noise (up to 22 on drums/cowbell, 28 on cymbals),
  each a two-pole resonator over white noise with fast and slow envelopes
  for drum heads, snare wires, and the zero-latency attack bridge on cymbals;
- a **lid** on drums and cowbell, a fourth-order Butterworth low-pass that
  each stroke opens to the top (20 kHz or 0.45 of the rate) and that closes
  to the piece's fitted frequency with its fitted time; and an **air push**,
  a single low pulse at the stroke.

Modes above 0.45 of the rate are left out, and the noise's level is scaled
by the square root of the rate, so the spectrum below 20 kHz is the same at
every rate. The two channels come from each part of the spectrum (below
300 Hz, to 3 kHz, above) with its own fitted level difference and
correlation, and a cymbal's two channels are a fitted fraction of a
millisecond apart, as the spaced pair heard it. Pan is constant-power with
unity at the centre, clamped to ±100 %.

Control (pitch, damping, the lid's coefficients, the pedal, the hand, the
wander) runs every 16 frames at 48 kHz, in proportion at other rates (up to
64). Modes and bands under −110 dB rest.

### 2.2 Recipes, layers and velocity

A stroke's sound is a **recipe**, of which there are 35: kick hard and
round; snare 1 wires on, wires off and cross-stick; snare 2 on and off;
floor and mid tom; the hi-hat at nine pedal steps from closed to open, its
foot chick and its foot splash; ride 1 bow and bell; ride 2 bow, bell and
edge; three crashes, two chinas, the splash, the accent bell and the
cowbell (33 fitted), and the low and high toms, which are derived: the low
tom is the mean of the floor and the mid tom in every number, the high tom
is the mid tom a fourth up (179.9 against 134.8 Hz) and 8 % further left.

Each recipe has one to four dynamic **layers**, 68 in all, fitted to the
library's own: the kick at velocities 20, 60 and 104; the snares' wires-on
strokes at 15, 44, 80 and 114 and their wires-off at 20 and 84; the toms at
16, 55 and 104; the closed hat at 33 and 96, its seven steps between at 32
and 96 and the open hat at 26, 70 and 108; ride 1 at 46 and 109, ride 2 at
16, 56 and 104 and its edge at 30 and 94; crashes 1 and 2 and the splash at
30 and 94; the cowbell at 20, 60 and 104; the rest single. A stroke plays
the blend of the two layers either side of its velocity, by the logarithm
of velocity, and beyond the outer layers plays theirs; so a soft stroke is
not a hard one turned down but has a soft stroke's spectrum, attack and
ring.

Its level in dB is

    level + place + dynamics·(volume − place + law(v)) + trims + humanize

where `volume` is the layer's fitted level, `place` the hardest layer's,
and `law(v) = 20·log10(1 − k + k·(v/127)²)` continues the fitted levels
between and beyond the layers (k is 0.955; 0.93 for the kick and the
single-layer recipes, 0.95 for crashes and the open hat). At Dynamics 0 %
every velocity plays at the hardest layer's level with its own tone. The
whole kit is then placed 7 dB down: a full snare stroke peaks near
−8.5 dBFS, a hard groove near −6 and every piece struck at once under −2.

The pieces' fitted first modes: kick 41.0 Hz, snare 1 205.1 Hz, snare 2
149.4 Hz, floor tom 64.5 Hz, mid tom 134.8 Hz.

### 2.3 The hi-hat, the wires and the hand

The **hi-hat** is one piece with a pedal, a number from 0 (closed) to 1
(open): closing a ringing hat ramps over 15 ms so it chokes without a click,
while opening—or moving while silent—applies at once so the stroke rings at
its true openness from sample 0. Keys 42 and 44 close it, 46 and 24 open it,
26 puts it at Half Open and has it follow that parameter (ramping over
15 ms) while the stroke rings, so a wheel or automation opens and closes a
ringing hat. A stroke plays the blend of the two of the nine steps either
side of the pedal, and the pedal sets the damping of everything already
ringing—its modes, its attack bands, its Weyl sheet and its turbulent
continuum (`hatSlow`, `hatTurb`, `hatFast`, `hatModeMs`)—so
closing the pedal chokes an open hat as a foot does, with the closing's own
sound when key 44 does it. The foot splash (key 24) opens the pedal and,
30 ms later, lets it settle back over 150 ms to the fitted part-open pedal
(`hatSplashTo`, 0.75 for this library), as a foot that splashes and stays
resting does; any later hi-hat key or pedal move cancels the settling. Key
54 is a light tip wherever the pedal is, without moving it.

Each **snare**'s wires are the slow part of its noise. A wires-on stroke
gives them energy and a wires-off one (keys 27, 29 and 39, or any snare key
with that snare's Wires at 0) does not; they go on and off over 4 ms. Wires
scales the bed and Tension shortens and brightens it.

A **hand** (keys 21 to 23) is not a stroke. It lays a damping on the
cymbals of its set (their modes, bands, Weyl sheets and turbulent continua)
that bites over the piece's fitted time (57 to 104 ms, 80 where none was
measured) at fitted rates for each part of the spectrum (28, 50 and
143 dB/s by default, low to high), firmer with velocity, and adds the
grab's own small sound from the cymbal's low bands and sheet energy. The
next stroke on a choked cymbal lifts the hand.

### 2.4 Humanize

A real kit's round-robin takes differ, and the fit measured by how much for
each family (kick, snares, toms, hi-hat, rides, crashes with chinas and
splash, percussion). Each stroke draws bell-curve deviates from a hash of
the seed, the piece and that piece's stroke count, and at Humanize 100 %
they have the measured spread:

| | kick | snare | tom | hi-hat | ride | crash | perc |
|---|---:|---:|---:|---:|---:|---:|---:|
| level, dB | 1.03 | 1.82 | 1.48 | 1.91 | 2.48 | 1.40 | 1.60 |
| attack tilt, dB | 0.62 | 1.20 | 1.34 | 1.40 | 1.36 | 1.92 | 1.53 |
| body tilt, dB | 0.71 | 1.12 | 0.58 | 1.13 | 1.58 | 1.63 | 2.07 |
| each band, dB | 0.78 | 1.43 | 1.04 | 1.83 | 2.31 | 1.38 | 1.47 |
| decay, % | 6.1 | 9.4 | 3.2 | 7.4 | 13.6 | 7.5 | 3.2 |
| steady pitch, ct | 4.78 | 8.0 | 1.11 | 0 | 0 | 0 | 0 |
| left–right, dB | 0.01 | 0.14 | 0.11 | 0.18 | 0.76 | 1.00 | 0.24 |

The decay's deviate scales the modes' ring and the bands' slow level
together (between 0.5× and 1.8×); the pitch's is a steady offset of that
stroke's modes, not a bend; a cymbal's channel offset moves by up to its
fitted spread. Each piece's noise runs on from stroke to stroke, so it is
new on every stroke at any setting; at 0 % nothing else differs between
two equal strokes.

### 2.5 Sympathetic

A stroke on a drum also reaches the others. The lowest two modes of each
other drum get the stroke's energy at the fitted level for that pair (only
three pairs were measurable, at −28, −56 and −69 dB; the rest are silent),
the second mode at half. Each snare's wire bed gets it at −26 to −34 dB
(the kick into snare 1 at −30, into snare 2 at −34), scaled by that
snare's Wires, in the shape of its own medium stroke's bed: the wires'
buzz under a kick or a tom. Sympathetic scales both.

### 2.6 The room and the bus

Every output group's dry signal, after Width, feeds one room, and the room
returns on the main output only (so a piece on an extra output is dry there
and its room stays on Main). The room is four early reflections (3.75,
11.75, 16.25 and 32.75 ms at −5.1, −17.4, −21.2 and −17.4 dB, each 0.2 ms
and 1.5 dB apart between the channels, alternately), which carry only what is
between 500 Hz and a 3.9 kHz low-pass, and an eight-line feedback delay
network (lines of 7.3 to 22.3 ms through a Hadamard matrix, each with a
one-pole low-pass that sets the decay at 8 kHz against 125 Hz). It rests
after silence.

| Space | Reflections | Decay, 125 Hz / 8 kHz | Size | Level |
|---|---|---|---:|---|
| `studio` | as measured | 0.31 s / 0.21 s, as measured | 1.0 | −15.3 dB, as measured |
| `booth` | 0.55× the times, −3 dB | 0.15 s / 0.08 s | 0.7 | as studio |
| `live_room` | 1.9× | 0.9 s / 0.5 s | 2.0 | +3 dB |
| `hall` | 3.2×, 18 ms later | 2.2 s / 1.0 s | 3.3 | +4 dB |
| `dry` | none | none | | off |

Space Decay scales the decays and Space Mix the level.

The pieces sum into their output group at the group's Level: kick,
snares, toms, hi-hat, rides, crash (crashes, chinas, splash) and perc
(bell, cowbell). The main output is the groups set to `main` plus the
room, then Tone, Punch (a 1 ms follower against a 60 ms one, a gain of up
to +6 dB at 100 %, smoothed over 3 ms), Glue (threshold −16 dB, ratio
1 + 2·glue, a 10 dB knee, 5 ms attack, 120 ms release, 2.5·glue dB of
make-up), Output and a safety that leaves everything under −1 dBFS
untouched and bends what is above toward full scale. An extra output
carries its groups dry through Output and the same safety. A mono host
gets half the sum of the two channels.

The tail reported to the host is the longest ring to −80 dB (60 s at most)
plus the room's.

### 2.7 Real-time and determinism

No allocation, locks or I/O in `process`: every buffer and delay line is
sized in `prepare`. The only randomness is hashes of a fixed seed, the
piece and its stroke count, and stroke-time state never depends on where a
block splits, so renders are deterministic and block-size invariant.

## 3. MIDI keys and chokes

The kit plays General MIDI's drum keys where GM has the piece, so a drum
part written for any GM kit plays as written; the further articulations and
the hands are on keys 21 to 34, below GM's range. Velocity 1 to 127; key 58
and every key not listed are silent.

| Key | GM name | Plays |
|---:|---|---|
| 21 | | A hand on both rides (a choke; no sound of its own but the grab) |
| 22 | | A hand on the three crashes, the splash and the accent bell |
| 23 | | A hand on both chinas |
| 24 | | Hi-hat foot splash (the pedal opens) |
| 25 | | Snare 1 ghost note |
| 26 | | Hi-hat half open (the pedal goes to Half Open and follows it) |
| 27 | | Snare 1, wires off |
| 28 | | Snare 2 ghost note |
| 29 | | Snare 2, wires off |
| 30 | | Dark ride, bell |
| 31 | | Dark ride, crashed on the edge |
| 32 | | Crash 3 |
| 33 | | China 2 |
| 34 | | Accent bell |
| 35 | Acoustic bass drum | Kick, round beater |
| 36 | Bass drum 1 | Kick, hard beater |
| 37 | Side stick | Snare 1 cross-stick |
| 38 | Acoustic snare | Snare 1 |
| 39 | Hand clap | Snare 1, wires off |
| 40 | Electric snare | Snare 2 |
| 41, 43 | Low and high floor tom | Floor tom |
| 42 | Closed hi-hat | Hi-hat closed (the pedal closes) |
| 44 | Pedal hi-hat | Hi-hat foot chick (the pedal closes) |
| 45 | Low tom | Low tom |
| 46 | Open hi-hat | Hi-hat open (the pedal opens) |
| 47, 48 | Low-mid and hi-mid tom | Mid tom |
| 49 | Crash cymbal 1 | Crash 1 |
| 50 | High tom | High tom |
| 51 | Ride cymbal 1 | Bright ride, bow |
| 52 | Chinese cymbal | China 1 |
| 53 | Ride bell | Bright ride, bell |
| 54 | Tambourine | A light tip on the hi-hat, wherever its pedal is |
| 55 | Splash cymbal | Splash |
| 56 | Cowbell | Cowbell |
| 57 | Crash cymbal 2 | Crash 2 |
| 59 | Ride cymbal 2 | Dark ride, bow |

- **Keys 39 and 54** have no clap and no tambourine to play in an acoustic
  kit. They carry the nearest things a drummer would play in their place in
  a pattern written for a drum machine, where the old Drumlin had them: a
  backbeat with the wires off, and sixteenths on the hat that do not move
  its pedal (6 dB under a full stroke, with the tone of one at 0.7 of the
  velocity).
- **Ghost notes** (25, 28) play the snare with its tone held at its
  softest layer's whatever the velocity, which sets only their level; with
  that snare's Wires at 0 they play wires off, as keys 38 and 40 do.
- **The pedal chokes.** Any hi-hat stroke moves the pedal, and the pedal
  damps what is ringing: a closed stroke or the chick 100 ms after an open
  one leaves under a second of ring where the open hat alone rings more
  than three.
- **The hand chokes.** Keys 21 to 23 stop their set's cymbals, firmer with
  velocity (a crash rings under 1.2 s after a hand 150 ms in), and the
  next stroke on a cymbal lifts the hand from it.

## 4. The editor

1200×720, drawn by the script: the kit seen from the drummer's stool on a
woven rug under a warm lamp, over a console of its controls. Shells are
green staves laced with cream rope between dark wooden hoops; cymbals are
hammered bronze on dark stands. No maker's name or mark is drawn.

**Header** (y 0–46, dark walnut): a brass nameplate, `DRUMLIN`, with
`ACOUSTIC STAVE KIT` beside it (x 16–172); a readout window (x 372–828);
the output meter (x 944–1176), two rows for left and right of 44 segments
from −60 to +6 dBFS, green to amber to red, marked at −48, −36, −24, −12,
−6 and 0. The readout shows the control under the pointer or being dragged
with its value (`WIRES OFF` or `NO ROOM` for an inactive one), `Space` and
the room's name over the room's pills, `Group` and its name over a tab,
otherwise the piece under the pointer, held or last struck with its
articulation and `VEL` 0 to 127, and at rest the room, the Width and the
Output.

**Stage** (y 46–476). Centres: kick (600, 370) with its pedal; rack toms
over it, high (474, 202), mid (600, 166), low (732, 204); floor tom
(842, 334); snare 1 (408, 350); snare 2 (118, 368); hi-hat (262, 266) with
its pedal at x 266 (toe at y 402, heel at 458); bright ride (928, 232);
dark ride (822, 112); crash 1 (398, 108), crash 2 (252, 110), crash 3
(1082, 300); china 1 (112, 132), china 2 (1068, 120); splash (530, 100);
accent bell (668, 98); cowbell (664, 264). A click plays the piece and
selects its group's tab; velocity runs from full at a zone's inner edge to
a quarter at its outer one. Dragging a held stick across the kit plays what
it comes to.

| Piece | Zone (fraction of its radius) | Key |
|---|---|---:|
| Kick | head, lower part: hard beater | 36 |
| | head, upper part: round beater | 35 |
| | shell: a medium hard-beater stroke | 36 |
| Snare 1 | centre, under 0.5 | 38 |
| | ghost ring, 0.5–0.88 | 25 |
| | rim, 0.88–1.13: cross-stick | 37 |
| | with Shift: wires off | 39 |
| Snare 2 | centre, under 0.6 | 40 |
| | ghost ring | 28 |
| | with Shift: wires off | 29 |
| Toms | the head (the shell: a medium stroke) | 41, 45, 47, 50 |
| Hi-hat | under 0.42: closed | 42 |
| | 0.42–0.74: half open | 26 |
| | beyond: open | 46 |
| Hi-hat pedal | a click: foot chick, harder toward the toe | 44 |
| | with Shift: foot splash | 24 |
| Bright ride | bell, under 0.3; bow | 53; 51 |
| Dark ride | bell, under 0.3; bow, 0.3–0.8; edge | 30; 59; 31 |
| Crashes 1, 2, 3 | anywhere | 49, 57, 32 |
| Chinas 1, 2 | anywhere | 52, 33 |
| Splash, accent bell, cowbell | anywhere | 55, 34, 56 |
| Any ride, crash, china, splash or the bell | with Alt or Ctrl: the hand on its set | 21, 22, 23 |

Dragging the hi-hat's pedal up and down (90 units for its whole travel), or
the wheel over it, sets Half Open. The script's pointer has one button, so
there is no right-click. Pieces glow and ripple with `energy`; the snares'
wires are drawn rattling with `wires1` and `wires2`; the hi-hat's pedal
stands at Half Open at rest and at `hatOpen` while it rings.

**Console** (y 476–720, charcoal slate). Left (x 20–610): seven tabs at
y 486, `KICK`, `SNARE`, `TOMS`, `HI-HAT`, `RIDE`, `CRASH`, `PERC`, each
with a lamp that follows its pieces, and under them the chosen group's
controls in emerald: a row of large knobs (radius 21, y 598), or for the
snares' ten two rows of five (radius 14, y 556 and 648). An output is a
name between two arrows: a click on its left or right half steps it, as do
a drag (14 units a step) and the wheel. Right, always there, with amber
knobs of radius 14: `KIT` (x 630–772: Humanize, Dynamics, Stick,
Sympathetic), `SPACE` (x 790–1022: five pills, `STUDIO`, `BOOTH`, `LIVE`,
`HALL`, `DRY`, at y 545, then Width, Mix, Decay) and `BUS` (x 1040–1180:
Tone, Punch, Glue, Output).

A knob drags vertically (200 units for its range, a fifth of that with
Shift), turns 2.5 % a notch with the wheel (a fifth with Shift) and resets
on a double-click. Bipolar ones (tunes, pans, Ride Bell, Tone) draw their
arc from the centre, with a dot there. Inactive ones (Tension with the
wires at 0; Mix and Decay with Dry) are drawn at 30 % and can still be set.

The readout's titles name each piece by its measured size (`KICK 18×18`,
`SNARE 14×5`, `SNARE 14×6`, `FLOOR TOM 14×14`, `LOW TOM 13"`, `MID TOM 12"`,
`HIGH TOM 10"`, `HI-HAT 14"`, `BRIGHT RIDE 20"`, `DARK RIDE 20"`,
`CRASH 18"`, `CRASH 20"`, `CRASH 16"`, `CHINA 20"`, `CHINA 18"`,
`SPLASH 8"`, `ACCENT BELL 6"`, `COWBELL`).

## 5. Closed-loop calibration and performance

**Closed loop.** Every one of the 68 layers was rendered through the built
plugin at Humanize 0 % and measured by the tool that measured the
recordings (`plugins/drumlin/fit/analyze.py`), against the library's mean
for that layer:

- Level: mean error −0.95 dB (the plugin's whole level is a choice, §2.2),
  1.16 dB RMS about that mean, worst −5.8 dB (the bright ride's bell).
- Balance against the first snare's hardest layer, plugin (library), dB:

  | | | | |
  |---|---|---|---|
  | kick −4.3 (−3.4) | snare 2 −0.6 (−1.7) | mid tom +5.2 (+4.9) | floor tom +1.2 (+0.5) |
  | closed hat −16.5 (−18.7) | open hat −7.9 (−8.2) | bright ride −17.1 (−17.2) | dark ride −19.4 (−19.8) |
  | ride edge −10.2 (−11.7) | crash 1 −11.5 (−11.0) | crash 2 −12.0 (−13.9) | crash 3 −19.1 (−19.4) |
  | china 1 −14.1 (−15.2) | china 2 −16.5 (−17.4) | splash −15.3 (−14.1) | accent bell −16.5 (−14.7) |
  | cowbell −4.8 (−5.2) | cross-stick −24.1 (−22.2) | bright ride's bell −23.7 (−19.2) | |

- Velocity span, softest to hardest layer, plugin (library), dB: kick
  13.9 (15.7), round beater 13.2 (15.0); snare 19.8 (20.2), wires off
  14.7 (15.1); snare 2 20.2 (19.3), wires off 11.0 (12.8); mid tom
  20.7 (20.7), floor tom 20.0 (21.0); closed hat 20.4 (19.0), open hat
  19.2 (16.5); bright ride 14.3 (13.3), dark ride 22.4 (21.7), its edge
  17.7 (16.0); crash 1 20.3 (21.2), crash 2 18.4 (16.9); splash
  24.4 (25.2); cowbell 26.5 (25.7).
- Stereo, RMS difference over the layers: level between channels 1.46 dB
  in the first 10 ms and 2.06 dB in the sustain; correlation 0.21 in the
  middle range and 0.16 in the high; early-to-late energy (C50) 1.85 dB.
- Pitch: kick 41.1–42.3 Hz (42.0–42.6), snare 205–216 Hz (207–220), floor
  tom 64.5–64.8 Hz (60.9–63.0), mid tom 134.9–135.0 Hz (134.9–136.3).
- Ring: the fit's ring penalty (§6) is at most 0.18 over the 68 layers (the
  round beater's hardest; every other at most 0.10), where under 1 means no
  partial stands out of its surroundings more than in the recordings.

**Humanize**, twelve strokes of each layer at 100 %, the spread (standard
deviation) the plugin gives against the library's round-robin takes:

| | kick | snare | tom | hi-hat | ride | crash | perc |
|---|---:|---:|---:|---:|---:|---:|---:|
| level, dB: plugin | 1.12 | 1.53 | 1.57 | 2.05 | 2.54 | 1.81 | 2.17 |
| level, dB: library | 1.03 | 1.82 | 1.48 | 1.91 | 2.48 | 1.40 | 1.60 |
| crest, dB: plugin | 0.29 | 0.58 | 0.54 | 0.80 | 1.15 | 0.71 | 1.08 |
| crest, dB: library | 0.26 | 0.54 | 0.41 | 0.91 | 1.35 | 0.67 | 1.06 |
| steady pitch, ct: plugin | 6.3 | 4.6 | 1.0 | | | | |
| steady pitch, ct: library | 4.78 | 8.0 | 1.11 | | | | |
| decay (20 dB), %: plugin | 5.4 | 6.4 | 2.8 | | | | |
| decay (20 dB), %: library | 6.1 | 9.4 | 3.2 | | | | |

The engine applies the library's spread exactly (§2.4). Every layer of a
piece draws the same twelve deviates, so twelve strokes sample a spread
only coarsely (the kick's twelve happen to be wide in pitch), and a snare's
pitch and decay are measured through its wires, which hide part of both.

**Performance** (Debug `build/dev`, this machine, with all ten cymbals on
the procedural Weyl-sheet and turbulent continuum engine). `clap-worstblock`
at 96 kHz in 128-frame blocks (1.333 ms) plays a keyboard's scenarios, which
on this kit are a mixture of pieces. The worst single block is 0.373 ms for
`chord4` (keys 28, 33, 38 and 43: both snares, a china and the floor tom at
once), 0.377 ms for `retrigger4` (the same again over their ring), 0.388 ms
for `chord6` (keys 48, 52 and 55 sound; its other three are silent), 0.743 ms
for `pedal16` (sixteen keys at once, of which 36 to 57 in threes sound:
eight pieces), 0.564 ms for `arp16` (the same in turn) and 0.501 ms for
`drag` (keys 28 to 43, 40 ms apart, all sounding): 28–29 % of the block for
chords and 56 % at worst, with no non-finite sample (in Release:
0.093–0.100 ms for chords, 0.130 ms / 9.7 % for `drag`, and 0.196 ms /
14.7 % for `pedal16`).

The release `Drumlin.clap` is 2,796,888 bytes on Linux.

**Limits.** The reference is one kit heard by one stereo pair, so there
are no close microphones: an extra output carries a piece's overhead
sound, dry, not a close one, and the kick is as low in the balance as a
pair overhead hears it. The low and high toms are derived from their
neighbours, not measured. Flams, rolls and buzz strokes are whatever
their single strokes add up to. Brushes, rim shots and positions across a
head are not modelled. Sympathetic resonance was measurable for three
pairs of drums only.

## 6. Fitting

`plugins/drumlin/fit` (its `README.md`; `plugins/FITTING.md` §2.2) builds
`drumlin-fit`, which holds a copy of the script's recipe model and of the
piece's renderer, and `analyze.py`, which measures a recording or a render.
Neither is part of the plugin, and the recordings stay outside the
repository.

- **Target.** One hit a file, stereo at 48 kHz, in dynamic layers of
  round-robin takes. The target of a layer is all of its takes, not one:
  what the takes share is the piece, and how they differ is Humanize's
  numbers (§2.4).
- **Search.** CMA-ES, in stages, since a piece has some 200 numbers and a
  search over all of them does not converge: a base from the measurements
  (the picked partials as modes, bands above them, the stereo measures, the
  layers' velocities); all layers of the piece's main stroke together, then
  its other strokes with the times held; the room, once, from the driest
  pieces; the piece's shared numbers over all of its targets; each layer
  alone against its own takes; the drums' answers to each other; and the
  hi-hat's nine pedal steps as one object, their decays made to grow step
  by step.
- **Score.** Nine base parts between a render and the takes: the hit (28
  bands in 6 ms frames), the body (44 bands from 25 Hz in 43 ms frames),
  the level's curve (8 ms windows every 2 ms, to 50 dB down), the waveform
  at the hit, the fine spectrum (23 Hz bins), the crest (5 ms), the stereo
  picture (level difference and correlation in three ranges), then the
  velocity and tone trends across a recipe's layers. Plated cymbals add
  five bronze-specific parts: `texture` (rank-sorted partial prominence per
  third of an octave from 300 Hz to 12 kHz), `tail` (late sustain from 2 s
  to window end), `attack` (four spans over the first 15 ms), `wash`
  (unweighted frames from 30 ms to 2 s capturing crash bloom), and
  `flutter` (third-octave level churn from 0.3 to 3.5 s). The total is the
  mean of hit, body, level, fine, crest and stereo, plus the ring penalty.
- **Ring penalty.** Fitted modes can add up to a pitch the recording does
  not have, which no band measure hears and every listener does. Over four
  spans of the ring (5–60 ms, 60–250 ms, 250 ms–1.5 s, 1.5–6 s), in spectra
  of up to 8192 points, each peak's height over its third-octave
  surroundings is compared with the recorded set for that layer (by bin on
  drums, and by prominence rank within each third of an octave via
  `ring rank` on plated cymbals so dense natural plate partials are judged
  by prominence distribution rather than exact bin coincidence). Under 1
  there is no ring; a fit passes up to 2.
- **Cymbal fit (`fit-cymbals`).** All ten cymbals (40 dynamic layers across
  hi-hat, rides, crashes, chinas, splash and accent bell) are fitted directly
  by `drumlin-fit fit-cymbals <oh_dir>`: measuring body/bell modes with
  per-piece frequency ceilings, cross-spectral stereo turns and mode bloom
  rise times (`riseMs`), decomposing each of the 28 logarithmic bands into
  Weyl-sheet sustain, turbulent continuum, fast attack bridge and physical
  bloom (4–140 ms) with per-band decay ownership across articulations, and
  running six closed-loop engine-in-the-loop refinement rounds over seven
  Hann-windowed spans: click (0–12 ms), transition (12–32 ms), mid
  (30–160 ms), late (0.2–1.5 s), tail (1.5–2.5 s), the part-open hat's fall
  (140–460 ms) and the onset (0–25 ms, which drives the attack of the bands
  below 500 Hz that 12 ms windows cannot tell apart). Every layer's
  per-band `decay` (except a hi-hat pedal step's loudest stroke, which owns
  its step's monotonic table) is fitted free against its base ring and
  retimed within 0.55–1.35× of it (0.3–1.35× on the hi-hat, at most 5 s, and
  the air's own limit above 15 kHz); body modes are kept only where they stand 12 dB over their
  ±1/6-octave surroundings in the layer's own late window (0.15–1.5 s);
  where the sheet alone overfills the click, the band's bloom (`beta`,
  `bloomMs`) grows. Each piece's noise high-pass (`hp`) is chosen against
  the recordings' 80–200 and 200–500 Hz over the onset and the transition,
  its `sheetDrift` against their 12–20 kHz coherence (150 ms–1.5 s, where
  that range is within 45 dB of the loudest band), and the foot splash's
  resting step (`hatSplashTo`) against its recording's fall.
- **Emit and check.** `drumlin-fit emit` and `fit-cymbals` write the recipe
  table that is pasted into the script; `sheet-check` verifies the IFFT
  overlap-add null test (−73.9 dB) and strictly passive decay to rest across
  all ten cymbals from 44.1 to 192 kHz, `cuts` verifies sample-for-sample
  block-split invariance across control ticks, and `bench` times it. The
  closed loop (§5) then measures the built plugin, not the fitter's
  renderer.

## 7. Tests

- `plugin.drumlin.response` (`plugins/drumlin/response.cmake`): no dsp.test
  problems with the default signals; keys 24 to 57 and 59 each peak between
  −45 and −3 dBFS and keys 21 to 23, 58 and 60 up are silent; the hardest
  stroke of the kick, the snare, the mid tom, the closed hat and a crash is
  at least 15 dB over the softest, and within 4 dB of it at Dynamics 0 %;
  the open hat rings at least 3 s, and under 1 s when the closed hat or the
  pedal follows 100 ms later; key 26 rings longer at each of Half Open 0,
  25, 50, 75 and 100 %; a crash rings under 1.2 s with the hand 150 ms in;
  the snare's centroid with its wires on is at least 1.5 times that with
  them off; Tune +7 st raises the kick's and the toms' pitch by 1.4 to 1.6
  times; a rack tom rings at least twice as long at Decay 200 % as at
  50 %; the hall rings longer than the studio and the studio no shorter
  than Dry, and the hall is less correlated than Dry; Width 0 % is mono
  (correlation ≥ 0.99) and 100 % is not (< 0.98); Kick Level at its
  minimum is silent; with Sympathetic at 0 %, the kick on `out1` leaves
  the main output silent in Dry and with its room alone in the studio.
- The checks every stock plugin has: catalog, smoke, reset, reset-stepped,
  blocks, state, semantic, unload, validator.
