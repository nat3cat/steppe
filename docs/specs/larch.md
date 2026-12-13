# Spec: Larch — the stock antique upright piano

**Status:** DSP and editor complete. Implemented: the synthesis engine,
its calibration, ten factory patches and the plugin's scaffolding (phase
2A); the drawn editor (§5), a saloon upright whose 88 keys play (phase 2B).
**Plugin:** `plugins/larch`, CLAP id `com.suppleaudio.larch`, instrument,
32 voices. A DSP script compiled natively (ADR-0047),
`plugins/larch/script/larch.cpp`. State tag `tusy` (derived from `Info.id`),
features `synthesizer`. No latency at any setting.

Larch is an old honky-tonk saloon upright (88 keys, A0 to C8) synthesized
from physics, with no samples. Each note is a bank of decaying partials at
the stiff string's inharmonic frequencies; the lowest six sound once per
unison string, a few cents apart, so the strings beat as a tired upright's
do, and each partial dies away in two stages (the double decay of coupled
unisons). The hammer's knock, a sympathetic harp, a coincident stereo pair
of microphones at the player's head and a small saloon (or a closer parlor)
room surround it. The curves are fitted to measurements of a recorded
antique upright piano (78 keys from G#0, one velocity, coincident stereo
microphones). Only equations and compact per-key tables come from the
measurement; no audio does.

## 1. Parameters

| Group | Key | Name | Range | Default | Notes |
|---|---|---|---|---|---|
| Piano | `hammer` | Hammer | 0–100 % | 50 % | The felt: tilt (h − 0.5)·6 dB per octave of partial number, contact time ×(1.3 − 0.6h), knock ±4.5 dB and its band ×(0.85 + 0.3h). 50 % is the measured piano. |
| Piano | `tone` | Tone | −6–6 dB | 0 dB | A tilt around 1 kHz for each new note on top of the +6 dB baseline tilt: `(tone + 6)·(0.75·tanh(0.9·log2(f/1 kHz)) + 0.25)` dB on each partial (normalised at Tone 0 dB). |
| Piano | `knock` | Knock | 0–200 % | 100 % | The hammer, key and keybed knock's amplitude. |
| Piano | `damper` | Damper | 0–100 % | 50 % | A released key's fall: 150 dB/s at 0 %, 67 at 50 %, 35 at 100 % (geometric between), ×0.75 at A0 to ×1.15 at F#6. No dampers above F#6 (MIDI 90). |
| Piano | `sympathetic` | Sympathetic | 0–100 % | 30 % | The harp's feed (below). |
| Character | `honky_tonk` | Honky-Tonk | 0–200 % | 100 % | Scales each key's measured unison offsets (and the shimmer of partials 7–12). 0 % merges the strings into one. |
| Character | `age` | Age | 0–100 % | 100 % | Blends the measured tuning (stretch and per-key drift) with a mild modern stretch (−14 ct at A0, 0 at A4, +14 ct at C8, no drift); scales B by 0.8 + 0.2·age and the jangle (A#5–A#6). |
| Character | `wobble` | Wobble | 0–100 % | 0 % | Pitch wander of ±4–8 ct at 0.18–0.45 Hz (per voice and global) plus a flutter; exactly nothing at 0. |
| Space | `space` | Space | Saloon, Parlor, Dry | Saloon | Keys `saloon`, `parlor`, `dry`. |
| Space | `space_mix` | Space Mix | 0–150 % | 100 % | The room against the direct sound (20 ms smoothing). Inactive with Dry. |
| Space | `space_decay` | Space Decay | 50–200 % | 100 % | Scales the room's decay times. Inactive with Dry. |
| Space | `width` | Width | 0–150 % | 100 % | Mid-side width of the pair (20 ms smoothing); 0 % is mono. |
| Space | `volume` | Volume | −48–12 dB | 0 dB | 20 ms smoothing; off at its minimum. |

What an editor shows (telemetry): `activeKeys` (88 floats, each key's level
0–1), `outLevel` (output peak, dB, falling back) and `roomLevel` (the room's
energy, 0–1).

Factory patches: Saloon Upright (the defaults), Small Parlor, Barroom
Ragtime, Dusty Waltz, Ghostly Attic, Mellow Felt, Tack Piano, Tuned Parlor,
Dry Studio Upright and Mono Honky-Tonk.

## 2. A voice

Each partial is a decaying complex phasor, z ← z·r·e^{jω} (one complex
multiply per sample, no sine calls); its imaginary part is the sound. A
voice holds two groups of up to 44 phasors, panned apart a little. Partials
above 0.45·fs are never made.

- **Tuning.** f1 = 440·2^((m − 69)/12 + c/1200) with c = age·(stretch(m) +
  drift(m)) + (1 − age)·modern(m). The measured stretch sags to −43 ct at A0,
  rises to +10 ct around F2–A2 and runs flat (−2..−7 ct) in the C5–A6
  treble; the drift is the measured per-key scatter (10.5 ct rms). Pitch
  bend is applied at the strike and as a series rotation of every phasor's
  step while it changes.
- **Inharmonicity.** f_n = n·f1·√(1 + B·n²) with the measured B(m) (2.2e-4
  at F2–A2, 9.3e-4 at A4, 3.9e-3 at C#6) times 0.8 + 0.2·age.
- **Unisons.** Monochord G#0–B0, bichord C1–B2, trichord C3–C8. Each key's
  measured string offsets (5–10 ct spread), times Honky-Tonk, are centred on
  the strings' seeded weights (0.6–1), so the note's pitch stays the
  measured one. Partials 1–6 have one phasor per string plus a prompt
  phasor; 7–12 a prompt phasor and one shimmering phasor (±shimmer·ht ct,
  alternating); 13 and up one phasor.
- **Two-stage decay.** Each partial's single slope comes from the measured
  per-key decay of partials 1–8, and above the eighth from the loss law a +
  b·(f/1 kHz)^1.4 scaled from the eighth. The prompt share decays at
  promptRatio(m)× that slope (3.0 at E2, 1.8 at C4, 1.35 at C6, 1.3 at C8);
  the aftersound share (afterShare(m): −7 dB to D3, −4.5 at E4, −12 at F5,
  −8 at F#6, −10 at C8) at 0.8× it, with each string ±25 % (seeded). From
  C2 the fundamental's prompt and aftersound rates and level are its own
  measured ones (+2.5 dB on the aftersound).
- **Jangle (A#5–A#6).** With Age above 0, a buzzing contact locks partials
  3–6 to exact multiples of one string's fundamental, 10 dB under them and
  1.5× slower to decay.
- **Excitation.** Partial levels follow the measured attack spectrum per
  key, the excitation slope, the strike point and the body (the strings
  carry the body's response in their levels), then the Hammer and Tone
  tilts and the velocity tilt 4·log2(v/100) dB per octave of partial
  number. Velocity: gain (v/100)^1.6 against the reference strike at 100
  (35 dB from velocity 10 to 127, plus the tilt). Partials more than 72 dB
  under the loudest are not made (48 dB once the voices hold more than 1320
  phasors between them).
- **Contact.** A raised-cosine rise of 4 ms (A0) to 0.8 ms (C8), ×(100/v)^0.3
  and ×(1.3 − 0.6·hammer).
- **Knock.** Uniform noise through a band-pass (Q 0.55) centred 300 Hz (A0)
  → 380 (A3) → 445 (A4) → 650 (A5) → 1030 (A6) → 2500 Hz (A7) (softened
  by `clamp(0.65 + 0.35·v/100, 0.5, 1.1)` with velocity), rising in 5 ms
  (bass) to 1 ms (treble) and falling at 300 dB/s, plus a 118 Hz thump 18
  dB under it (fading above C5). Its level runs −10 dB (A0) → +3 (A4) → −7
  (E5) → −6 (C6) → +4 dB (G#7) against the strike, scaled by 0.75 (−2.5 dB
  overall trim), ×knock, ×(v/100)^2.2 (steeper than the string's 1.6 so
  soft playing stays clean while matching the measured strike at v = 100).
  It goes through the body filters, not the strings'.
- **Pan.** Coincident microphones: no time difference, only level. The
  direct sound's interaural level difference (the measured +5.2 dB in the
  bass to −3.9 dB in the treble) falls with a 15 ms time constant towards
  the sustain's (the measured curve ± a seeded ±2 dB scatter), the two
  groups split apart by 1–2.2 dB (which way alternates by key). The second
  group reaches the right capsule rotated by 40–70° (by register), so the
  sustain's correlation falls to the measured 0.55–0.8.
- **Dampers.** A released key (or one held by the sustain pedal, which the
  runtime keeps from releasing) falls at the Damper rate; keys above F#6 ring
  on. A key struck again chokes its old voice at 250 dB/s. In the parlor,
  bass notes below D2 fade at 12 dB/s after 5 s (the shorter bass tails).
- **Wobble.** Every 32 frames: cents = wobble·(5 sin + 2.5 sin (per voice,
  0.18–0.45 Hz) + 1.6 sin (global drift) + 0.6 sin (flutter)), applied with
  bend as a step rotation (exact trig above 0.004 rad change, else a series).
- **Culling and stealing.** Every 32 frames each voice drops phasors under
  −100 dB at the output; above 1100 phasors across voices the threshold
  rises to −70 dB, so 24–32 sounding voices stay inside one block's budget.
  A stolen voice stops at once and what it was adding fades out in 3 ms.
  A voice ends once its last phasor and knock are gone or its output falls
  under −100 dB.

## 3. The stage

- **Sympathetic harp.** Twelve comb resonators tuned A1–G#2 (1.8 s decay,
  low-passed loops), fed by the strings at 0.004·sympathetic, open (50 ms)
  only while two or more voices ring undamped (a pedalled chord), held 50
  ms after, then cleared.
- **Body.** Knock and harp only: high-pass 2× at 148 Hz, low-pass 2× at
  2.63 kHz and peaks at 101, 300, 639 and 1128 Hz, then −4.5 dB.
- **Room (Saloon).** Input high-passed at 90 Hz; twelve early reflections
  at 2.8, 5.3, 6.6, 7.6, 10.9, 13.4, 16.5, 20.3, 24.6, 28.2, 34.6 and 43.8 ms
  (−4 to −15 dB, panned by level only, as a coincident pair hears them);
  then an eight-line Hadamard FDN (19.3–46.7 ms) with a per-line low shelf
  (240 Hz) and a 10 kHz low-pass, T60 1.3 s at low frequencies and 0.38 s
  mid, scaled by Space Decay, its two outputs orthogonal sums of the lines.
  Measured on an impulse: T20 0.85 s at 125 Hz, 0.59 s at 250 Hz, 0.33–0.45
  s at 0.5–4 kHz; DRR −5 to −2.5 dB above 125 Hz (−7 at 250 Hz).
- **Parlor.** ER ×0.6, decay ×0.6 (mid T60 about 0.23 s), wet ×0.5 (DRR +2
  to +2.5 dB on an impulse), width ×0.25, the right capsule's tilt (+3.5 dB
  low shelf at 70 Hz, +2.2 dB high shelf at 8 kHz), the shorter bass tails,
  and +2.9 dB of level so it plays as loud as the saloon.
- **Dry.** No room.
- **Width** (mid-side, after the room), the parlor's tilt, then a soft knee
  on the piano's own peaks (nothing changes up to −3 dBFS; beyond it the
  rare pile-up bends towards 0 dBFS), Volume with a −7 dB output trim to
  match the other stock instruments, and a safety curve that changes
  nothing up to +6 dBFS and bends beyond it towards +12 dBFS.
- **Level.** A single note at velocity 0.8 peaks at −13 to −18 dBFS
  (Saloon, A1 to C7); played ragtime runs at −25 to −26 dBFS RMS (loudest
  400 ms −21 dBFS), peaking below −7 dBFS.

## 4. Real-time and determinism

No allocation, locks or I/O in `process`: buffers are sized in `prepare`,
the per-key scatter (pan, split, string weights and decays, shimmer) is
dealt once from a fixed seed, and each voice's noise is seeded from its key
and velocity, so renders are deterministic and block-size invariant.
Control (pitch, damping, pan steps, culling) runs every 32 frames per voice.
The harp, body and room clear themselves after silence.

CPU (Debug `build/dev`, this machine): at 96 kHz in 128-frame blocks (1.33
ms), the worst single block is 0.35 ms for a six-note chord's strike and
0.63 ms for sixteen notes struck at once under the sustain pedal (0.57 ms
for sixteen arpeggiated). clap-bench (48 kHz): about 4.7 % of a core for
every saloon or parlor patch, 3.3 % for Dry Studio Upright.

## 5. The editor

1040 × 520, drawn entirely by the script (`draw()`, `pointer()`; no
framework controls), in the look of an antique saloon upright standing
against damask wallpaper rather than the other stock plugins' dark panels.
All drawing is procedural; no brand names: the lettering is `LARCH` on the
nameplate, `LARCH · ANTIQUE UPRIGHT`, the panel titles and the control
names.

- **Wallpaper** (behind the lid, y 0–58, and either side of the cabinet,
  x 0–14 and 1026–1040): saloon crimson with an ochre-gold damask, a
  lattice of ogee medallions each holding a fleur-de-lis with small
  rosettes between, rubbed and faded in places, darker towards the ceiling,
  shadowed by the piano.
- **Lid** (y 58–116): the walnut top with its rounded nose, the cornice
  face with two routed grooves, and a bead molding. On the left, the
  **plaque** (x 30–368, y 77–110): tarnished brass round a dark recess,
  showing the name and value of the knob under the pointer or being dragged
  (the parameter's own text: `HONKY-TONK  100 %`; `SPACE DECAY` in full),
  the room under the pointer on the selector (`SPACE  Parlor`, bright if
  chosen, dimmer if not), or the key under the pointer or held
  (`KEY  E4`, with `VEL 111` while held); at rest
  `LARCH · ANTIQUE UPRIGHT` and a sixteen-segment amber meter of
  `outLevel`, −48 to 0 dB. On the right, a brass **candlestick** with an
  ivory candle (its foot at x 950 on the lid) whose flame sways a step a
  repaint; its halo on the wallpaper and its light pooled on the lid grow
  with `roomLevel`.
- **Front** (y 116–330): the walnut front board between the cabinet's
  side posts, with three recessed panels in molded frames (light from the
  upper left), each a dark walnut field with carved corner scrolls and a
  gilt serif title between two gilt rules:
  - `PIANO` (x 46–344): Hammer, Tone, Knock (y 184); Damper and
    Sympathetic (y 264), with a carved fleur-de-lis between them.
  - `CHARACTER` (x 360–680): a riveted brass nameplate (x 432–608,
    y 156–196) engraved `LARCH` between filigree rules; below it Age, the
    larger Honky-Tonk knob (r 27) and Wobble.
  - `SPACE` (x 696–994): the `SALOON` · `PARLOR` · `DRY` selector, three
    pills in a brass rail (y 173–195), the chosen one lit ivory and amber
    (a click picks one); below it Space Mix, Decay, Width and Volume
    (y 264). Space Mix and Decay dim while Dry is chosen, as their
    `activeUnless` says (they still edit).
- **Knobs:** gilt ticks from 7 to 5 o'clock (a long centre tick on Tone)
  and a gilt arc to the value (from the centre on Tone), a fluted
  cast-brass bezel with tarnish in its flutes, a brass collar, a dark
  oiled-bronze cap and an ivory pointer, the name below in gold leaf. A
  knob drags vertically (200 units for its whole travel, Shift a fifth as
  far), turns 2.5 % a wheel notch (Shift a fifth), and returns to its
  default on a double click; the one under the pointer gets an amber ring
  and glow, and its value shows on the plaque.
- **Fallboard and keys:** the fallboard (y 330–360) with a brass lock
  escutcheon at its centre, the red felt (y 360–368), and all 88 keys from
  A0 (x 32–1008, y 368–490; 52 white keys 18.8 units wide, black keys
  78 long, set a little off their gaps as a piano's are), in aged ivory,
  each key yellowed its own way with the seam between head and tail, and
  worn matte ebony; C1–C7 labelled. A key sounding (`activeKeys` above
  0.01) or held by the mouse sits lower and glows candle-amber with its
  level, and the felt above it lights. The walnut arms stand either side
  and the key slip below.
- **Playing:** a click on a key plays it through `playNote()`, velocity
  0.25 at the felt to 1.0 at the front of the key; dragging releases it
  and plays the key under the pointer (a glissando); release ends it.

Editor state (hover, drag, the held key, the keys' layout worked out once,
the candle's sway) is the editor copy's own; it reads parameters and the
three shared values only.

## 6. Calibration

Every measured key (78, velocity 100 ≈ 0.79) rendered in the Saloon and
analysed by the same script as the recording, medians per register:

| | A0–B1 | C2–B2 | C3–B3 | C4–B4 | C5–B5 | C6–B6 | C7+ |
|---|---|---|---|---|---|---|---|
| RMS 0–300 ms, dB (peak 0) | −11.9 / −12.0 | −11.6 / −11.0 | −12.0 / −12.6 | −12.6 / −12.6 | −11.0 / −15.1 | −15.0 / −15.5 | −18.9 / −19.2 |
| Aftersound decay, dB/s | −3.3 / −2.5 | −3.6 / −2.7 | −4.6 / −4.6 | −5.6 / −4.2 | −9.2 / −8.2 | −24.9 / −13.4 | −56.0 / −57.0 |
| Direct ILD 3–12 kHz, dB | 4.5 / 4.9 | 2.9 / 3.5 | 0.3 / 1.0 | 0.5 / −0.6 | −1.2 / −1.8 | −2.9 / −3.2 | −3.0 / −3.8 |
| Sustain correlation | 0.72 / 0.82 | 0.63 / 0.69 | 0.62 / 0.53 | 0.82 / 0.71 | 0.82 / 0.67 | 0.74 / 0.88 | 0.58 / 0.60 |
| Knock against total, dB | – | – | – | −12.3 / −12.2 | −9.8 / −11.7 | −5.5 / −7.8 | −1.6 / −2.9 |
| Knock centroid, Hz | – | – | – | 486 / 445 | 752 / 653 | 1040 / 1031 | 1388 / 2025 |
| Fundamental beat, Hz | 0.7 / 5.5 | 0.4 / 1.0 | 0.5 / 0.7 | 1.2 / 1.2 | 2.0 / 2.2 | 4.8 / 7.0 | 12.7 / 17.8 |

(Larch / the recording.) Pitch against the recording per key: 3.0 ct rms,
median −0.1 ct; B: median ratio 1.03 below C6. Partial spectra (partials
1–16, attack and sustain) are within 3.1–5.2 dB rms through B5; above C6
the recording's upper partials sit at its noise floor. The C6–B6
aftersound median differs because the recording's treble decays are
single-stage and scattered (−10 to −51 dB/s per key). The bass's 10–90 %
rise is 27–34 ms against 16–20 ms in the recording (a later room
reflection adds a peak; dry, it is one period).

## 7. Tests

- `plugin.larch.response` (`plugins/stock/response/larch.py`): no dsp.test
  problems with the default signals; A4 heard within 437–445 Hz at Age 0
  and at least 2 Hz higher at Age 100; the spectral flux of a held A3 rises
  with Honky-Tonk 0/100/200 % and is steady at 0 %; a harder Hammer and
  more Tone raise C4's centroid by a third; the saloon rings longer after
  E5's key than the dry piano and the parlor, and the parlor is more
  correlated; D3 rings twice as long at Damper 100 % as at 0 %, and G6
  (undamped) three times as long as F6; Width 0 % is mono (correlation ≥
  0.99), 100 % and 150 % progressively wider; Volume at its minimum is
  silent.
- Shared stock checks (`plugins/stock/Tests.cmake`) covering stereo smoke,
  embedding, reset, reset-stepped, blocks, state, semantic conformance, Linux
  exports and unload, and validator.
