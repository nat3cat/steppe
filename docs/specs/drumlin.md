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

- **modes**, each a complex phasor `z ← z·r·e^{jω} + stroke`, for the
  shell's and the metal's steady partials. A drum or the cowbell has up to
  14, with a pitch that can bend down after a hard stroke and an optional
  two-stage early damping (`early`). A cymbal has a pool of 96 voices that
  its strokes' **bodies** ring in. A body is the clean modes of one
  recorded stroke (up to 48 of them, 40 bodies in all): each a frequency, a
  ring, a rise, a level, a place between the channels (`side`, radians from
  all left to all right, past the piece's own place) and the right
  channel's lead (`turn`). A stroke strikes its body's modes at once (a
  cymbal's modes have no contact pulse), each at a phase of the stroke's
  own; a mode that rises (`riseMs`) has its first step cancelled by a
  second, fast-decaying phasor. A voice is found by its frequency (bins of
  a quarter of a percent, eight places from a hash of the bin): a stroke of
  a mode that already rings adds to it, their rings and places blending by
  power, and with no place free the quietest of the eight is taken. A
  stroke between two recorded ones (two velocities, two hi-hat steps)
  strikes each one's body by its share;
- a **procedural Weyl-sheet and turbulent continuum** on all ten cymbals
  (hi-hat, both rides, crashes 1 to 3, chinas 1 and 2, splash and accent
  bell): up to 1,400 procedural damped bronze partials (`sheetModes`),
  drawn once at load from `sheetSeed`: 16 % of them log-spaced from 160 Hz
  to 3.2 kHz and the rest evenly to 19.2 kHz (constant modal density,
  *Weyl's law*), each 0.18 to 0.82 of the way across its cell, in one of
  six decay classes about its band's ring (`sheetQSpread`, ±0.26 in the
  logarithm), with a log-normal level clipped at two deviations and
  normalized within its band, a level difference of its own between the
  channels (1.8 dB deviation, ±4 dB at most) and a stereo turn of its own.
  A piece holds up to three **draws** of its sheet (`setDraw`: how many of
  the partials sound, taken evenly along the run, and how widely their
  levels spread), because its articulations were measured with different
  ones (ride 1: 1,024 at 5.5 dB, 1,152 at 5.2 dB and its bell's 1,024 at
  5.8 dB), and every layer names its own. The paired turbulent continuum
  is noise in the same 28 bands, its bins drawn afresh each frame with 0.3
  of the last frame's in them. Both are synthesized in the frequency domain
  via an inline 2048-point overlap-add radix-2 IFFT (scaling to 4096 at
  88.2/96 kHz and 8192 at 176.4/192 kHz, 512-sample hop at 48 kHz, 3-term
  minimum-sidelobe 6-bin kernel and Hann post-window, staggered across the
  cymbal slots to bound per-frame work).

  Nothing of this is shared between a piece's strokes but the sheet they
  ring. Each of a cymbal's 40 layers is one recording as measured (§6) and
  carries, for each of the 28 quarter-octave bands from 140 Hz to 20 kHz,
  its amounts (`fast`, `slow`, `turb`), its rings (`fastMs`, `slowMs`,
  `turbMs`), its level difference between the channels (`ild`) and its
  bloom (`bloomMs`, `beta`: the share that goes first into a reservoir that
  empties into the band over the bloom time), with its body and its draw
  (`setStrike`). A partial rings for its band's `slowMs` times its class
  (15 ms to 5 s), the continuum for `turbMs` (12 ms at least). A stroke
  between two layers, or between two hi-hat steps, lies between their
  numbers (amounts in dB, times linearly); a band that already rings takes
  the mean of its strokes' rings, each weighted by its power there.

  A zero-latency bridge carries the first milliseconds while the IFFT
  frame rises: per band and channel, white noise through a band-pass over
  exactly the band's edges (two complex one-pole sections, a second-order
  Butterworth band-pass, scaled to unit RMS in closed form and started in
  its steady state, so a band neither leaks into its neighbours nor fades
  in), under the envelope `sqrt(fast² + (sheet·B)²)`, where `fast` is the
  stroke's own attack falling by `fastMs`, `sheet` the level the band's
  partials and continuum hold, and `B = sqrt(1 − R²)` the complement of
  the frames' rise `R`, so bridge and frames always sum in power to the
  sheet's level. The envelope starts at the stroke with no ramp. A cymbal
  has no noise high-pass, lid, tip or channel delay: its two channels
  differ as its bands' `ild`, its partials' own differences and turns, and
  its modes' places do. On rides, `Ride Wash` scales the bow's sheet and
  continuum drive.

  How long a stroke rings decides how much of it the sheet makes. A frame
  of the sheet is 43 ms and a partial rings 15 ms at the least, so a closed
  hi-hat, most of it gone in 35 ms, is over before the sheet can shape it.
  Each layer therefore carries `sheetMix`, the share (in power) of every
  band's partials and continuum that its sheet rings, set by the fit from
  the recording's decay time alone (§6: 0 at 240 ms or less, 1 at 1250 ms
  or more, evenly between; 1 where a layer names none). The rest is the
  layer's **grain**: the same band-pass noise as the bridge, under the
  band's own amounts, rings (`slowMs` for the partials' share, 15 ms to
  5 s; `turbMs` for the continuum's, 12 ms at least), reservoir, pedal law,
  Tightness and hand, stepped every control tick. A grain's energy arrives
  through its group's swell (`setBloom`: a raised cosine of the attack's
  and of the body's, 0 to 40 ms, delivered in power), its two channels
  share the part of their noise the recording's do (`common`, each group:
  each channel's noise mixed into the other's by half the angle whose sine
  that share is, the bridge counting as unshared), and the stroke may open
  with the stick's click (`click`: the attack of the bands from 11.6 kHz
  up that many times over at the first sample, back within one tick). The
  sheet's and the grain's shares add in power, so a stroke between two
  layers or two pedal steps has a `sheetMix` between theirs and nothing
  switches; a stroke with `sheetMix` 1 is computed exactly as without any
  of this, and one with 0 never starts its sheet or its bridge (no IFFT
  work). A band stays awake until the swells of a stroke that brought it
  grain are through, however little their first ticks hold. On this kit
  the closed hat and the chick are 0, the hat's first four half-open steps
  0.05 to 0.73, and every other cymbal stroke 1.

  Noise alone has no pitch, and a struck closed hat has: two or three
  dozen damped partials from a few hundred Hz to 16 kHz, each ringing 15
  to 60 ms. A layer with `sheetMix` under 1 therefore carries those
  **lines** in its body, after the body's own modes and by the same
  means (§6 step 4), at the share (1 − `sheetMix`, in power) of what the
  recording holds of them, and its bands hold only what is left. A layer
  with `sheetMix` 1 has none, and plays as it did;
- up to 22 **bands** of noise on drums and the cowbell, each a two-pole
  resonator over white noise with fast and slow envelopes, for drum heads
  and snare wires;
- a **lid** on drums and cowbell, a fourth-order Butterworth low-pass that
  each stroke opens to the top (20 kHz or 0.45 of the rate) and that closes
  to the piece's fitted frequency with its fitted time; and an **air push**,
  a single low pulse at the stroke.

Modes above 0.45 of the rate are left out, and the noise's level is scaled
by the square root of the rate, so the spectrum below 20 kHz is the same at
every rate. The two channels come from each part of the spectrum (below
300 Hz, to 3 kHz, above) with its own fitted level difference and
correlation on drums, and from each band and partial on cymbals (above).
Pan is constant-power with unity at the centre, clamped to ±100 %.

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
side of the pedal, and rings exactly as those recordings do for as long as
the pedal stays where it was struck. The step tables (`hatSlow`, `hatTurb`,
`hatFast`, `hatModeMs`: each step's hard stroke's rings, made to grow from
closed to open) are the pedal's law only: when the pedal moves, each band
of the Weyl sheet, of the continuum and of the attack, and every ringing
mode, has its ring multiplied by the table's value at the new place over
its value at the place it was struck (or last counted from), so closing
the pedal chokes an open hat as a foot does, with the closing's own sound
when key 44 does it, and opening it again gives the ring back. The foot
splash (key 24) opens the pedal and plays its own recording's layer, which
rings shorter than a stick on the open hat because the recorded foot let
the cymbals back together; the pedal stays open until a later key or
pedal move. Key 54 is a light tip wherever the pedal is, without moving
it.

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
for that layer. (The cymbals' figures here were measured before their
layers were fitted one recording each, §6, and have not been measured
again; `fit-cymbals` reports the present fit's own: each layer's bands
within 2.4 to 5.7 dB RMS of its recording over the fit's windows, and the
eleven layers fitted in time, §6, within 2.6 to 4.6 dB RMS of theirs
there.)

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
on this kit are a mixture of pieces. The worst single block is 0.411 ms for
`chord4` (keys 28, 33, 38 and 43: both snares, a china and the floor tom at
once), 0.415 ms for `retrigger4` (the same again over their ring), 0.460 ms
for `chord6` (keys 48, 52 and 55 sound; its other three are silent), 0.847 ms
for `pedal16` (sixteen keys at once, of which 36 to 57 in threes sound:
eight pieces), 0.615 ms for `arp16` (the same in turn) and 0.541 ms for
`drag` (keys 28 to 43, 40 ms apart, all sounding): 31–35 % of the block for
chords and 64 % at worst, with no non-finite sample (in Release, measured
again since the short hi-hat strokes left the sheet: 0.107–0.120 ms for
chords, 0.137 ms / 10.3 % for `drag`, and 0.168 ms / 12.6 % for `pedal16`,
whose closed hat no longer starts an IFFT frame).

The release `Drumlin.clap` is 2,939,808 bytes on Linux.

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
  hi-hat, rides, crashes, chinas, splash and accent bell) are fitted by
  `drumlin-fit fit-cymbals <oh_dir>`, one layer at a time and each from one
  recording, the layer's first take (`<name>_1.wav`), from 48 frames before
  its onset (the first frame over 5 % of its peak) for at most 2.8 s. No
  takes are averaged, no table is shared between a piece's layers, nothing
  is refined against a render and the room plays no part: a layer is what
  its recording measures, in closed form.
  1. *Body.* The lines of the spectrum (80 ms to 1.4 s; 8 to 280 ms for the
     closed hat and the chick) that stand 12 dB (13) over the median about
     them, the strongest first and none too near another, up to the
     articulation's count and ceiling (16 to 48 modes, 1.6 to 10 kHz); each
     measured in five windows (four) for its ring, whether it rises, its
     two channels and the right one's lead. No band may give its modes more
     than 0.72 of what it holds in any of four spans of windows.
  2. *Bands.* The 28 bands' power in ten windows (0 to 2.6 s; eight to
     650 ms for the short sounds), less 0.9 of the body's and never under
     0.05 of the recording's. How peaky each band's spectrum is, early and
     later (its 95th percentile over its median), sets the continuum's
     share of the band and how long it rings against the partials. Then
     partials and continuum are fitted together to the band's power over
     time, on a grid of 28 rings about a first estimate, with the bloom
     where the band peaks late; what the first two windows hold over that
     is the stroke's fast attack; the channels' level difference is the
     band's over the second to the seventh window, within ±3.5 dB. A band with a single
     window above its floor keeps its first estimate and stays under what
     was measured.
  3. *Decay time.* The layer's `sheetMix` is read off its recording's
     decay time: from 48 frames before the onset, the time after which what
     is left of the energy (both channels, every frequency; Schroeder's
     backward integral) is 40 dB under the whole, the recording's own floor
     (its quietest 20 ms after the onset) taken off first and the integral
     stopped at the first 20 ms after the loudest that are within 6 dB of
     it. `sheetMix = clamp((decay − 240 ms) / (1250 ms − 240 ms), 0, 1)`:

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

     No articulation is named: another kit's strokes fall where their
     decay times put them. The default Half Open (45 %: 0.4 of step 3 and
     0.6 of step 4) plays 0.51 (soft) to 0.64 (hard) through its sheet.
  4. *Lines and time.* A layer with `sheetMix` under 1 is measured again
     where it is heard. First its lines. Each group of bands (low, mid,
     high) has an onset time: how long its power (Hann windows of 1024,
     256 and 128 frames, 8 apart) takes to come within 6 dB of its loudest
     in the first 80 ms. A group that takes more than 6 ms was not struck
     (plates meeting, a pedal) and gets no lines. In the others, the
     spectrum of the stroke's first half decay time (60 to 500 ms, from
     1 ms after the onset, under a Hann window) is searched from 150 Hz to
     16 kHz for peaks standing 9 dB over the median within 5 % (80 Hz at
     least) of them, strongest first, none within 0.5 % of a mode or line
     already there, until the body is full (48). A line's ring is a line
     through its level in that span moved later by 0, ¼, ½, 1, 2 and 4 of
     its length (the spans it stands over its surroundings in, within
     30 dB of the first), never longer than what the later spans hold
     allows, 15 ms to 0.35 s (longer in proportion for a decay time over
     210 ms). Its rise (1.5 to 30 ms, no shorter than 1.45 of its group's
     onset time) is the one that gives the ratio the recording has
     between the line under the Hann window and under one falling from
     the onset: these partials are not there at the stick, they come up
     over 10 to 30 ms. Its level is what the Hann span holds of it, times
     √(1 − `sheetMix`). Steps 1 and 2 are then made again with the lines
     in the body (so the bands give up the lines' power, and no band's
     modes pass 0.72 of it, counted in the first windows as well); the
     hi-hat's pedal law keeps the rings of the first pass, and modes of
     `sheetMix` 1 layers pool as if no lines existed. On this kit: 28 and
     15 lines on the closed hat (soft, hard: 197 Hz to 15.6 kHz), 24 to
     37 on the first four half-open steps (1.3 to 15.6 kHz), none on the
     chick (onsets 7 to 15 ms).

     Then its noise in time: each band's power under Hann windows as short as its width
     allows (128 frames above 6 kHz to 2048 below 700 Hz, an eighth of a
     window apart, over 2.2 decay times), against the engine's own envelope
     for the band, tick by tick, under the same windows, beside the
     body's modes and lines as they play; the difference in dB, the earlier frames the more, down to 50 dB under the band's
     loudest. Fitted: each group's two swells (0 to 40 ms, taken only where
     worth their length, and the attack's no longer than three times the
     group's onset time, so a stick's attack is there at once and a
     chick's still swells over 22 to 30 ms), each band's attack (amount, 1.5 to 28 ms decay)
     and body (level, and rings 0.5 to 2 times those of step 2); and in the
     measure the stroke is noise, the partials' amount against the
     continuum's (±24 dB at `sheetMix` 0), the continuum's ring against the
     partials' (to 0.3) and both rings longer (to four times). `common` is
     the two channels' spectral correlation in each group over the stroke
     (0.73 to 0.95 here). `click` is measured above 11.6 kHz: the
     recording's loudest third of a millisecond in its first two against
     the fit's loudest tick; past 4 dB it is a click, what is over 2 dB is
     its power, and the attack there gives up as much energy.
  5. *Level.* The layer as the engine plays it, dry, is set as loud as its
     recording over their first 1.5 s.
  The hi-hat, the foot splash, the bells and the chinas are measured with a
  first window that is flat for its first third (so the onset is not
  windowed away) and with a continuum that may ring nearly as long as the
  partials; the crashes, the rides' bows and edge, the splash and the open
  hat with Hann windows throughout. A piece's layers keep their own bodies;
  modes of different layers within 0.15 % (1 Hz at least) of each other are
  given the loudest one's frequency, so they share a voice. The hi-hat's
  step tables are each step's hard stroke's rings as its windows measured
  them (step 2), made to rise from closed to open. `fit-cymbals` reports,
  per layer, the engine's dry render against the recording (the bands' RMS
  difference over the fit's windows), its decay time and `sheetMix`, and
  what step 4 found;
  `--renders <dir>` writes both as WAVs and `--verbose 1` every fitted
  number.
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
  the open hat rings at least 3 s,
  and under 1 s when the closed hat or the pedal follows 100 ms later; the
  foot splash rings at least 1.5 s less than the open hat, and at least
  1.5 s longer with a tip (key 54) 20 ms after it; key 26 rings longer at
  each of Half Open 0,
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
