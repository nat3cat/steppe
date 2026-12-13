# Spec: Spruce — the stock modern concert grand piano

**Status:** DSP and editor complete. Implemented: the synthesis engine,
its closed-loop calibration, ten factory patches, the plugin's scaffolding
(phase 2A) and the drawn editor with its playable 88-key keyboard (§5,
phase 2B).
**Plugin:** `plugins/spruce`, CLAP id `com.suppleaudio.spruce`, instrument,
32 voices. A DSP script compiled natively (ADR-0047),
`plugins/spruce/script/spruce.cpp`. State tag `pbno` (derived from `Info.id`),
features `synthesizer`. No latency at any setting (1×, no oversampling).

Spruce is a modern concert grand piano (88 keys, A0 to C8) synthesized from
physics, with no samples and no impulse responses. Each note is a bank of
decaying partials at the stiff string's inharmonic frequencies; the lowest
four sound once per unison string, a cent or two apart, so the strings beat
gently, and each partial dies away in two stages (the double decay of
coupled unisons). Felt hammers brighten with the strike across sixteen
measured strike strengths. The action's thump and release thud, the
undamped top strings' duplex shimmer, a sympathetic harp, the lid, a spaced
stereo pair close over the strings, and a studio, a concert hall or a close
room surround it. The curves are fitted to measurements of a recorded
modern concert grand (30 keys from A0 every minor third, sixteen velocity
layers, a spaced stereo pair, in a medium studio). Only equations and
compact per-key tables come from the measurement; no audio does.

## 1. Parameters

| Group | Key | Name | Range | Default | Notes |
|---|---|---|---|---|---|
| Piano | `lid` | Lid | 0–100 % | 100 % | With c = 1 − lid: a high shelf of −8·c^1.2 dB at (1500 − 300c) Hz, a dip of (−3c + c²) dB at 650 Hz (Q 0.8), the pair's side signal ×(1 − 0.4c) and the early reflections −6c dB. |
| Piano | `hammer` | Hammer | 0–100 % | 50 % | With h = 2·(hammer − 0.5): shifts every strike's brightening corner by 1.6h octaves (h < 0) or 1.3h (h > 0), and for h > 0 lifts partials above 700 Hz by 3.5h dB an octave (at most 12 dB). 50 % is the measured voicing. |
| Piano | `dynamics` | Dynamics | 0–200 % | 100 % | Scales the strike's level re the hardest (the per-key, per-layer table, dB) by dynamics. 0 % makes every strike as loud; brightness still follows the strike. |
| Piano | `tone` | Tone | −6–6 dB | 0 dB | A tilt for each new note: tone·tanh(0.7·log2(f / 800 Hz)) dB on each partial. |
| Piano | `damper` | Damper | 40–200 % | 100 % | A released key: the fast share falls at 45/x dB/s, the residual at 11/x dB/s for 1.2x s and 30/x dB/s after (x = damper), the upper partials 8/x dB/s per kHz faster; all come on over 4 ms. No dampers from F6 (MIDI 89) up. |
| Piano | `action` | Action | 0–200 % | 100 % | The strike's thump (band noise and a low body mode) and the release thud. |
| Strings | `unison` | Unison | 0–250 % | 100 % | Scales each key's unison split (1.2 × the measured split × a per-key ±25 % scatter). 0 % is one pitch. |
| Strings | `sympathetic` | Sympathetic | 0–100 % | 50 % | The harp's feed (§3). |
| Strings | `duplex` | Duplex | 0–100 % | 50 % | The duplex resonances' level: 50 % is the measured −35..−75 dB. |
| Strings | `character` | Character | 0–300 % | 100 % | Scales each key's tuning scatter (1.8 ct rms at 100 %, up to 5.4 ct); above 150 % a slow drift of up to ±1.5 ct (two sines at 0.12–0.22 and 0.23–0.35 Hz per voice). |
| Strings | `stretch` | Stretch | 0–150 % | 100 % | Scales the measured smooth Railsback stretch (−25 ct at A0, 0 near F4, +17.5 ct at C7, +54 ct at C8 on the curve; the recording's mistuned C8, +90 ct, is left out). |
| Space | `space` | Space | Studio, Concert Hall, Close, Dry | Studio | Keys `studio`, `hall`, `close`, `dry`. |
| Space | `space_mix` | Space Mix | 0–150 % | 100 % | The room against the direct sound (20 ms smoothing). Inactive with Dry. |
| Space | `space_decay` | Space Decay | 50–200 % | 100 % | Scales the room's decay times. Inactive with Dry. |
| Space | `width` | Width | 0–150 % | 100 % | Mid-side width of the pair (20 ms smoothing); 0 % is mono. |
| Space | `volume` | Volume | −48–12 dB | 0 dB | 20 ms smoothing; off at its minimum. |

Factory patches: Concert Grand (the defaults), Intimate Felt, Recital Hall,
Pop Bright, Cinematic Wide, Warm Lounge, Close Studio, Solo Ballad, Vintage
Detuned and Dry Grand (the settings are in the script's
`factoryPatches`).

Telemetry for the editor: `activeKeys` (88 levels, 0..1), `outLevel` (dBFS)
and `harpLevel` (the duplex and harp energy, 0..1).

## 2. A voice

Each partial is a decaying complex phasor, z ← z·r·e^{jω} (one complex
multiply per sample, no sine calls); its imaginary part is the sound at the
left microphone. A voice holds two groups of up to 56 phasors: group A
reaches the right microphone in phase (78 % of partials below 250 Hz, 12 %
to 4 kHz, 30 % above), group B turned by a per-key 70–110°, so the pair is
correlated in the bass and nearly uncorrelated above, as a spaced pair is.
Partials above 0.45·fs (or 18 kHz) are never made.

- **Strike strength.** The velocity is placed between the sixteen measured
  layers' centre velocities; below the softest, the level falls a further
  26·log10(v/v1) dB and the corner a further octave per halving.
- **Tuning.** f1 = 440·2^((m − 69)/12 + c/1200), c = stretch·S(m) +
  character·scatter(m): S is the smooth measured stretch, the scatter each
  key's measured residual (seeded where unmeasured; 1.8 ct rms). Partials
  sit at n·f1·√((1 + Bn²)/(1 + B)), B(m) log-interpolated from the measured
  2.4e-4 (A0) to 4e-3 (C8). Pitch bend and the drift are a series rotation
  of every phasor every 32 frames.
- **Spectrum.** The level of partial n at strike v: the measured attack
  spectrum of the hardest layer at the two anchor keys either side (a blend
  of each key's own recording and the register's smooth curve), plus the
  felt's roll-off D(f) = −6 dB·(f / f6(v, m))^p(m) re the hardest, p 1.5 to
  B4 falling to 1.0 at C6, f6 per anchor and layer (interpolated in log Hz),
  Hammer's shift D' = hs·(D + D16) − D16 with hs = 2^(−octaves·p) and D16
  the hardest's virtual corner (1.15·f6 of layer 15), Tone and Hammer's
  lift. Partials more than 60 dB under the note's strongest are left out
  (40 dB under when more than 840 phasors already sound).
- **Level.** kOut × the key's unit-energy normalisation × the per-key,
  per-layer level re the hardest × Dynamics × a balanced key contour
  (−1 dB at A0, 0 from C3 to C6, −3 dB at C8).
- **Strings and decay.** Each partial is a prompt phasor (share 1 − s at
  the prompt rate) and an aftersound (share s at the aftersound rate); the
  rates and share come from a 10 × 11 grid over key and octave of
  frequency (bilinear), fitted to the recording's per-partial two-stage
  decays and window levels and then calibrated closed-loop on the rendered
  broadband envelope (§6). Partials 1–4 play the aftersound once per unison
  string (1 string to C#1, 2 to C#2, 3 above), offset by the split, weighted
  and decaying by per-key scatter; partials 5–12 are a pair (the prompt and
  one aftersound ±0.35 split off it); partials 13 and up are one phasor at
  the rate that meets the two stages' level at 0.4 s.
- **Contact.** A raised-cosine rise of 0.6/f6 (0.4–4 ms) on every phasor;
  the left channel starts after the treble's ITD.
- **Dampers, choke and steal.** Released: two gains (the fast share and the
  residual, −18 dB) fall at Damper's rates; the upper partials get their
  extra loss once. A key struck again while sounding chokes its old voice at
  250 dB/s over 3 ms. A stolen voice's last 3 ms play out backwards under a
  half-cosine fade, so a steal never clicks.
- **Culling.** Every 32 frames a phasor below the voice's threshold
  (−96 dB at the output, set at the strike so it never depends on the block
  size) is dropped; a voice with none left ends.
- **Action.** At the strike: band noise at the key's centre (95 Hz to C4,
  rising to 1.2 kHz at C8, level −34 dB in the bass to −7 dB in the top re
  the strongest partial, ±4 dB with Hammer) through the body chain, a low
  thump and a tick past it. At the release: a two-hump thud (22 ms then
  45 ms bumps, 320 ms long) through a 105 Hz band, −38 dB × kOut with the
  −3 dB chord trim. Both × Action.
- **Pan and ITD.** The voice's level difference moves from the direct
  sound's (the measured 3–12 kHz ILD in the first 3 ms, L louder in the
  bass, R in the treble) to the sustain's (plus a per-key scatter) in about
  25 ms. From D#6 up the treble reaches the right microphone 0.71–1.0 ms
  first (scaled by Width up to 100 %).

## 3. The stage

- **Duplex.** Sixteen resonances at 1276–3571 Hz, at the measured
  −33.6..−66.4 dB re a note's strongest partial (×2·duplex), each kicked at
  every strike and decaying at 18–30 dB/s; alternate ones lean right.
- **Sympathetic harp.** Twelve open strings (C2–B2, at the stretch less
  8 ct) as combs with a 2.5 kHz low-pass and an 8 s decay, fed by the strings
  (0.0012·sympathetic) while two or more keys ring undamped in the same
  frame (`undampedAt`, per sample: held keys, pedalled keys and the
  undamped top), opening and closing over 50 ms.
- **Body.** The action and the harp pass a body chain: high-pass 99 Hz,
  low-pass 2 kHz and peaks at 119, 374, 599, 1190 and 1661 Hz, then −3 dB.
- **Lid.** Shelf, dip and narrowing as in §1, on the direct sound and the
  early reflections.
- **Room.** Twelve early reflections per side (3.3–38 ms, −14..−22 dB
  against the direct sound in the studio, alternate signs, a little apart
  left and right; the hall's three times as far apart and 2 dB quieter, the
  close room's 8 dB quieter) and an 8-line Hadamard feedback network (lines
  23–53 ms, ×1.7 in the hall, ×0.75 in the close room) with a low shelf and
  a low-pass in each line. Decay by construction: Studio 0.8 s mid and
  1.1 s at 125 Hz, Concert Hall 2.2 s (2.8 s), Close 0.5 s (0.7 s), all ×
  Space Decay. Wet level: Studio 0.8, Hall 1.1, Close 0.45, Dry none. Every
  delay is a power-of-2 integer ring.
- **Width, Volume and the guards.** Mid-side width (× the lid's narrowing),
  then a soft knee (unchanged to −2.5 dBFS, bending toward 0 dBFS), Volume
  with a −6 dB output trim to match the other stock instruments, and a
  safety ceiling (unchanged to +6 dBFS).

## 4. Real-time and determinism

No allocation, locks or I/O in `process`: buffers are sized in `prepare`,
the per-key scatter (split, string weights and decays, pan, turn) is dealt
once from a fixed seed, and each voice's noise is seeded from its key, so
renders are deterministic and block-size invariant (startVoice-time state
such as the phasor count and the cull threshold never depends on where a
block splits). Control (pitch, damping, pan steps, culling) runs every 32
frames per voice. The harp, duplex, body and room stop computing after
silence.

CPU (Debug `build/dev`, this machine): at 96 kHz in 128-frame blocks
(1.33 ms) the worst single block is 0.29 ms for a four-note chord's strike,
0.28 ms for six, 0.43 ms for four keys retriggered, 0.54 ms for sixteen
notes struck at once under the sustain pedal and 0.51 ms for sixteen
arpeggiated (0.64 ms for the drag scenario). clap-bench (48 kHz): 5.8–6.2 %
of a core for every patch with a room (19.2 refs mean over the ten factory
patches), 3.5 % for Dry Grand.

## 5. The editor

1100 × 560, drawn entirely by the script (`draw()`, `pointer()`; no
framework controls): an open concert grand seen from the bench, against
pleated ivory studio curtains, in black lacquer, champagne gold and crimson
felt rather than the other stock plugins' dark panels or Larch's walnut and
damask. All drawing is procedural; no brand names: the lettering is
`SPRUCE` on the fallboard, `SPRUCE · CONCERT GRAND` on the music desk, the
section titles and the control names.

- **Studio:** warm ivory curtains fill the background, with soft vertical
  pleats, a gathered shadow along their heading, the studio light from
  above and darker corners; a strip of honey wood floor runs along the
  bottom (y 538–560), with the piano's shadow pooled on it.
- **Lid and stick:** the raised lid's underside in black lacquer above the
  far rim (hinged along it, x 64–900), its top edge lined in champagne
  gold, a long brass hinge, the studio light along it, the harp's strings
  and warm glow mirrored faintly in it, and its shadow on the curtains. A
  black stick with a brass cup stands on the bent side and holds it. The
  lid's rise follows Lid (14 units at 0 %, 84 at 100 %); the stick fades
  as Lid falls below about 33 % and is gone below 8 %, and the harp is
  shaded more as the lid comes down (still legible at 0 %).
- **Harp** (inside the rim, y 104–214): the honey spruce soundboard with
  its fine grain and long bridge; the champagne-gold plate (the hitch-pin
  rail along the far edge and the bent side, five braces, webs with three
  soundholes under the bass and four under the treble, and the front bar
  over two staggered rows of steel tuning pins), with its shadow on the
  board; silver treble strings in unison triples and copper-wound bass
  strings crossing over them; and crimson felt woven through the strings
  along the hitch pins and across the front of the treble. The rim's
  inner wall is wood, its outer edge lacquer lit along the top. As
  `harpLevel` rises, the strings brighten, champagne light blooms over the
  plate and soundboard, glints catch along the strings, and the lid's
  underside reflects the glow.
- **Music desk** (x 360–740, y 146–214): black lacquer with an arched top,
  a champagne hairline and a ledge. It shows `SPRUCE · CONCERT GRAND`;
  below it the name and value of the knob under the pointer or being
  dragged (the parameter's own text: `SYMPATHETIC  50 %`; `SPACE DECAY` in
  full; `NO ROOM` between them while Dry dims the control), the room under
  the pointer on the selector (`SPACE  Concert Hall`, bright if chosen,
  dimmer if not), or the key under the pointer or held (`KEY  E4`, with
  `VEL 111` while held); at rest, quietly, `ROOM` with the chosen room and
  `LID` with its value. Under that, a 32-segment meter of `outLevel`,
  −60 to 0 dBFS, amber rising to champagne with its top two segments
  warmer.
- **Deck** (x 24–1076, y 224–346): satin ebony, finely brushed, framed by
  a champagne hairline, with three sections divided by gold rules, each
  titled between two rules:
  - `PIANO` (x 30–410): Lid, Hammer, Dynamics, Tone, Damper, Action.
  - `STRINGS` (x 418–733): Unison, Sympathetic, Duplex, Character,
    Stretch.
  - `SPACE` (x 741–1070): the `STUDIO` · `HALL` · `CLOSE` · `DRY`
    selector, four pills stacked in a recess (x 750–818, y 252–332), the
    chosen one lit champagne (a click picks one); then Space Mix, Decay,
    Width and Volume. Space Mix and Decay dim while Dry is chosen, as
    their `activeUnless` says (they still edit).
- **Knobs** (r 18, centres at y 280): a dark track from 7 to 5 o'clock
  with a champagne arc to the value (from the centre on Tone, which has a
  centre dot), a knurled satin-black skirt, a brushed-gold collar, a satin
  black cap and a champagne pointer; the name below and the value under
  it. A knob drags vertically (200 units for its whole travel, Shift a
  fifth as far), turns 2.5 % a wheel notch (Shift a fifth), and returns
  to its default on a double click; the one under the pointer gets a
  bright ring and glow, and its value shows on the music desk.
- **Fallboard and keys:** the lacquered fallboard (y 350–376) with
  `SPRUCE` inlaid in gold serif capitals between gold rules, the crimson
  felt (y 376–383), and all 88 keys from A0 (x 40–1060, y 383–517; 52
  white keys 19.6 units wide, black keys 86 long, set a little off their
  gaps as a piano's are), in bright ivory with rounded lips and satin
  ebony; C1–C7 labelled. A key sounding (`activeKeys` above 0.01) or held
  by the mouse sits lower and glows champagne gold with its level, and the
  felt above it lights. Lacquered cheek blocks stand either side and the
  key slip below.
- **Playing:** a click on a key plays it through `playNote()`, velocity
  0.25 at the felt to 1.0 at the front of the key; dragging releases it
  and plays the key under the pointer (a glissando); release ends it.

Editor state (hover, drag, the held key, the keys' layout worked out once)
is the editor copy's own; it reads parameters and the three shared values
only.

## 6. Calibration

Rendered at the 29 measured keys A0–A7 (C8's recording is defective) and
layers 1, 4, 8, 12 and 16 (at each layer's centre velocity), analysed by
the same script as the recording; sim against recording, per register:

| Register | Pitch, ct rms | B, median ratio | Level by layer (v1/4/8/12 re v16), dB rms | f6 at v1 / v8, median ratio | Attack spectrum v16, dB rms (Dry / Studio) | Envelope 0.25–5 s, dB rms | Direct ILD, dB rms | Sustain correlation, mean |
|---|---|---|---|---|---|---|---|---|
| A0–B2 (MIDI 21–47) | 0.95 | 1.01 | 0.25 | 1.02 / 1.02 | 2.6 / 4.7 | 4.0 | 3.6 | 0.65 / 0.45 |
| C3–B4 (MIDI 48–71) | 0.23 | 0.99 | 0.26 | 1.05 / 0.92 | 1.6 / 3.3 | 3.8 | 3.2 | 0.06 / 0.24 |
| MIDI 72–95 (fifth and sixth octaves) | 0.34 | 0.99 | 0.47 | 1.34 / 0.88 | 3.4 / 6.5 | 3.8 (to B5) | 3.6 | 0.37 / −0.17 |
| C7–A7 (MIDI 96–105) | 3.33 | 0.77 | 0.78 | – / 1.52 | 2.3 / 3.3 | – | 7.2 | −0.04 / 0.10 |
| All | 1.36 | 1.00 | 0.43 | 1.06 / 1.01 | 2.6 / 4.8 | 3.9 | 4.2 | 0.31 / 0.17 |

The softest layer's level re the hardest (A-weighted, 0–500 ms), Spruce /
recording: A0 −26.5 / −26.5, C2 −27.4 / −27.4, C4 −19.0 / −19.0, A4
−21.2 / −21.2, C6 −23.2 / −23.1, C7 −29.6 / −29.6 dB. Across all keys the
sustain correlation is 0.29 ± 0.57 against 0.17 ± 0.45 (the spaced pair
gives negative correlations on some treble keys in both).

Limits: the recording's treble envelope reaches its mains-hum floor after
about a second, so above B5 the decay is fitted on the partials' window
levels (C6–A7: the first two partials' drop to 0.2–0.6 s within 5.3 dB
rms, no bias) rather than
the envelope; the recording's C6 and D#6 decay much faster than their
neighbours (22–23 dB/s against 4–11), which the smooth grid does not
follow. The analysis's single-slope broadband fit reads the tenor steeper
than the recording (7.7 against 3.3 dB/s) because the renders are 8 s and
the recordings 13–20 s; the envelopes agree within 4 dB to 7 s. The f6
estimate is noisy per key (0.6 octave rms); its per-register medians are
within 0.2 octave below C7. The Studio room adds about 4 dB rms of
colouring to the attack spectrum (the recording already carries its own
room, so the engine is compared Dry). Top-octave pitch follows the smooth
stretch, within 2–5 ct of the recorded keys; B there (1–3 measurable
partials) is the smooth curve, 0.77 of the recorded median.

## 7. Tests

- `plugin.spruce.response` (`plugins/stock/response/spruce.py`): no dsp.test
  problems with the default signals and A4 heard within 437–445 Hz; C4's
  hardest strike is at least 20 dB louder and half again brighter than its
  softest; Lid 100 % and Hammer 100 % raise C4's centroid by a fifth over
  0 %; C7 is at least 15 ct higher at Stretch 150 % than at 0 %; the
  spectral flux of a held A3 rises with Unison 0/100/250 %; D3 rings twice
  as long at Damper 200 % as at 40 %, and F#6 (undamped) twice as long as
  E6; with quick dampers and no duplex or harp, the hall rings longer than
  the studio and the studio longer than Dry, and the close room is more
  correlated than the hall; Width 0 % is mono (correlation ≥ 0.99), 100 %
  and 150 % progressively wider; Volume at its minimum is silent.
- Shared stock checks (`plugins/stock/Tests.cmake`) covering stereo smoke,
  embedding, reset, reset-stepped, blocks, state, semantic conformance, Linux
  exports and unload, and validator.
