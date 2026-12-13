# Fitting a synthesized instrument

How Steppe builds a stock instrument that is synthesized from physics and
fitted to reference recordings: Alder (`docs/specs/alder.md`), Rowan
(`docs/specs/rowan.md`), Larch (`docs/specs/larch.md`), Spruce
(`docs/specs/spruce.md`) and Drumlin (`docs/specs/drumlin.md`,
`plugins/drumlin/fit/README.md`). It is the playbook for building the next
one. Root `AGENTS.md`, `plugins/AGENTS.md` and `plugins/README.md` govern
plugin structure, identifiers and licensing; this document defines the
fitting method, CPU budget, build phases and guardrails.

## 1. Principles

- **No audio in the repository.** No sample, impulse response, wavetable or
  spectrum taken from a recording is committed, in any form. Recordings are
  lab measurements: they stay in a scratch folder outside the repository,
  and only equations, fitted constants and compact per-key curves (a few
  anchors, interpolated) go into the script.
- **MIT and original.** The script is MIT like every stock plugin
  (ADR-0033). Write it from the physics and your own measurements, never
  from another product's code.
- **No brand names.** No manufacturer, model name or model number in
  parameter names, patch names, editor lettering, guides or specs: "a 1977
  stage tine piano", not its maker. A brief that names one gets flagged
  back, not copied.
- **The ear decides.** Objective metrics catch most faults and miss some
  that matter (§6.4). Nothing ships until a person has listened to it
  against the reference.

## 2. Three ways to fit

### 2.1 Physical system identification (Alder, Rowan, Larch, Spruce)

For a pitched instrument across many keys and velocities (73–88 keys, a
few velocity layers) where one physical mechanism plays every note. Measure
how that mechanism varies across the range, choose equations that exhibit
it, and fit a handful of per-key curves. Do not fit each note in isolation:
the curves must be smooth enough to play keys the recording does not have.

What to dissect, per key and layer:

| Measure | What it gives the model |
|---|---|
| Tuning: the fundamental's offset from equal temperament, the stretch curve, per-key drift, a pitch glide at the attack (tension) | `stretch(m)`, `drift(m)`, glide depth and time constants |
| Inharmonicity: partial frequencies against $f_k = k f_0 \sqrt{1 + B k^2}$ | $B(k)$ per key (Larch: 2.2e-4 to 3.9e-3; Rowan per string at the nut, ×2^(fret/6)) |
| Unisons: the spread of a key's strings, beat rates of the low partials | per-key string offsets, the beating to reproduce (Larch's Honky-Tonk) |
| Harmonic levels: the attack and sustain slopes of partials 1–16, the comb of the strike, pluck or pickup position | spectral tilt by velocity, contact point β, contact width |
| Nonlinear pickup or body: harmonic growth with level, peak asymmetry, the EQ between string and output | a pickup function (Alder's g(u), Rowan's knee), fitted EQ |
| Decay: per-partial dB/s, two-stage (prompt and aftersound) shares and rates, the damper's fall | loss law (a + b·f^1.4), prompt ratio and aftersound share, release rates |
| Transients: the hammer, knock, clank or thump isolated from the note (subtract a fitted partial bank, or window before the first period) | noise bands, centre frequencies, levels against the strike, rise and fall |
| Stereo: ILD and ITD of the direct sound and the sustain, correlation, how they move with register | pan law, capsule model (Larch's coincident pair: level only), decorrelation |
| Room: early reflections (times, levels), band-wise $T_{20}$, DRR | the room's ER taps, FDN lengths and per-band decay |
| Level: RMS and peak by key and velocity | the velocity curve and a per-key level curve |

### 2.2 Staged black-box optimization (Drumlin's drums and cowbell)

For percussion and one-shots where each piece is its own recipe (modes,
noise bands, a lid, stereo image) and no physical curve ties one piece to
the next. Direct engine-in-the-loop seeding followed by staged CMA-ES
minimizes a multi-part score against all round-robin takes of a layer (so
the render sits inside the natural take-to-take spread rather than
overfitting one hit).

Every black-box fit needs a **ring penalty** alongside its spectral and
envelope scores: coarse band errors and averaged fine spectra miss a single
invented whistling partial that a listener hears immediately. Score the
render's narrow spectral peaks against the recorded take set (or against
prominence rank per third of an octave on dense bronze sustains), so real
partials cost nothing and invented ones are penalized. See
`plugins/drumlin/fit/README.md` for the full score and staged workflow.

### 2.3 Direct closed-form fitting (Drumlin's cymbals)

When an engine's parameters map directly to observable quantities in a
recording—prominent narrow body partials, per-band energy decay curves,
spectral peakiness (partials versus turbulent continuum), overall decay
time, and short-stroke time-domain envelopes—direct measurement in closed
form beats search on both speed and fidelity. Each layer is extracted from
one recording without averaging takes (which smears narrow partials and
band dips), keeping the room out of the loop and verifying the emitted
tables directly through the engine. See `plugins/drumlin/fit/README.md`
(`fit-cymbals`) for Drumlin's implementation.

Use §2.1 when one mechanism plays many pitches, §2.2 when a multi-part
recipe has coupled parameters with no closed-form inverse, and §2.3 when
the synthesis parameters can be measured straight off the audio. Hybrids
are fine; keep every fit honest with a listening pass (§6.4).

## 3. Engine and CPU budget

### 3.1 Engine patterns

- **Modal or phasor banks** (Alder, Larch, Spruce, Drumlin's bodies): each
  partial is a decaying complex phasor ($z \leftarrow z \cdot r e^{j\omega}$,
  one complex multiply a sample). Exact inharmonicity, unisons and
  per-partial decay; cost grows with partials × voices, so cull quiet
  partials and raise the cull threshold under load.
- **Coupled waveguides** (Rowan): a delay loop per polarization with loss
  shelves and dispersion allpasses. Constant cost per voice regardless of
  partial count, natural pickup combs and slides; harder to keep passive
  while lengths and filters sweep.
- **Overlap-add spectral synthesis** (Drumlin's Weyl-sheet cymbals): dense
  partial banks paired with a turbulent continuum synthesized in the
  frequency domain, backed by a zero-latency band-pass bridge while the
  first frame rises, and bypassed in favor of time-domain band grain plus
  damped body lines on strokes too brief for a frame.
- **Hybrids:** combine a bank or waveguide for tonal bodies, filtered noise
  bands for transients, and a compact FDN for the room.

### 3.2 Real-time CPU budget

The hard deadline is one block: **96 kHz in 128-frame blocks is 1.333 ms**,
and it must hold in the Debug `build/dev` build, not just in release.
Targets for the worst single block (`clap-worstblock`):

- under **0.5 ms** for a chord's strike (`chord4`, `retrigger4`, `chord6`);
- under **0.8 ms** for sixteen keys under the sustain pedal (`pedal16`,
  `arp16`) on a keyboard instrument.

Measured on the development machine (Debug `build/dev`, 96 kHz/128,
fastest of 5), worst block in ms:

| | chord4 | retrigger4 | chord6 | pedal16 | arp16 | drag |
|---|---|---|---|---|---|---|
| Alder | 0.107 | 0.141 | 0.128 | 0.228 | 0.211 | 0.213 |
| Rowan | 0.352 | 0.453 | 0.320 | 0.858 | 0.430 | 0.178 |
| Larch | 0.272 | 0.404 | 0.323 | 0.598 | 0.542 | 0.594 |
| Spruce | 0.289 | 0.432 | 0.284 | 0.538 | 0.513 | 0.638 |
| Drumlin | 0.422 | 0.423 | 0.470 | 0.694 | 0.600 | 0.564 |

(Rowan's `pedal16`, sixteen notes on four strings, is not a bass's playing;
its budget is the chord's. Drumlin's scenarios play the same MIDI keys as a
keyboard, so `chord6` sounds three pieces and `pedal16` eight; `drag`,
sixteen pieces 40 ms apart, is its dense case.)

### 3.3 Keep note-on O(1)

The worst block is almost always the one holding note-ons:

- **Precompute in `prepare()`**: dispersion fits, per-semitone tables,
  filter designs that depend only on sample rate. Rowan's dispersion fit
  moved from note-on (~15 ms for a chord) to a table built once.
- **No O(K·N) prefill.** Synthesize a waveguide's first period by inverse
  FFT of the partial spectrum and serve reads from before the pluck from
  that shape ("virtual history") instead of writing the loop up front.
- **Normalized lattice allpasses** for any filter whose coefficients sweep
  (glides, slides): a direct-form allpass is not passive while it moves.
- **Rooms** in integer power-of-two ring buffers (bitmask, no modulo),
  sized in `prepare()`.
- **Spread control work**: update pitch, decay rates and filter steps every
  16–32 frames per voice (or stagger heavy frame transforms across active
  slots), ramped per sample between ticks.

## 4. The three phases

### Phase 1: dissection and design

In a scratch folder outside the repository (`/tmp/<name>-analysis` is
tmpfs and can vanish; keep a copy of anything expensive to recompute):

1. Decode the reference with `ffmpeg` to float WAV; index keys, layers and
   channels.
2. Build one Python analysis module (`numpy`) used for the reference now
   and for the plugin's renders later, so calibration compares like with
   like.
3. Produce `measurements.json` (every measure of §2.1 per key and layer),
   `synthesis_curves.json` (the smoothed anchors the engine will use) and
   `report.md` (what was measured, the synthesis model chosen and why, the
   parameter table, the CPU plan).
4. Design parameters in physical units, with 50 % or 0 dB as the measured
   instrument and permanent keys (`plugins/AGENTS.md`).

### Phase 2A: engine, scaffolding, closed-loop calibration

1. Write `plugins/<name>/script/<name>.cpp` (language reference in
   `skill/guides/dsp-language.md`), iterating in a scratch library with the
   sandbox (`plugins/README.md`, "Changing one").
2. Register the plugin in `plugins/stock/CMakeLists.txt` with
   `stock_plugin(<Name> "<Knob>" INSTRUMENT [LATENCY "<Control>"])`. The
   shared build compiles `plugins/<name>/script/<name>.cpp`, generates its
   `Catalog.cpp` at build time through `stock-catalog` using `catalogFields`,
   derives the state tag from `Info.id` to match `Script Player`, embeds any
   `plugins/<name>/samples/*.flac` files automatically, and links a custom
   `plugins/<name>/Layer.cpp` when present (such as Drumlin's
   `CLAP_EXT_NOTE_NAME` layer).
3. **Close the loop:** render the built plugin at the reference's keys and
   velocities and run those renders through the *same* analyzer. Compare
   side by side per register (see `docs/specs/larch.md` §6 or
   `docs/specs/drumlin.md` §5 for the model tables: level, decay, stereo,
   transients, pitch and spectra). Iterate the model curves rather than
   patching individual notes.
4. Add `plugins/stock/response/<name>.py` (exporting `check(t)` using
   `harness.py`, registered as `plugin.<name>.response` by
   `plugins/stock/Tests.cmake`): automated checks through the built
   plugin that guard the instrument's character (tuning, register balance,
   velocity span, decay ordering, control behavior, silence at Volume's
   minimum).
5. Measure cost with `clap-bench` and `clap-worstblock` (§3.2), then pass
   the `dev`, `gcc` and `rtsan` suites for the plugin (§7).

### Phase 2B: editor and documentation

1. Design a drawn editor (`draw()`, `pointer()`) from reference photos of
   the *kind* of instrument, never a branded product: procedural drawing
   only, no lettering other than the plugin's name and control names.
2. Add editor code after the DSP is settled: keep the DSP lines
   byte-identical to phase 2A (verify with `git diff`). Never run a
   script-wide `sed` rename.
3. Render `dsp.preview` across its states (rest, hover, drag, played keys,
   each switch) and check the built `.clap` editor too, inspecting every
   image.
4. Write `docs/specs/<name>.md` and add the plugin to the tables in
   `docs/specs/effects.md` and `plugins/README.md`, keeping `.help()` text on
   every parameter so agents discover it directly via `fx_describe` and
   `plugin_describe`.
5. Run `dev`, the whole `gcc` tree and `rtsan` for the plugin.

## 5. Oversampling

- Run at 1× with zero latency whenever the voice is linear or band-limited.
- When a nonlinearity (a pickup, a drive) aliases audibly, add an explicit
  `Oversampling` parameter (`Off`, `2x`, keys `off` and `x2`), **defaulting
  to Off**, marked `.restarts()`, and pass `LATENCY "Oversampling"` to
  `stock_plugin(...)` in `plugins/stock/CMakeLists.txt` so the smoke check
  exercises the latency protocol.
- `prepare()` alone reads it and fixes the factor, voice rate, buffers and
  reported latency until the next `prepare()`. **Never choose oversampling
  from `sampleRate()`**: a session must sound and report latency the same
  way at every rate.
- Scale every frequency and time constant to the voice rate and normalize
  noise to its bandwidth so `Off` and `2x` match below ~10 kHz.

## 6. Guardrails

### 6.1 Smooth transitions

A velocity-sensing pickup (a derivative) turns any discontinuity in a
string's state into a click. Common failure modes and their fixes:

- **Choke:** ramp damping in over a few milliseconds and slew loop gain by
  at most ~0.5·2π/N of itself per sample (N the period); switching 500 dB/s
  on in one tick drops 12 dB per pass at E1 and produces a dull thump.
- **Steal or retrigger:** fade out what the voice added over its last
  1.5–3 ms (mirrored about the stop and windowed by a half cosine). Never
  hold a single raw sample (a DC step up to 0 dBFS).
- **Glides and legato:** keep level tracking the sounding pitch; scale
  hammer-on taps by register and velocity as the string's own velocity at
  the pickup would be.
- **Slides:** a delay loop lengthening faster than one sample per sample
  reads itself backwards; limit its slew rate and slew swept dispersion.

### 6.2 Block-size invariance and determinism

`plugin.<name>.blocks` and `plugin.<name>.reset` enforce these:

- State shared across voices (global LFOs, held-pedal counts, control tick
  phase) advances per frame or per fixed tick, never once per host block.
- Every random source is deterministically seeded (per key/velocity or
  piece/stroke count; fixed seed for one-time scatter).
- No voice reads another voice's mid-block state; cross-voice couplings
  (sympathetic harp, drum resonance) pass through a bus filled in frame
  order.

### 6.3 Real-time safety

`process()` and everything it calls allocate nothing, lock nothing and do
no I/O (the script compiler rejects most violations, and `rtsan` checks the
native binary). Size every buffer for the worst case (lowest note, 2× if
applicable, highest supported sample rate) in `prepare()`.

### 6.4 The listening pass

Metrics on peak-normalized single notes routinely miss:

- overall brightness of the instrument played musically against the
  reference played the same way;
- hammer, knock, clank or stick levels in dense playing (fine on a single
  note, overpowering in chords or grooves);
- dynamic curve feel under the hand (soft notes vanishing or loud ones
  compressing);
- narrow rings and whistles (§2.2), note-to-note clicks (§6.1), and peak
  headroom on dense passages against 0 dBFS.

Render short musical demos (a progression, a run, a groove, a drag) from
the factory patches alongside the calibration tables and listen to them
directly against the reference before calling a fit done.

## 7. Verification checklist

With `TMPDIR` short (`TMPDIR=/tmp`):

```sh
cmake --build build/dev --target plugin-<name> -j4
ctest --test-dir build/dev -R 'plugin\.<name>\.' --output-on-failure
build/dev/plugins/common/clap-bench build/dev/plugins/clap/<Name>.clap com.suppleaudio.<name>
build/dev/plugins/common/clap-worstblock build/dev/plugins/clap/<Name>.clap com.suppleaudio.<name>
cmake --build build/gcc -j4                      # whole tree: catches -Wshadow
ctest --test-dir build/gcc -R 'plugin\.<name>\.' --output-on-failure
cmake --build build/rtsan --target plugin-<name> clap-reset-check clap-block-check \
      clap-state-check semantic-conformance clap-unload-probe steppe-sandbox -j4
ctest --test-dir build/rtsan -R 'plugin\.<name>\.' --output-on-failure
tools/ci/format.sh --check
python3 tools/license-check/check.py
tools/validator/run.sh build/dev/plugins/clap/<Name>.clap
python3 tools/reaper-check/check.py --build-dir build/dev --plugin com.suppleaudio.<name>
gh workflow run build.yml --ref <branch> -f platforms=all   # native CI before merge
```

`clap-worstblock` accepts `--rate`, `--block`, `--runs` and `--scenario`
(`chord4`, `retrigger4`, `chord6`, `pedal16`, `arp16`, `drag`; `steady`
for an effect). It reports timings without enforcing a threshold, and exits
1 only on a failure or a non-finite sample.
