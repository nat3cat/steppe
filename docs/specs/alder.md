# Spec: Alder — the stock electric piano

**Status:** Implemented: the synthesis engine, its calibration, ten
factory patches, the plugin's scaffolding (phase 1) and its own editor, a
drawn stage piano with a playable keyboard (phase 2, §5). Agents inspect its
parameters and schema live via `fx_describe` / `plugin_describe`.
**Plugin:** `plugins/alder`, CLAP id `com.suppleaudio.alder`, instrument,
32 voices. A DSP script compiled natively (ADR-0047),
`plugins/alder/script/alder.cpp`. State tag `VKOu` (derived from `Info.id`),
features `synthesizer`.

Alder is a 73-key stage tine piano (E1 to E7) synthesized from physics,
with no samples. Each note is one decaying tine, its cantilever bell
overtones and a low coupled mode, seen through a magnetic pickup. The
pickup's nonlinearity makes all of the tone: the bark of a hard bass
strike, the h2-rich middle and the near-pure treble come from one
displacement amplitude and one pole offset through one function. The
curves are fitted to measurements of a sampled 1977 stage instrument
(73 keys, five velocity layers, mono and two stereo treatments). Only
equations and compact per-key curves (fifteen anchors, F1 to C7, held at
the ends) come from the measurement; no audio does.

## 1. Parameters

| Group | Key | Name | Range | Default | Notes |
|---|---|---|---|---|---|
| Voicing | `bark` | Bark | 0–100 % | 50 % | Pickup offset ×2^((0.5−b)·1.2) and tine reach ×2^((b−0.5)·0.8): lower rounder, higher growlier. 50 % is the measured instrument. |
| Voicing | `bell` | Bell | −18–18 dB | 0 dB | The bell modes' level against their measured voicing. |
| Voicing | `hammer` | Hammer | 0–200 % | 100 % | Strike noise, the harp's thump and knock, the damper thud. |
| Voicing | `decay` | Decay | 30–200 % | 100 % | Divides the tine's decay rate. |
| Voicing | `release` | Damper | 40–200 % | 100 % | The felts' release time: 0.5 s (bass) to 0.2 s (treble) at 100 %. |
| Voicing | `age` | Age | 0–100 % | 35 % | Per-key scatter of tuning (±3 ct at 100 %), pickup offset, bell level and decay, and the bass's flat attack. Deterministic: the same key always scatters the same way. |
| Voicing | `dynamics` | Dynamics | 0–100 % | 25 % | Adds dynamics·40·log10(v/127) dB on top of the pickup's own 22–25 dB. |
| Preamp | `bass` | Bass Boost | −12–12 dB | 0 dB | Low shelf at 160 Hz, bypassed at 0 dB. |
| Preamp | `treble` | Treble | −12–12 dB | 0 dB | High shelf at 2.2 kHz, bypassed at 0 dB. |
| Preamp | `drive` | Drive | 0–100 % | 0 % | A biased tanh, level-matched for small signals. |
| Preamp | `volume` | Volume | −48–12 dB | 0 dB | Off at its minimum. |
| Preamp | `oversampling` | Oversampling | Off, 2x | Off | Keys `off`, `x2`. Restarts the plugin (`.restarts()`, not automatable); the voice rate and latency follow it from the next `prepare()`. Never chosen from the sample rate. |
| Stereo | `stereo_width` | Stereo Double | 0–150 % | 50 % | The detuned double's level in the side signal (modulatable). |
| Stereo | `detune` | Double Detune | 0.5–12 ct | 3 ct | Active while the double is. |
| Stereo | `vibrato_mode` | Vibrato | Off, Per-Note, Suitcase | Off | Keys `off`, `per_note`, `suitcase`. |
| Stereo | `vibrato_rate` | Vib Rate | 0.2–10 Hz | 0.75 Hz | |
| Stereo | `vibrato_depth` | Vib Depth | 0–100 % | 98 % | Modulatable. |
| Stereo | `room` | Space | 0–100 % | 12 % | A small studio room. |

What the editor shows (telemetry): `activeKeys` (73 floats, each key's
level 0–1), `vibLamp` (the vibrato's sweep 0–1) and `outLevel` (output
peak, dB).

Factory patches: 1977 Stage 73 (the defaults), Stage Mono, Studio Double
(width 100 %, 3 ct, mod wheel to width), Per-Note Swirl, Suitcase 73, Dyno
Bright, Neo-Soul Warm, Bark & Grit, Road-Worn 77 and Glass Bell.

## 2. A voice

Per sample, at the voice rate: the session's rate with Oversampling Off,
twice it at 2x. `prepare()` alone reads the parameter and fixes the factor
(1 or 2) and the voice rate; buffers, filter designs, time constants and
the latency use those until the next `prepare()`, never the parameter
itself. Every frequency and time constant is set for the voice rate, so
Off and 2x sound the same below about 10 kHz (within 0.2 dB per band);
2x only removes the aliasing of the pickup's and the drive's harmonics
above the session's Nyquist frequency.

    y  = w(t)·d(t)·(A sin p1 + β_b Σ a_b sin p_b + β_s a_s sin p_s)    displacement (gaps)
    ẏ  = w(t)·d(t)·(A ν1 cos p1 + β_b Σ a_b ν_b cos p_b + β_s a_s ν_s cos p_s)
    e  = G·g(y − q)·ẏ + w·d·((1 − β_b) Σ a_b ν_b cos p_b + a_s ν_s cos p_s) / A_ref
    g(u) = −u/(1+u²),   β_b = 0.3,   β_s = 0.2

- **Displacement.** The softest strike (velocity 20) displaces the tine
  A_ref(m) gaps and the hardest (122) A_hard(m), both per key from the fit;
  between them A0 = A_ref·(A_hard/A_ref)^((v−20)/102), about 1.8 dB per 10
  velocity on most keys.
- **Decay.** dA/dt = −α·A with α = α0(m)/Decay·(1 + κ(m)·(A/A_hard)²) dB/s;
  α0 = 3.17·2^(0.0387(m−60)), plus 26((m−86)/10)² above D6 and 0.06(40−m)
  below E2. κ is about 0.2 in the lowest octave, 2–2.5 from A2 to B4.
- **Pickup.** q per key (sign per key from a fixed hash, as a hand-voiced
  instrument's alternates), G = (1+q²)/(q·A_ref) so every key's soft
  fundamental is the same level. Evaluated at the voice rate.
- **Bell modes** at 7.3× (6.1–6.5× in the top octave), 20.5× and 38.3×.
  30 % of each moves the tine (seen through the pickup); the rest
  reaches the output directly, so a hard strike's bell stands out while the
  fundamental compresses. Their amplitude goes as A_ref·(A0/A_ref)^n with
  n = 2–2.4 from D3 to B3, 1.4 at D4 and 1 elsewhere, and they ring up to
  3.5 % sharp while a low-mid tine swings wide. Modes above 0.45·fs are
  dropped (fs the session's rate, at either setting).
- **Low mode** (0.70× in the bass to 0.41× at E5): all of it reaches the
  output directly at the pickup's small-signal gain, and a fifth as much
  (β_s) also moves the tine (the growl's sidebands). Its amplitude goes as
  A_ref·(A0/A_ref)^n with n = 0.7 up to E2, 1.3 at D3 and 1 from G3.
- **Strike.** Hammer contact is a raised cosine of 2 ms (bass) to 0.25 ms
  (treble), shorter for harder strikes. A noise burst (low-passed in the
  bass, band-passed at 1.6·f1 clamped to 0.4–2 kHz above) rises in 3 to
  0.4 ms and decays in 2.5–4.5 ms, −20 dB (bass) to −15 dB (from B3)
  against the first 20 ms. The harp's fixed thump (79–95 Hz, from D4 up)
  and knock (545/578 Hz, from E5 up) are added after the pickup. The noise
  is normalised to its filter's band at the voice rate, so its level does
  not depend on Oversampling.
- **Dampers.** Key up adds 60/(release time·Damper) dB/s and a soft
  low-passed thud (its noise ×√(factor/2), the level it was set at with
  2x); a key struck again damps its old voice at 400 dB/s.
  A voice ends when its estimate falls below −100 dB (`voiceFinished`).
- **Pitch.** Equal temperament, the Age scatter, and below D3 a droop of up
  to 4 ct (at Age 35 %) while the tine swings wide.

## 3. The stage

- **Stereo double (mid-side).** The same voice is evaluated again with
  every frequency raised by Double Detune; that signal, high-passed
  (2nd order, 798 Hz, Q 0.710) and scaled ×0.704, is S: L = M + w·S,
  R = M − w·S. L+R is the mono voice exactly.
- **Per-note vibrato** pans each voice by g = depth·sin(2π·rate·t − 25.3°)
  from its note-on, with a linear law (L+R constant). **Suitcase** is one
  free-running sweep for every voice.
- **Preamp** (at the voice rate): the shelves, then the drive
  ((tanh(kx+b) − tanh b)/(k(1 − tanh² b)), k = 1 + 24d², b = 0.3d, DC
  blocked at 8 Hz). At 2x, down to the session rate through the suite's
  minimum-phase `Oversampler` (the voices are made at the higher rate, so
  only its down filter delays): latency 1 sample. Off, there is no
  resampling and no latency.
- **Room:** a 9 ms pre-delay, two allpass diffusers a side, a four-line
  Hadamard FDN (31–52 ms, RT60 1.15 s, damped above 4.5 kHz, high-passed
  at 180 Hz), wet at Space·0.55.
- **Volume**, then a safety curve that changes nothing up to +6 dBFS and
  bends beyond it towards +12 dBFS.
- **Level.** The soft strike's fundamental is −36.5 dBFS before
  Dynamics; a hard ten-note chord peaks near 0 dBFS, single hard notes at
  −12 to −18 dBFS on every key, a played neo-soul progression at about
  −22 LUFS.

## 4. Real-time and determinism

No allocation, locks or I/O in `process`: buffers are sized in `prepare`,
the per-key scatter is dealt once from a fixed seed, and each voice's noise
is seeded from its key and velocity, so renders are deterministic and
block-size invariant. Control (pitch, decay rates, mode steps) updates
every 16 frames per voice. The preamp and room clear themselves after 4096
and 8192 silent frames.

## 5. The editor

980 × 450, drawn entirely by the script (`draw()`, `pointer()`; no
framework controls), in the look of a 1970s stage piano rather than the
other stock plugins' dark panels. No brand names: the lettering is
`ALDER`, `MARK I`, `STAGE PIANO` and `Seventy Three` (the key count).

- **Lid** (y 0–100): black tolex with a lit, rounded top edge, a faint
  weave and pebbling, and a shadow where it meets the rail. Top right,
  `Seventy Three` in slanted chrome script. Top left, a dark readout: the
  name and value of the knob under the pointer or being dragged (the
  parameter's own text: `BARK  68 %`), the Vibrato switch's position, or
  the key under the pointer (and its velocity while the mouse plays it);
  `OVERSAMPLING` and its setting while the pointer is on that switch; at
  rest `STAGE 73 · 32 VOICES` and a small output meter (`outLevel`, −48
  to 0 dB).
- **Name rail** (y 100–288): ribbed, brushed aluminium in three zones.
  The preamp plate (x 18–308): a quarter-inch `OUTPUT` jack, `MARK I` /
  `STAGE PIANO`, under it the two-position `OVERSAMPLE` slide (`OFF` left,
  `2×` right, the vibrato switch's chrome body, slot and ribbed lever laid
  sideways, centred at x 66, y 178, captioned on the `OUTPUT` line; a
  click toggles it, and the host restarts the plugin), large Bass Boost
  and Volume knobs, then Treble, Drive and Dynamics. The centre: a chrome
  and black-enamel `ALDER` emblem with a small keyboard, over the
  `VOICING` row of Bark, Bell, Hammer, Decay, Damper and Age. The stereo
  and vibrato plate (x 672–962): the pilot jewel (dim ruby while Vibrato
  is off; lit amber and pulsing with `vibLamp` when on), the
  three-position Vibrato switch (OFF, PER-NOTE, SUITCASE, each clickable),
  Vib Rate, Vib Depth and Space, then Double (Stereo Double) and Detune
  (Double Detune).
- **Knobs**: silver skirts with black fluted caps and a white pointer
  line, ticks from 7 to 5 o'clock (a centre tick on Bass Boost, Treble
  and Bell), the name engraved below. Vib Rate and Vib Depth dim while
  Vibrato is off, Detune while Stereo Double is 0 %, as their
  `activeUnless` / `activeAbove` say (they still edit). A knob drags
  vertically (200 units for its whole travel, Shift a fifth as far),
  turns 2.5 % a wheel notch (Shift a fifth), and returns to its default
  on a double click; the one under the pointer gets an amber ring.
- **Felt and keys** (y 288–450): the red felt, the black tolex cheeks and
  key slip, chrome guards on the lower corners, and the 73 keys E1–E7
  (43 white, 30 black, x 34–946), C2 to C7 marked faintly. A key lights
  and sits lower while it sounds (`activeKeys` above 0.01) or while the
  mouse holds it. Clicking a key plays it through `playNote()`, black
  keys tested first, at velocity 0.25 at the felt end to 1.0 at its
  front; dragging releases the old key and strikes the next
  (glissando); release ends the note.

Editor state (hover, drag, the held key, the key layout) is the editor
copy's own; it reads parameters and the three shared values only.

## 6. Tests

`stock_plugin(Alder "Volume" INSTRUMENT LATENCY "Oversampling")` in
`plugins/stock/CMakeLists.txt` registers the stock checks (`stereo` smoke,
`embedding`, `reset`, `reset-stepped`, `blocks`, `state`, `semantic`,
`response`, Linux `exports` and `unload`, and `validator`). Passing
`LATENCY "Oversampling"` exercises the latency protocol in `plugin.alder.stereo`
(holding the old latency until restart, issuing one restart request, and
reporting the new latency after restart). The editor is rendered by
`plugin.alder.embedding` when `SUPPLE_EDITOR_PROBE_TEST=1` (as in native CI)
and by `dsp.preview`, which also drives `pointer()` headlessly across knob
drags, switches and played keys.
`plugins/stock/response/alder.py` (`plugin.alder.response`) checks, through the built plugin: A4 in tune
in every stereo treatment and at the Bark and Age extremes; every register
E1–E7 sounds within 15 dB of A4; a released bass note rings longer than a
treble one and longer again at Damper 200 %; the hard–soft span from the
pickup alone (≥ 12 dB) and with Dynamics; silence at Volume's minimum; the
room lengthening the tail; at Oversampling 2x, A4 in tune (also with
Bark 100 % and Drive 60 %), latency 0 samples Off and 1 at 2x, and A4 and a
hard E2 at Bark 100 % peaking within a dB of Off's; and no problems
reported for any of them.

The calibration (renders through the built plugin, analysed by the same
code that measured the reference) lives outside the repository with the
measurements; its results are in the phase-1 hand-back.
