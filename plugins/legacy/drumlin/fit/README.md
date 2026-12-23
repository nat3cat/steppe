# drumlin-fit

Offline fitting and measurement tools for Drumlin (`plugins/legacy/drumlin`).
Drumlin plays no samples: its engine is driven by the fitted numbers in
`plugins/legacy/drumlin/script/kit_data.h`, which `drumlin-fit` writes.

Two tools live here:

- **`drumlin-fit` (`fit.cpp`)** — compiles `../script/drumlin.cpp` directly
  as C++, so what it fits and scores is sample-for-sample what the plugin
  plays. Build it optimized (`cmake --build build/release --target drumlin-fit`).
  It is built with the test tree and never run by CTest: reference
  recordings stay outside the repository (`docs/specs/legacy-fitting.md`).
- **`analyze.py`** — numpy-only Python analyzer implementing the same
  recording/render measurements and `score` metric for side-by-side
  dissection and closed-loop calibration checks.

## Recordings

The kit was fitted to the files in the `OH` folder of the
[Salamander Drumkit](https://archive.org/details/SalamanderDrumkit), version 1,
by Alexander Holm ([licence and credit](../../../../THIRD_PARTY.md#recordings-the-instruments-were-fitted-to)).
`kit_data.h` holds what was measured in them: partials, bands of noise and their
decays, no audio.

One hit per file, 48 kHz stereo (a pair of overhead microphones), named:

```
<articulation>[_OH]_<layer>_<n>.wav
```

where `<layer>` is one of `Ghost`, `PP`, `P`, `MP`, `F`, `FF` and `<n>` is
the hit's index among that layer's round-robin takes.

- **Drums, cowbell, room and sympathetic fits** target every take of a
  layer together, so the render sits inside the drum's natural hit-to-hit
  spread rather than matching one take.
- **Cymbal fits (`fit-cymbals`)** read each layer's first take
  (`<name>_1.wav`) directly without averaging takes (two cymbal takes can
  differ by 15 dB in a band, and their average matches neither).

## Verbs

### `drumlin-fit`

```sh
drumlin-fit fit-cymbals <oh_dir> [--renders DIR] [--verbose 1]
drumlin-fit sheet-check [<spec>]
drumlin-fit cuts [<spec>] [--seconds S]
drumlin-fit seed <spec> [--rounds N] [--moderounds N] [--parts 012] [--taus 0|1]
                        [--modes 0|1] [--blooms 0|1] [--step X] [--verbose 0|1] [--threads T]
drumlin-fit fit <spec> [--evals N] [--seed S] [--sigma X] [--threads T]
drumlin-fit score <spec>
drumlin-fit render <spec> <dir>
drumlin-fit listen <spec> <dir>
drumlin-fit floor <spec>
drumlin-fit judge <spec> <dir>
drumlin-fit emit [<spec>]
drumlin-fit bench <spec> [--rate Hz] [--block frames] [--seconds S]
```

Any spec-taking verb also accepts `--sympathetic X` (default `0`, off; pass
`--sympathetic 1` when fitting sympathetic coupling so a stroke's render
includes the other drums' answers). Spec-based renders run with the room on
and with Humanize and the velocity law off, because each target is scored
at its recordings' own level.

- **`fit-cymbals`**: fits all ten cymbals (40 layers) directly from
  `<oh_dir>`, writes the kit's code to stdout and the per-layer
  report to stderr ([Cymbal fitting](#cymbal-fitting-fit-cymbals)).
- **`sheet-check`**: verifies single-partial overlap-add IFFT accuracy
  against an analytic sine (at 44.1, 48 and 96 kHz) and checks passive
  decay to rest across all ten cymbals from 44.1 to 192 kHz. Runs on the
  compiled-in kit when `<spec>` is omitted.
- **`cuts`**: checks sample-for-sample block-split invariance across
  control ticks at 44.1, 48 and 96 kHz. Runs on the compiled-in kit when
  `<spec>` is omitted.
- **`seed`**: direct engine-in-the-loop initialization before CMA-ES,
  writing `<spec>.best`. Sets mode amounts and ring times first (each mode
  alone vs everything else in a narrow slot), then fits each noise band's
  fast and slow amounts and decay times in parallel over several damped
  rounds (bounded at 4× the recordings' band level, stopping 60 dB under
  the peak).
- **`fit`**: CMA-ES search over the spec's `free` and `near` fields on
  `--threads` threads (default: hardware concurrency), minimizing the
  weighted score plus the velocity term, and writing `<spec>.best`.
- **`score` / `render` / `listen` / `judge`**: `score` evaluates the spec
  as loaded; `render` writes `r<recipe>_l<layer>.wav` and prints the score;
  `listen` writes `r<recipe>_l<layer>_listen.wav` alternating recording and
  render twice (20 ms pre-roll, up to 3 s each); `judge` scores pre-rendered
  `r<recipe>_l<layer>.wav` files from `<dir>` against the spec's targets.
- **`floor`**: scores each take in a target against the next take in its
  set — the irreducible take-to-take floor a render can aim for.
- **`emit`**: prints the spec's kit as the script's code, `kit_data.h`; without
  a spec, the kit that is compiled in.
- **`bench`**: times the engine block by block (default 96 kHz, 128 frames,
  6 s) across four stress scenes (busy bar of all pieces, all pieces at
  once, six pieces twice a second, and both rides' bow/bell/edge with kick,
  snare and hat). Run on Debug (`build/dev`) on an idle machine; the
  built plugin's own check is `clap-worstblock` (`docs/specs/legacy-fitting.md`).

### `analyze.py`

```sh
analyze.py measure <wav_dir> [--sfz <dir>] [--out measurements.json] [--jobs N]
analyze.py file <wav>
analyze.py curves <measurements.json> [--out synthesis_curves.json]
analyze.py compare <ref.json> <render.json>
analyze.py score <ref.wav> <render.wav> [--longest S]
analyze.py summary <measurements.json>
```

## Spec files

A spec is plain text, one directive per line, `#` for comments. Relative
paths resolve against the spec file's directory.

| Directive | Meaning |
|---|---|
| `object <n>...` / `recipe <n>...` / `kit` | Scope written to `<spec>.best` |
| `set <field> <value>` | Fix a field to a value |
| `load <file>` | Load `<field> <value>` pairs from an earlier `.best` or base file |
| `free <pattern> <low> <high> [log]` | Free fields matching `<pattern>` (`*` wildcard; `log` searches ratio space) |
| `near <pattern> <minus> <plus>` | Free within `[val − minus, val + plus]` |
| `near <pattern> <ratio> log` | Free within `[val / ratio, val × ratio]` |
| `target <recipe> <layer> [open=<0..1>] [weight=<w>] <wav>...` | Target layer and its take files (`*` globs filenames); `open` sets hi-hat pedal position |
| `weights <hit> <body> <level> <fine> <crest> <stereo> <ring> <velocity> [<wave> [<tone>]]` | Score weights (default `1 1 1 1 1 1 1 0.5 0 0`) |
| `window <before> <longest>` | Seconds compared before and at most after the hit (default `0.010 2.0`) |
| `texture <w>` / `tail <w>` / `attack <w>` / `wash <w>` / `flutter <w>` | Optional cymbal-sustain score terms averaged with the six base terms (default `0`) |
| `ring bin` / `ring rank [<slack>]` | Ring penalty mode: exact bin match (default) or prominence rank per third-octave (default slack 6 dB) |

Amounts below `−119 dB` are treated as silent and stay fixed under `near`.

### Field names

Matches `fieldOf()` in `fields.h`:

- **Piece (`m<o>`):** `modes`, `bands`, `hp`, `lidHz`, `lidMs`, `pan`,
  `offsetMs`, `offsetSpread`, `shimmer`, `shimmerHz`, `chokeMs`, `grab`,
  `sheetModes`, `sheetQSpread`, `sheetSeed`, `drawModes<0..2>`,
  `drawSigma<0..2>`, `ildFast<0..2>`, `ildSlow<0..2>`, `common<0..2>`,
  `choke<0..2>`.
- **Piece modes (`m<o>.mode<b>`):** `hz`, `ms`, `phase`, `wire`, `side`,
  `glide`, `early`.
- **Piece bands (`m<o>.band<b>`):** `hz`, `q`, `fastMs`, `slowMs`, `part`.
- **Recipe (`r<n>`):** `object`, `layers`, `wires`, `track`.
- **Recipe layer (`r<n>.l<k>`):** `vel`, `level`, `volume`, `contact`,
  `bend`, `bendMs`, `damp`, `dampMs`, `thump`, `thumpMs`, `body`, `draw`,
  `sheetMix`, `click`, `common<0..2>`, `fastMs<0..27>`, `slowMs<0..27>`,
  `turbMs<0..27>`, `ild<0..27>`, `turb<0..27>`, `bloomMs<0..27>`,
  `beta<0..27>`, `bloomFast<0..2>`, `bloomSlow<0..2>`, `mode<0..13>`,
  `fast<0..27>`, `slow<0..27>`.
- **Hi-hat pedal law:** `hat.fast<step>.<band>`, `hat.slow<step>.<band>`,
  `hat.turb<step>.<band>`, `hat.modeMs<step>`.
- **Room & taps:** `room.low`, `room.high`, `room.wet`, `room.cut`,
  `room.floor`, `tap<0..3>.ms`, `tap<0..3>.db`.
- **Sympathetic & humanize:** `sym.<from>.<to>`, `wiresym.<from>.<snare>`,
  `human.level<family>`, `human.hit<family>`, `human.body<family>`,
  `human.bands<family>`, `human.decay<family>`, `human.pitch<family>`,
  `human.place<family>`.

## The score

Each render is onset-aligned with every take in its target set and scored
against each take, then averaged across the set (each component in dB):

- **`hit`**: 28-band levels in 6 ms frames around the hit.
- **`body`**: 44-band levels from 25 Hz in 43 ms frames, later frames
  weighted less.
- **`level`**: RMS level in 8 ms windows every 2 ms, down to 50 dB under
  the peak (stopping above the long room tail so a search does not stretch
  a drum's ring to cover room decay).
- **`wave`**: `10 × (1 − correlation)` of the attack waveform (default
  weight `0`). Uninformative on cymbals, but drums repeat phase hit-to-hit
  (a kick to ~0.1): a small weight (`0.15`) sets mode phases and prevents
  inverted polarity (scores `> 10`).
- **`fine`**: body spectrum in 23 Hz bins (what the coarse bands blur).
- **`crest`**: peak-to-RMS ratio in 5 ms windows across the hit.
- **`stereo`**: ILD and `6 × correlation` error in three ranges (40–300 Hz,
  300 Hz–3 kHz, 3–16 kHz) at hit and sustain, gated by energy share (full
  weight at ≥ 1 % of recording energy, zero at ≤ 0.01 %, ignoring stand
  rumble below 300 Hz).
- **`ring`**: invented narrow tones absent from the recordings (below).
- **`velocity`**: dynamic-step trend errors (hit brightness, body
  brightness, crest, centroid) relative to the hardest layer.
- **`tone`**: the same four measures per layer against its own takes
  (printed as `TONE` lines; give single-layer fits a tone weight around
  `0.6` so brightness does not drift).
- **Optional cymbal-sustain terms** (default weight `0`, used when
  scoring or judging cymbal sustains with `score`/`judge`):
  - **`texture`**: rank-sorted partial prominence error per third of an
    octave (300 Hz–12 kHz, from 60 ms on), distinguishing pitched partials
    from smooth noise regardless of exact partial frequencies.
  - **`tail`**: 12-band levels in 43 ms frames from 2 s to window end, down
    to 40 dB under the tail's peak.
  - **`attack`**: 7 bands (1.1–21 kHz) across four spans of the first 15 ms
    (to 1, 3.5, 8 and 15 ms, averaged over 2.7 ms frames 0.5 ms apart).
  - **`wash`**: unweighted 12-band frames from 30 ms to 2 s (down to 50 dB
    under peak), capturing crash bloom and high-end hold.
  - **`flutter`**: third-octave level churn (1–8 kHz) around each band's
    smooth parabolic dB decay from 0.3 to 3.5 s.

Levels below the peak by 60–70 dB clamp to that floor. The reported total
is the weighted mean of the base terms plus `ring`.

### The ring penalty

A **ring** is a thin, whistling tone in a render that the real instrument
does not have. Band maps are too wide to see it and `fine` averages over
thousands of bins, so one sharp partial slips past both while jumping out
to the ear.

- **Cause:** putting a pure mode on a smeared partial, giving a mode a
  longer decay than the surrounding noise, or making a noise band narrower
  than its spacing.
- **Bin rule (`ring bin`, default):** over four spans (5–60 ms, 60–250 ms,
  250 ms–1.5 s, 1.5–6 s) using spectra up to 8192 points, measure each
  bin's prominence over its third-octave mean. The recordings' maximum
  prominence (widened ±1 bin) sets the allowed ceiling; excesses more than
  10 dB above that ceiling (noise's own random peaks reach ~10 dB) are
  summarized as the RMS of the worst handful in the worst span. Any
  partial present in any take costs nothing.
- **Rank rule (`ring rank [<slack>]`):** dense cymbal sustains have
  hundreds of partials whose exact frequencies differ even between takes
  or cymbals. With `ring rank` (default slack 6 dB), a peak is also
  allowed if it stands out no further than the recordings' same-ranked peak
  in that third of an octave. `score` prints both `ring` (active rule) and
  `ringbin`. Pair `ring rank` with `texture` when scoring cymbals so a lone
  whistle on smooth noise is still caught.
- **Thresholds:** `< 1` means no ring; up to `2` passes; above `2`,
  listen and refit.

## Staged drum fitting

A drum piece has ~200 parameters and will not converge in a single global
search. Fit in stages, each with few free variables and many evaluations:

1. **`floor`** every piece to establish the take-to-take target.
2. **Base model** from `analyze.py`: picked modal partials, log-spaced
   noise bands above them, stereo measures and layer velocities.
3. **`seed`** all layers of the piece's main stroke together, then its
   secondary strokes with decay times held (`--taus 0`).
4. **Room** (once the driest pieces are seeded): fit `room.wet`, `room.low`,
   `room.high`, `room.cut` and tap levels against cross-stick, closed
   hi-hat, cowbell and kick, then `load` it into every later spec. Set
   `room.floor` rather than fitting it: an un-high-passed early reflection
   at 3.75 ms creates a 133 Hz comb notch (right on the rack tom) that the
   real overheads do not have and forces the optimizer to boost that drum
   unnaturally.
5. **Shared piece scalars** across all targets: mode rings, `early`,
   `phase` (drums) or `side` (metals), part stereo, pan, lid, and per-layer
   contact, level, bend, damping and thump. Re-`seed` the bands
   (`--modes 0 --blooms 0`) afterward because the scalars shifted their
   foundation.
6. **Per-layer polish**: each layer alone with `near` on mode/band amounts,
   swells and stroke scalars (~4000 evals), then a second pass with a
   `tone` weight (`0.6`) so brightness and crest track the recordings.
7. **Sympathetic coupling**: remove any guest partial (e.g. a rack tom
   fundamental under a snare), load the answering drum's fit, and fit
   `sym.<from>.<to>` / `wiresym` in stage 5 with `--sympathetic 1`.
8. **Audit and emit**: check `score` (and every layer's `ring`), audition
   with `listen`, write `emit`'s output to `kit_data.h`, rebuild, and
   re-`score` with no `load` lines to confirm the compiled-in kit matches.

### What a later drum pass must hold fixed

- **Stereo image:** a free tone search trades brightness against stereo ILD
  and correlation. Keep `pan`, `ildFast`/`ildSlow` and `common` tightly
  bounded around the first fit (±8 pan units, ±2.5 dB ILD, ±0.3 common).
- **Wires-off snare ring:** the recording decays in two stages (head ring
  over ~60 ms, then shell/room 40–50 dB down for ~0.5 s). A single
  exponential mode chases the quiet tail unless the fundamental's ring is
  held at its first-20 dB decay time.

## Cymbal fitting (`fit-cymbals`)

All ten cymbals (40 dynamic layers across hi-hat, rides, crashes, chinas,
splash and accent bell) are fitted directly from the overhead WAV directory
with:

```sh
build/release/plugins/legacy/drumlin/fit/drumlin-fit fit-cymbals <oh_dir> [--renders DIR] [--verbose 1]
```

It runs in ~20 seconds, prints the whole `kit_data.h` to stdout and
a per-layer report to stderr. Each layer is measured in closed form from
its first take (`<name>_1.wav`) with no take averaging, no cross-layer
sharing, no render-in-the-loop search and no room.

1. **Alignment.** Slice from 48 frames before onset (first frame over 5 %
   of peak) for up to 2.8 s (stopping 60 ms before file end).
2. **Body modes.** Search the spectrum (80 ms–1.4 s; 8–280 ms for brief
   strokes) for peaks standing 12 dB (13 dB for brief) over local median,
   strongest first, spaced by at least 18 Hz / 1.5 % (25 Hz / 2 %), up to
   each articulation's count and ceiling in `kCymTargets` (16 modes to
   2.8 kHz on closed hat and chick; 24 to 1.6–2.4 kHz on other hat steps,
   crashes and splash; 20 to 1.6 kHz on chinas; 32 to 2.4 kHz on ride edge;
   48 to 3.8 kHz on ride bows, 4.5 kHz on ride bells and 10 kHz on accent
   bell). Measure each mode across five windows (four for brief) for ring,
   rise (`riseMs` when window 2 or 3 peaks), stereo channels and right-channel
   lead (`turn`). Cap a band's modes at 0.72 of band energy in any of four
   window spans.
3. **Bands.** Measure the 28 quarter-octave bands across ten windows to
   2.6 s (eight to 650 ms for brief strokes), subtracting 0.9 of the body's
   energy (floored at 0.05 of the recording). Spectral peakiness (95th
   percentile over median, early and late) sets the continuum's share and
   its decay ratio against the partials. Fit partials and continuum jointly
   on a 28-ring grid around an initial weighted log-linear estimate, adding
   bloom when a band peaks in window 3 or later; excess energy in the first
   two windows sets `fast` and `fastMs`; windows 2–7 set `ild` (clamped to
   ±3.5 dB). Above 15 kHz, rings are bounded by air absorption and flat
   noise-floor tails are subtracted first. A band with only one window
   above its floor keeps its first ring estimate and stays under the
   measured windows so run-back amounts never blow up.
4. **Window laws.** Crashes, ride bows/edge, splash and open hat use Hann
   windows throughout (law `b`). Other hi-hat steps, chick, foot splash,
   bells and chinas (law `c`) use a first window flat over its first third
   (preserving the full onset) and allow a continuum ring nearly as long as
   the partials where the spectrum is smooth; closed hat and chick
   (`brief`) end at 650 ms with no bloom.
5. **Draws.** Each layer targets a sheet draw (`setDraw`: partial count and
   dB spread from `kCymTargets`); a piece's distinct draws become its
   `setDraw` table.
6. **Voice pooling.** Layers keep their own bodies. Modes from different
   layers within 0.15 % (≥ 1 Hz) snap to the loudest one's frequency so
   overlapping strokes add into the same voice instead of beating. Step 9's
   damped lines never move a body mode: they snap onto an existing mode if
   within tolerance and otherwise pool only among themselves, keeping
   `sheetMix = 1` layers bit-identical.
7. **Hi-hat pedal law.** `hatSlow`, `hatTurb`, `hatFast` and `hatModeMs`
   take each pedal step's hard-stroke rings from step 3 (before step 9
   modifies short strokes) and apply isotonic regression in log space so
   decays rise monotonically from closed to open. A stroke still rings at
   its own layer's numbers; the tables only scale decay when the pedal
   moves during a ring.
8. **Decay-time rule (`sheetMix`).** No articulation is named. Measure each
   recording's Schroeder backward-integrated 40 dB decay time from 48 frames
   before onset (subtracting the quietest 20 ms noise floor after onset and
   truncating at the first 20 ms within 6 dB of that floor), then set:

   ```
   sheetMix = clamp((decay − 240 ms) / (1250 ms − 240 ms), 0, 1)
   ```

   (`kDecayNoiseMs`, `kDecaySheetMs`). A 2048-point sheet frame is 43 ms
   and a partial rings ≥ 15 ms, so strokes gone inside 240 ms play as
   time-domain grain (`sheetMix = 0`), strokes ringing ≥ 1250 ms play
   entirely through the Weyl sheet (`sheetMix = 1`), and intermediate
   strokes blend smoothly in power. Using 40 dB (rather than 30 dB) cleanly
   separates short hi-hat steps from the splash:

   | Stroke (first take) | Decay time (ms) | `sheetMix` |
   |---|---:|---:|
   | Closed hat, soft / hard | 201 / 214 | 0 / 0 |
   | Pedal chick | 218 | 0 |
   | Hat step 1 (`SemiOpen1`), soft / hard | 385 / 294 | 0.14 / 0.05 |
   | Hat step 2, soft / hard | 632 / 710 | 0.39 / 0.46 |
   | Hat step 3, soft / hard | 568 / 743 | 0.32 / 0.50 |
   | Hat step 4, soft / hard | 881 / 976 | 0.63 / 0.73 |
   | Hat step 5, soft / hard | 1492 / 1339 | 1 / 1 |
   | Hat steps 6 and 7 | 2535–4571 | 1 |
   | Open hat (three layers), foot splash | 6463–7309 | 1 |
   | Splash, soft / hard | 2088 / 1295 | 1 / 1 |
   | Rides, crashes, chinas, bells | 3514–10080 | 1 |

   The default Half Open (45 %: 0.4 of step 3 + 0.6 of step 4) blends
   `sheetMix` 0.51 (soft) to 0.64 (hard).

9. **Short-stroke lines and time-domain grain (`sheetMix < 1`).** Layers
   with `sheetMix = 1` skip this step completely. For `sheetMix < 1`:
   - *Group onsets:* for each band group (low, mid, high), measure how long
     band power (Hann windows of 1024, 256 and 128 frames, hop 8) takes to
     reach within 6 dB of its peak in the first 80 ms. Stick strikes land
     in 0–4 ms; a pedal chick's plates take 7–15 ms to close.
   - *Damped metallic lines:* in every group with onset ≤ 6 ms
     (`kLineOnsetMs`), search the spectrum of the first half decay time
     (60–500 ms from 1 ms after onset, Hann) across 150 Hz–16 kHz
     (`kLineLowest`, `kLineHighest`) for peaks ≥ 9 dB (`kLineStands`) over
     the median within ±5 % (≥ 80 Hz), strongest first, spaced ≥ 0.5 %
     (≥ 2.5 bins) from existing modes/lines, up to the 48-mode body limit.
     For each line:
     - *ring*: log-linear fit across the span shifted by 0, ¼, ½, 1, 2 and
       4 span lengths (spans where the line still stands out, within 30 dB
       of the first, capped by total later-span power), bounded to
       15 ms–0.35 s (scaled by `decay / 210 ms` above 210 ms);
     - *rise*: 1.5–30 ms on an 8-point grid (≥ 1.45× group onset), matched
       to the recording's Hann-vs-onset-falling ratio so lines do not
       whistle over the stick attack;
     - *level*: Hann-span energy (5 bins minus local median) for a unit
       line of that ring and rise, scaled by `√(1 − sheetMix)`, with stereo
       channels and `turn` measured as for a body mode.
     Re-run step 2's 0.72 cap (including the earliest windows) and step 3
     so bands surrender the energy now carried by lines. (On this kit: 28
     and 15 lines on closed hat soft/hard, 24–37 on steps 1–4, 0 on chick.)
   - *Time-domain envelopes & swells:* measure each band under width-matched
     Hann windows (128 frames above 6 kHz to 2048 below 700 Hz, 1/8-window
     hop, over 2.2 decay times) and fit the engine's tick-by-tick envelope
     beside the body's modes and lines (in dB, weighting the first 30 ms
     heavily, down to 50 dB under peak). Fit each group's attack/body
     swells (`setBloom`, 0–40 ms), taking a swell only when it earns its
     length and capping attack swell at `3 ×` group onset
     (`kSwellPerOnset`) so stick attacks stay crisp (0 ms on closed hat F's
     high band) while the pedal chick keeps its 22/30 ms plate-closing
     swell. Under those swells, re-fit each band's attack and body rings
     (with wider partials/continuum balance and ring bounds in proportion
     to `1 − sheetMix`).
   - *Click:* above 11.6 kHz, compare the recording's loudest 32-frame Hann
     window in the first 2 ms against the fit's loudest of the first three
     ticks; excess past 4 dB sets `click` (up to 8× on sample 0, falling
     over one tick) while deducting up to 60 % of that energy from the
     high-band attack.
   - *Channels:* `common` per group is the zero-lag stereo spectral
     correlation over the decay time (100–600 ms), clamped to 0.95.
   Emitted as `setGrain(l, sheetMix, click, common…)`.
10. **Level.** Match each layer's dry engine render to its recording's RMS
    over the first 1.5 s.

Stderr reports, per layer: mode and line counts, band RMS error (overall
and low/mid/high bias within 45 dB of peak), decay time and `sheetMix`, and
for `sheetMix < 1` the time-domain RMS error, peak-tick delta, `click`,
swells, group onsets and `common`. `--renders <dir>` writes `<name>_fit.wav`
and `<name>_ref.wav`; `--verbose 1` prints every `BAND` and `MODE` line.

### After a fit

1. Write the emitted code to `plugins/legacy/drumlin/script/kit_data.h`.
2. Run `tools/ci/format.sh`, rebuild `drumlin-fit` and `plugin-drumlin`.
3. Run `drumlin-fit sheet-check` and `drumlin-fit cuts`, then the plugin's
   `dev`, `gcc` and `rtsan` CTest suites.
