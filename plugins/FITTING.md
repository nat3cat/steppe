# Fitting a synthesized instrument

How Steppe builds a stock instrument that is synthesized from physics and
fitted to reference recordings: Alder (`docs/specs/alder.md`), Rowan
(`docs/specs/rowan.md`), Larch (`docs/specs/larch.md`), Spruce
(`docs/specs/spruce.md`) and Drumlin (`docs/specs/drumlin.md`,
`drumlin/fit/README.md`). It is the playbook for
the next one. `AGENTS.md` (root and `plugins/`) and `README.md` here still
apply; this file adds the method.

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
- **The ear decides.** The metrics below catch most faults and miss some
  that matter (§6.4). Nothing ships until a person has listened to it
  against the reference.

## 2. Two ways to fit

### 2.1 Physical system identification (Alder, Rowan, Larch)

For a pitched instrument across many keys and velocities (73–88 keys, a
few velocity layers) where one physical mechanism plays every note. Measure
how that mechanism varies across the range, choose equations that have it,
and fit a handful of per-key curves. Do not fit each note: the curves must
be smooth enough to play the keys the recording does not have.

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

### 2.2 Black-box optimization (Drumlin)

For percussion and one-shots, where each sound is its own recipe (modes,
noise bands, a lid, the stereo picture) and no law ties one sound to the
next. A search (CMA-ES, in stages) over the recipe's free fields minimizes
a score against the recordings, rendering with the plugin's own engine.
  `drumlin/fit/README.md` is the reference: its stereo multi-velocity score
  (hit, body, level, wave, fine, crest, stereo, velocity and tone steps) for
  drums, direct closed-loop 28-band Weyl-sheet + turbulent continuum fitting
  (`fit-cymbals`) for cymbals, taken against all of a layer's round-robin
  takes rather than one, and above all the **ring** penalty, which catches
  the thin whistling tones a pure mode on a noisy partial makes and every
  other part misses. The penalty is set-referenced (and rank-referenced by
  third of an octave for dense cymbal sustains): a render's spectral peaks
  (up to 8192 points, over four spans of the ring) are judged against the
  recorded set, so a real partial costs nothing and an invented one does.
  Give every fit a ring weight and listen to it.

Use 2.1 when one mechanism plays many pitches; use 2.2 when each sound is
its own. A hybrid (a fitted physical engine whose few global constants are
then searched) is fine; keep the score honest with a listening pass.

## 3. Engine and CPU budget

### 3.1 The engine

- **Modal or phasor banks** (Alder, Larch): each partial a decaying sine or
  complex phasor (z ← z·r·e^{jω}, one complex multiply a sample). Exact
  inharmonicity, unisons and per-partial decay; cost grows with partials ×
  voices, so cull quiet partials and raise the cull threshold under load.
- **Coupled waveguides** (Rowan): a delay loop per polarization with loss
  shelves and dispersion allpasses. Constant cost per voice whatever the
  partial count, natural pickup combs and slides; harder to keep stable
  while its length and filters move.
- **Hybrid:** a waveguide or bank for the strings, a noise-band recipe for
  transients, a small FDN for the room.

### 3.2 The budget

The deadline is one block: **96 kHz in 128-frame blocks is 1.333 ms**, and
it must hold in the Debug `build/dev` build, not just in release. Targets
for the worst single block (`clap-worstblock`):

- under **0.5 ms** for a chord's strike (`chord4`, `chord6`, `retrigger4`);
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
| Drumlin | 0.369 | 0.368 | 0.410 | 0.745 | 0.582 | 0.517 |

(Rowan's `pedal16`, sixteen notes on four strings, is not a bass's
playing; its budget is the chord's. Drumlin's scenarios are the same keys,
which on a drum kit are a mixture of pieces and, from 60 up, silence:
`chord6` sounds three pieces and `pedal16` eight; `drag`, sixteen pieces
40 ms apart, is its dense case.)

### 3.3 Keep note-on O(1)

The worst block is almost always the one holding note-ons:

- **Precompute in `prepare()`**: dispersion fits, tables per semitone,
  filter designs that depend only on the rate. Rowan's dispersion fit moved
  from note-on (about 15 ms for a chord) to a table built once.
- **No O(K·N) prefill.** Synthesize a waveguide's first period by an
  inverse FFT of the partial spectrum, and serve reads from before the
  pluck from that shape ("virtual history") instead of writing the loop up
  front.
- **Normalized lattice allpasses** for any filter whose coefficients sweep
  (glides, slides): a direct-form allpass is not passive while it moves.
- **Rooms** in integer power-of-two ring buffers (mask, no modulo), sized
  in `prepare()`.
- **Spread control work**: update pitch, decay rates and filter steps
  every 16–32 frames per voice, ramped per sample between ticks.

## 4. The three phases

Each phase is handed back on its own, with its numbers.

### Phase 1: dissection and design

In a scratch folder outside the repository (`/tmp/<name>-analysis` is
tmpfs and can vanish; keep a copy of anything that took long):

1. Decode the reference with `ffmpeg` to float WAV; index keys, layers and
   channels.
2. An analysis kit in Python (`numpy`, `ffmpeg`): one analyzer module used
   for the reference now and for the plugin's renders later.
3. `measurements.json` (every measure of §2.1 per key and layer),
   `synthesis_curves.json` (the smoothed per-key anchors the engine will
   use) and `report.md` (what was measured, the model chosen and why, the
   parameter table, the CPU plan).
4. Parameters: physical units, 50 % or 0 dB as the measured instrument,
   permanent keys (`plugins/AGENTS.md`).

### Phase 2A: engine, scaffolding, closed-loop calibration

1. Write `plugins/<name>/script/<name>.cpp` (the DSP language:
   `skill/guides/dsp-language.md`), iterating in a scratch library with the
   sandbox (`plugins/README.md`, "Changing one").
2. Scaffold the plugin from a source export: `product.cmake` with the
   player's real `PRODUCT_STATE_TAG` for the id, AU codes, smoke
   parameters; `Catalog.cpp` with
   `cmake -DUPDATE=ON -DSANDBOX=build/dev/host/sandbox/steppe-sandbox
   -DNAME=<name> -DDIR=plugins/<name> -DWORK=<scratch> -P
   plugins/catalog.cmake`; `supple_add_stock_script(<name> <Name>
   com.suppleaudio.<name>)` in `plugins/CMakeLists.txt`. Once `build/dev`
   has built the plugin, `dsp.export` of the script is refused (the id
   belongs to the built `.clap`): move it aside to export.
3. **Close the loop:** render the built plugin at the reference's keys and
   velocities and run the renders through the *same* analyzer. Compare
   side by side per register (Larch's spec §6 is the model table: level,
   decay, ILD, correlation, knock, beat; plus pitch rms and spectra rms).
   Iterate the curves, not per-note fixes.
4. `plugins/<name>/response.cmake`: checks through the built plugin that
   hold the instrument's character (in tune, registers balanced, velocity
   span, decay ordering, controls doing what they say, silence at Volume's
   minimum).
5. Cost: `clap-bench` and `clap-worstblock` (§3.2); then the `dev`, `gcc`
   and `rtsan` suites for the plugin (§7).

### Phase 2B: the editor and docs

1. Design a drawn editor (`draw()`, `pointer()`) from a reference photo of
   the kind of instrument, not of a product; procedural drawing only, no
   lettering but the plugin's name and control names.
2. Editor code comes after the DSP: the DSP lines stay byte-identical to
   phase 2A's (diff them). Never rename across the whole script with sed.
3. Render `dsp.preview` across its states (rest, hover, drag, played keys,
   each switch) and the built `.clap` too, and look at every image.
4. Write `skill/guides/<name>.md` (and its row in `skill/SKILL.md`),
   `docs/specs/<name>.md`, the row in `docs/specs/effects.md`, the tables
   in `plugins/README.md` and `plugins/AGENTS.md`.
5. Run `dev`, the whole `gcc` tree and `rtsan` for the plugin.

## 5. Oversampling

- Run at 1× with no latency whenever the voice is linear or band-limited.
- When a nonlinearity (a pickup, a drive) aliases audibly, add an explicit
  `Oversampling` parameter (`Off`, `2x`; keys `off`, `x2`), **defaulting to
  Off**, marked `.restarts()` (not automatable), and set
  `PRODUCT_SMOKE_LATENCY_PARAM "Oversampling"` in `product.cmake` so
  `host-smoke` checks the latency protocol.
- `prepare()` alone reads it and fixes the factor, the voice rate, buffers
  and the latency until the next `prepare()`. **Never choose it from
  `sampleRate()`**: a session must sound and report latency the same way
  whatever its rate.
- Set every frequency and time constant for the voice rate, and normalize
  noise to its band, so Off and 2x sound the same below about 10 kHz.

## 6. Guardrails

### 6.1 Smooth transitions

A velocity-sensing pickup (a derivative) turns any step in a string's
state into a click. Rowan's three note-to-note clicks each needed their
own fix:

- **Choke:** bring the damping on over a few milliseconds and slew the
  loop gain by at most about 0.5·2π/N of itself a sample (N the period);
  500 dB/s switched on in one tick is 12 dB a pass at E1, a dull thump.
- **Steal or retrigger:** play out what the voice added over its last
  1.5 ms, mirrored about the stop and faded by a half cosine. Never hold
  a single raw sample (a low pulse up to 0 dBFS).
- **Glides and legato:** keep the key's level following the sounding
  pitch; scale a hammer-on tap by register and velocity, as the string's
  own velocity at the pickup would be.
- **Slides:** a loop that lengthens faster than one sample a sample reads
  itself backwards; limit it, and slew swept dispersion.

### 6.2 Block-size invariance and determinism

`plugin.<name>.blocks` and `.reset` check these:

- State shared across voices (a global LFO, the pedal's held count) is
  computed per frame or per fixed tick, never once per block.
- Every random source is seeded (per key and velocity for a voice's noise,
  a fixed seed for per-key scatter dealt once).
- No voice reads another's mid-block state; couplings (a sympathetic harp)
  go through a bus filled in frame order.

### 6.3 Real time

`process` and everything it calls allocate nothing, lock nothing and do no
I/O (the script compiler refuses most of it). Size every voice buffer for
the worst case (lowest note, 2x) in `prepare()`.

### 6.4 The listening pass

Metrics on peak-normalized single notes miss:

- the overall brightness of the instrument played, against the reference
  played the same way;
- the hammer, knock or clank level in live chord playing (fine on one
  note, too loud in ten);
- the dynamic curve's feel under the hand: soft notes too quiet or the
  top too compressed;
- rings and whistles (§2.2), clicks between notes (§6.1), and a played
  chord or ragtime passage's peak against 0 dBFS.

Render short demos (a progression, a run, a drag) from the factory
patches and hand them over with the numbers.

## 7. Verification checklist

With `TMPDIR` short (`TMPDIR=/tmp`):

```sh
cmake --build build/dev --target plugin-<name> -j4
ctest --test-dir build/dev -R 'plugin\.<name>\.' --output-on-failure
build/dev/plugins/common/clap-bench build/dev/plugins/clap/<Name>.clap com.suppleaudio.<name>
build/dev/plugins/common/clap-worstblock build/dev/plugins/clap/<Name>.clap com.suppleaudio.<name>
cmake --build build/gcc -j4                      # the whole tree: -Wshadow
ctest --test-dir build/gcc -R 'plugin\.<name>\.' --output-on-failure
cmake --build build/rtsan --target plugin-<name> semantic-conformance clap-unload-probe \
      steppe-sandbox script-export-kit -j4
ctest --test-dir build/rtsan -R 'plugin\.<name>\.' --output-on-failure
tools/ci/format.sh --check
python3 tools/license-check/check.py
tools/validator/run.sh build/dev/plugins/clap/<Name>.clap
python3 tools/reaper-check/check.py --build-dir build/dev --plugin com.suppleaudio.<name>
gh workflow run build.yml --ref <branch> -f platforms=all   # native CI before merge
```

`clap-worstblock` takes `--rate`, `--block`, `--runs` and `--scenario`
(`chord4`, `retrigger4`, `chord6`, `pedal16`, `arp16`, `drag`; `steady`
for an effect). It reports timings without judging them, and exits 1 only
on a failure or a non-finite sample.
