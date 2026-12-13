# Spec: Rowan — the stock electric bass

**Status:** Phases 1 and 2 implemented: the synthesis engine, its
calibration, ten factory patches and the plugin's scaffolding; the drawn
editor (§5), the bass itself, whose strings play.
**Plugin:** `plugins/rowan`, CLAP id `com.suppleaudio.rowan`, instrument,
16 voices. A DSP script compiled natively (ADR-0047),
`plugins/rowan/script/rowan.cpp`. State tag `mELg` (derived from `Info.id`),
features `synthesizer`.

Rowan is a vintage dual-pickup neck-through electric bass (four strings
E1–G2, a 33.25-inch scale, a single-coil pickup 209 mm and one 52 mm from
the bridge) synthesized from physics, with no samples. Each note is a
plucked string read by the two pickups where they sit, so each pickup's
comb filter follows every fret; the bridge pickup's magnetic nonlinearity
gives a hard pluck its snarl. The curves are fitted to measurements of a
sampled instrument of this kind (six finger velocities, three thumb
velocities and palm mutes, each pickup recorded on its own channel). Only
equations and compact curves come from the measurement (four inharmonicity
constants, seventeen loss-filter anchors per register, ten decay points,
eleven level anchors by key, the pickups' fitted EQ); no audio does.

## 1. Parameters

| Group | Key | Name | Range | Default | Notes |
|---|---|---|---|---|---|
| Pickups | `pickup` | Pickup | Neck, Both, Bridge | Both | Keys `neck`, `both`, `bridge`. Mono sums both at 0.5 each, one alone at 0.8. |
| Pickups | `neck_vol` | Neck Vol | 0–100 % | 100 % | Smoothed 15 ms. |
| Pickups | `bridge_vol` | Bridge Vol | 0–100 % | 100 % | Smoothed 15 ms. |
| Pickups | `neck_tone` | Neck Tone | 0–100 % | 100 % | A one-pole lowpass at 600·30^t Hz; the pickup's resonance moves down and softens with it. |
| Pickups | `bridge_tone` | Bridge Tone | 0–100 % | 100 % | Likewise; the bridge pickup's 1.4 kHz resonance falls and damps. |
| Pickups | `vintage_cap` | Vintage Cap | on/off | on | The bridge pickup's inline bass-cut capacitor (high-pass 186 Hz, Q 0.92, with its +7 dB bump at 130 Hz), as measured; off: a 62 Hz high-pass. |
| Pickups | `output_mode` | Output | Mono, Split Stereo | Mono | Keys `mono`, `stereo`. Split: neck left, bridge right. |
| Playing | `style` | Pluck / Thumb | 0–100 % | 0 % | Finger to thumb, continuously: pluck point, contact width, spectral tilt, clank, level and glide. |
| Playing | `clank` | Clank | 0–200 % | 100 % | The frets' clank and the pluck's bite; 100 % is measured. |
| Playing | `growl` | Growl | 0–200 % | 100 % | The bridge pickup's knee and its positive-peak give; 100 % is measured, 0 % linear. |
| Playing | `mute` | Mute | 0–100 % | 0 % | Palm mute: extra loss 270·m^1.5 dB/s, a damper lowpass 20000·0.02^m Hz, a flatter pitch, less clank. |
| Playing | `decay` | Sustain | 40–200 % | 100 % | Divides the string's loss (every partial). |
| Playing | `play_mode` | Play Mode | Poly, Mono, Legato | Poly | Keys `poly`, `mono`, `legato`. |
| Playing | `glide` | Glide | 0–250 ms | 25 ms | Mono and Legato only. |
| Amp | `drive` | Drive | 0–100 % | 0 % | Tube preamp, level-matched; smoothed 20 ms. |
| Amp | `cabinet` | Cabinet | DI, 4x10, 1x15 | DI | Keys `di`, `cab_4x10`, `cab_1x15`. |
| Amp | `bass` | Bass | −12–12 dB | 0 dB | Low shelf at 80 Hz, left out at 0 dB. |
| Amp | `mid` | Mid | −12–12 dB | 0 dB | Peak at 700 Hz, Q 0.9, left out at 0 dB. |
| Amp | `treble` | Treble | −12–12 dB | 0 dB | High shelf at 2.5 kHz, left out at 0 dB. |
| Amp | `volume` | Volume | −48–12 dB | 0 dB | Off at its minimum; smoothed 20 ms. |
| Amp | `oversampling` | Oversampling | Off, 2x | Off | Keys `off`, `x2`. The strings, pickups and preamp at the session's rate or twice it (less aliasing on bright drive). Restarts the plugin; latency 0 at Off, 1 sample at 2x. Never chosen automatically. |

What an editor can show (telemetry): `stringVib` (4 floats, E A D G, each
string's vibration 0–1), `stringFret` (4 ints, the fret each string
sounds, −1 when silent), `neckLevel` and `bridgeLevel` (each pickup's
peak, dB).

Factory patches: Classic Dual (the defaults), Split Stereo, Warm Thumb,
Deep Neck Sub, Palm Muted, Gnarly Clank, Prog Lead, Overdrive Grind, Psych
Fuzz and Smooth Legato.

## 2. A voice

A note takes the string with the lowest fret that reaches it (E below A1,
A below D2, D below G2, G above); in Poly, a string already holding another
key passes the note to the next string down that reaches it within 22
frets. A new note on a string chokes the note it held: 500 dB/s and a
1.5 kHz damper coming on over about 3 ms (an exponential approach), and
its level fading as fast, gone 80 dB down in about 28 ms, as the new
fretting takes the string over. Mono plucks every note on one string;
Legato slides the same string to the next held note with a hammer-on's
light tap (a 1.2 ms raised-cosine push into the string, 0.12 of the
pluck's displacement at G3 and above, falling with the pitch below, as
the string's own velocity at the pickups does). A voice stolen, or
plucked again in Mono while it sounds, plays out what it added to the
pickups over its last 1.5 ms, mirrored about the moment it stopped and
faded with a half cosine, instead of stopping dead.

The strings' rate is the session's, or twice it with Oversampling at 2x
(the only choice of rate: nothing is chosen from the session's rate).
Per sample at the strings' rate, each voice runs two waveguide loops
(vertical V and horizontal H polarizations, H detuned 0.2 ± 0.1 Hz by a
per-key hash, coupled by a 0.0015 rad rotation each pass). Each loop is a
fractional delay (Hermite) followed by:

- **Loss:** two high shelves (Q 0.707) whose corner and gain per pass are
  interpolated from seventeen anchors by key (A0 to C#6, every 4 keys), fitted
  to the measured decay of every partial; a gain g pins the fundamental to
  the measured decay at its frequency (ten points, dB/s), Sustain dividing
  both. Above the measured frets the corners stay at least 3 and 6
  partials up and g never exceeds 0.99999, so the loop cannot gain at low
  frequencies.
- **Damper:** a one-pole lowpass and extra loss for the palm mute, the
  fretting hand once the key is up (coming on over about 11 ms, then 60 dB
  in 0.3 s at E1 to 0.16 s at E4), or a choke.
- **Dispersion:** M identical second-order allpass sections (0–6, poles at
  r·e^(±jθ)), M, r and θ least-squares fitted, in cents, to the stiff
  string's partials f_k = k f0 sqrt((1 + B k²)/(1 + B)) up to
  min(30, 5000/f0) (24 points at most), with the loss shelves' own phase
  counted. B per string at the nut (E 1.595e-4, A 7.33e-5, D 4.98e-5, G
  4.67e-5), ×2^(fret/6), soft-limited at 1.6e-3. The fits are a table made
  in `prepare()` (again only when the strings' rate changes): per string,
  per semitone from 27 below the open string to 72 above, and per M, a
  pattern search on (ln(1 − r), θ) warm-started from the semitone below
  (the lowest from a coarse grid), with the best M and the most that fit
  the loop. A pluck takes the best M at its fret; control ticks interpolate
  r and θ between semitones. Each section is a normalized lattice (two
  rotations), which neither adds nor takes energy however its coefficients
  move. The sections' delay must fit the loop; a slide up past that drops
  sections.
- **Length:** the period less the filters' delay at f0. The length, the
  pickup taps, g and the level are ramped per sample between control
  ticks (every 16 frames): a step in g would be a step in the string's
  shape, which the velocity-sensing pickups would hear as a click. On a
  long string a tick's ramp is still too steep for a large change (a
  choke's 500 dB/s is 12 dB a pass at E1), so g moves by at most
  0.5 × 2π/N of itself a sample (N the period in samples). The
  filters are designed again only once the pitch moves 0.05 % (or Sustain
  changes).
- **Slides:** the loop's length changes by at most 0.5 samples a sample,
  and the dispersion follows a slide down at most 300 semitones a second
  (up, at once; behind, it is a shorter string's, which always fits). A
  loop lengthening faster than it plays reads itself backwards, and
  sections swept that fast move their delay near their poles faster
  still: either piles the string's energy into a burst. The fastest
  glides (C6 to E1 in 5 ms) sound a few tens of milliseconds late at the
  bottom instead.

**The pluck** gives both loops one period of the string's shape,
synthesized per partial (an inverse FFT of at most 512 points, read
between points by a Catmull-Rom curve, which errs at most 64 dB under the
pluck): the plucked triangle at the contact
point β (finger 115 mm from the bridge, moving to 150 mm as it digs in and
back to 135 mm at the hardest; the thumb at 160 mm, H at 1.12β), × k^(1−p)
for the measured tilt (finger p = 2.25 − 0.8v, thumb 3 − v), × a contact
width sinc, tapered above the top partial. The shape is made at each loop's
own starting period (glide and detune included, at the string and fret the
note starts from), so the loop closes without a step. Nothing is written
up front: a loop's reads from before its pluck come from the shape until
it has written that far. The loop filters are run first over 1.15 times
the dispersion's delay at f0 plus 64 samples (×2 at 2x) of the periodic
shape, after which their response to what came before is under 1 %, so the
first period is already in steady state. H takes 0.35–0.55 of V's
amplitude with a k^−0.5 tilt.

**The tension glide:** a hard pluck starts sharp and settles: a fast part
98·max(0, (a − 0.3)/0.7)^0.7 cents (×1.4 for the thumb, by string 2.0 to
1.0, E to G) gone with τ 8 ms, and a slow part (10·a^1.6 cents finger,
12 + 22·a^1.5 thumb) with τ 0.3–0.9 s, a = v^1.25, both held back as the
string's energy falls. The palm mute flattens the pitch 30 cents at 100 %.

**Clank:** a band-passed (1.5–6 kHz) noise burst at
−39 + 30·log10(v) + 20 dB against the pluck, decaying at 41–72 dB/s by
velocity; 30 % of it is fed into the loop (40 % of that into H), the rest
goes straight to the pickups. The thumb takes 5 % of it, the mute 10 %.
A finger leaving the string at the key-up adds a click of the same noise,
10 dB under the pluck's clank and gone in about a millisecond.

**The pickups** read the displacement at 209 and 52 mm from the bridge
(each a tap pair about a common reference, so their signals line up as on
the string; their places soft-limited near the end of a short string), as
velocity sensors (the difference over a sample, scaled to the reference
rate). The bridge tap first passes the magnet's knee:
y + G·w·ln(1 + e^((y − 0.02)/w)), w = 0.006, G = 0.2 at 100 % Growl,
one-sided, so hard plucks gain upper partials and an asymmetric wave
(the measured bridge series and its −1 to −5 dB peak asymmetry).

**Level:** by velocity the measured compressive curve (+9.3 dB across the
finger layers, 60 % of that and 1.5 dB lower for the thumb), and by key the
eleven-anchor curve that makes E1 to E3 sound alike and the top a few dB
louder, as measured (the bare string and pickups would give a high note
some 20 dB more). The key's level follows the fretted pitch continuously,
so a glide or a slide keeps the level of where the string sounds. The
bridge trims −4 to −7 dB with velocity.

## 3. The stage

At the strings' rate, per pickup (the EQ fitted to the measured envelopes,
each pickup's resonance then raised against the rendered spectra): the
neck's EQ (high-pass 132 Hz,
Q 0.71; peak 888 Hz, Q 0.43, +10 dB; presence 2.4 kHz +2.9 dB; low-pass
6.7 kHz, Q 0.3) and tone; the bridge's capacitor network, its peak
(1.42 kHz, Q 0.40, +25 dB), low-pass (3.9 kHz, Q 1.55) and tone. After the
bridge EQ its positive peaks give way: b / (1 + (b·growl/0.31)³)^(1/3).
Then the volumes, the selector, mono or split, and the preamp: a tightening
high-pass (70 Hz), an upper-mid push (1.1 kHz, up to +10 dB), a biased tanh
level-matched at a played line's level, a fizz lowpass and the clean lows
blended back, faded in over the first third of Drive (its filters only
cleared when Drive comes up from 0). At 2x, down to the session's rate (one
sample of latency); then the amp's three bands, the cabinet (4x10:
55 Hz high-pass, +3.5 dB at 120 Hz, −2.5 dB at 450 Hz, +3 dB at 2.2 kHz,
5.5 kHz low-pass; 1x15: 40 Hz high-pass, +4 dB at 100 Hz, −1.5 dB at
700 Hz, low-passes at 4.5 and 2.8 kHz), Volume with a −6 dB output trim to
match the other stock instruments, and a safety limit.

## 4. Real-time and determinism

All memory is made in `prepare()` (each voice's rings for a 20 Hz loop at
the strings' rate, its shape, the FFT, the dispersion table, the buses);
the hooks allocate nothing. The dispersion table is built there too (about
2 400 small fits), so a voice start only reads it. The per-key detune hash
is seeded once. Output depends only on the parameters, the notes and the
sample rate.

A note-on costs about a period's worth of work whatever the string: one
FFT of at most 512 points and the warm-up, not a period of samples per
partial. Per sample a voice reads its own rings (Hermite, written out),
runs the shelves and sections written out, and, until it has written past
its furthest read, serves older reads from the shape. In a debug build at
96 kHz with 128-frame blocks (1.33 ms), the worst block holding an E1 A1
D2 G2 chord's four note-ons takes about 0.45 ms at Off and 0.8 ms at 2x
(about 15 ms before this design).

## 5. The editor

1000 × 480, drawn entirely by the script (`draw()`, `pointer()`; no
framework controls), in the look of a vintage sunburst dual-pickup bass
laid across a dark studio backdrop rather than the other stock plugins'
dark panels. All drawing is procedural; no brand names: the lettering is
`Rowan` on the nameplate, `ROWAN · DUAL-PICKUP BASS`, `VINTAGE CAP`,
`MONO` / `SPLIT STEREO` and the control names.

- **Readout** (x 18–290, y 14–38): the name and value of the knob under the
  pointer or being dragged (the parameter's own text: `DRIVE  72 %`), the
  switch under the pointer and its setting (`PICKUP  Both`), or the string,
  fret and note under the pointer or held by the mouse (`E STR · FRET 5`,
  `A1`); at rest `ROWAN · DUAL-PICKUP BASS` and two level bars, N (amber,
  `neckLevel`) and B (silver, `bridgeLevel`), −48 to 0 dB.
- **Body** (x 22–484, y 48–344): a double-cutaway outline with a long upper
  horn whose edge crests like a wave and a short pointed lower horn; a
  sunburst from dark cherry at the edge to honey in the middle (26 smaller
  copies of the outline, each lighter), fine horizontal grain kept inside
  the outline, a gloss reflection on the upper bout, cream binding and a
  soft shadow on the backdrop. On it: the tapered chrome tailpiece and the
  bridge with four saddles (x 52–130); the bridge pickup's wide chrome
  surround with its black ring, cover and pole pieces (x 142–206); the
  white pickguard (x 144–444) with the slotted chrome neck pickup
  (x 248–298). An engaged pickup (Pickup not the other one, its volume
  above 0) glows amber, brighter with its level.
- **Pickguard controls:** Bridge Vol and Neck Vol (y 246), Bridge Tone and
  Neck Tone (y 292), small black-capped knobs with silver tops and skirts;
  the 3-way toggle at (356, 246), whose chrome bat tilts towards BRIDGE,
  BOTH or NECK (laid out as the pickups lie: bridge left), each name
  clickable. On the lower bout, two chrome plates: Vintage Cap (a jewel,
  amber when on, dark ruby when off) and Output (two jacks, the second lit
  in split stereo, and `MONO` or `SPLIT STEREO`); a click switches each.
- **Neck and headstock:** a bound rosewood-brown fretboard (x 310–854)
  with a bone nut at x 848 and sixteen nickel frets spaced
  848 − 1060·(1 − 2^(−n/16)) (a gentler taper than a real scale's, so the
  high frets stay easy to click), crushed-pearl sharkfin inlays at frets
  3, 5, 7, 9, 12 and 15, and four roundwound strings (G at the top, E at
  the bottom, as tablature reads) from the tailpiece over the saddles,
  pickups and frets to the posts. The sunburst headstock (x 852–988) has
  two tuners above and two below with cloverleaf keys and the white
  nameplate with `Rowan`.
- **Live strings:** a string whose `stringVib` is above 0.01 is blurred
  along its sounding length (saddle to its fret), its swing growing with
  the vibration, and a pearl-amber dot marks its `stringFret` (frets above
  16 on the last fret's space, an open string at the nut).
- **Playing:** a click on a string plays `28 + 5·string + fret` through
  `playNote()` at velocity 0.8: the fret is the space under the pointer
  (anywhere across the fretboard picks the nearest string); over the body
  between the bridge and the fretboard, or just past the nut, it is the
  open string. Dragging releases the note and plays the next string or
  fret; release ends it. The held string and fret light amber; a hovered
  one shows a faint ring. (The engine still chooses each note's string,
  §2, so a held E-string fret 5 sounds, and is shown ringing, on the open
  A.)
- **Console** (x 16–984, y 350–468): dark tolex with cream piping and two
  bays of brushed dark metal. PLAYING: the larger Pluck / Thumb knob
  (marked PLUCK and THUMB at its ends), Clank, Growl, Mute, Sustain, the
  Play Mode selector (POLY, MONO, LEGATO) and Glide, dimmed while Play
  Mode is Poly, as its `activeWhen` says (it still edits). BASS AMP: Drive
  with a tube jewel that glows brighter with it, the Cabinet selector (DI,
  4×10, 1×15), Bass, Mid and Treble (centre ticks) and Volume; on the
  right of its title rule, `OS` and a pair of buttons, OFF and 2×, the
  chosen one lit like the selectors' rows (a click picks one; the readout
  shows `OVERSAMPLING  Off`).
- **Knobs:** ticks from 7 to 5 o'clock, a flared silver skirt, a fluted
  black cap with a silver top and a white pointer line, the name below.
  A knob drags vertically (200 units for its whole travel, Shift a fifth as
  far), turns 2.5 % a wheel notch (Shift a fifth), and returns to its
  default on a double click; the one under the pointer gets an amber ring.

Editor state (hover, drag, the held string and fret, the outlines and
frets worked out once) is the editor copy's own; it reads parameters and
the four shared values only.

## 6. Tests

`stock_plugin(Rowan "Drive" INSTRUMENT LATENCY "Oversampling")` in
`plugins/stock/CMakeLists.txt` registers the stock checks (`stereo` smoke,
`embedding`, `reset`, `reset-stepped`, `blocks`, `state`, `semantic`,
`response`, Linux `exports` and `unload`, and `validator`). Passing
`LATENCY "Oversampling"` exercises the latency protocol in `plugin.rowan.stereo`
(holding the old latency until restart, issuing one restart request, and
reporting the new latency after restart). The editor is rendered by
`plugin.rowan.embedding` when `SUPPLE_EDITOR_PROBE_TEST=1` (as in native CI)
and by `dsp.preview`, which also drives `pointer()` headlessly across knob
drags, switches and played strings.
`plugins/stock/response/rowan.py` (`plugin.rowan.response`) checks, through the built plugin: A4 in tune
(within the pluck's measured tension glide) at every pickup, tone, pluck,
growl, stereo and amp setting; every register E1–G4 within 8 dB of D2; the
hard–soft span (≥ 6 dB); the palm mute at least 10 dB down on a held note;
Sustain 200 % ringing longer than 40 %; in Mono and Legato, Glide 25 and
5 ms, at Oversampling Off and 2x, E1 struck after C6 peaking under 0 dBFS
and no more than 3 dB over E1 struck after E1; a fretboard drag (each key
up as the next goes down, 37 ms apart, velocity 0.6) up and down E1–G#1 in
Poly, Mono and Legato, and as an overlapped Legato slide, at both
oversampling settings and at 48 and 96 kHz, peaking no more than 3 dB
(Poly, slide) or 2 dB (Mono, Legato) over the same keys struck alone, its
last note held 1.8 s leaving the render's RMS no more than 1 dB under
that key alone's; silence at Volume's minimum;
and no problems reported for any of them.

The calibration (renders through the built plugin, analysed by the same
code that measured the reference) lives outside the repository with the
measurements; its results are in the phase-1 hand-back.
