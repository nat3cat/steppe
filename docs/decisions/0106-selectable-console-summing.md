# ADR-0106: Selectable console summing

**Status:** Accepted, 2026-12-02. Stage 1 (the DSP library `libs/everyconsole`,
its vendored reference and tests) and Stage 2 (model, engine, commands and
GUI) are implemented. Amends ADR-0019 §6, §9 and §11 and builds on ADR-0066
§6 (Unity staging). Contracts: `docs/specs/session-model.md`,
`docs/specs/engine.md`, `docs/specs/command-bus.md` (generated references)
and `docs/specs/gui.md`.

## Context

Every strip has Console 9 built in (ADR-0019), switchable only between on
and a level-matched linear "off" (`project.console9`). Airwindows has made
several consoles, each a matched encode (Channel) and decode (Buss) curve
with its own summing character, and EveryConsole collects them in one
plug-in. Users want to pick the console, and to pair an encode from one with
a decode from another, as EveryConsole allows. Two obstacles:

- The curves differ in small-signal slope: Console 6's encode has slope 2
  and its decode ½, ConsoleZero's 1.414 and ⅔; Console 9 needed ADR-0066's
  Unity staging. Mixing any two at Airwindows' own scaling changes the mix
  level by up to several dB.
- Two curves grow without bound past a crest: the original ConsoleChannel
  cubic folds back beyond 0.7635 and its Buss cubic and PurestConsole 3's
  ninth-degree polynomials run away on a hot sum. A buss input sum can be
  far above 0 dBFS, so the decodes need input clamps.

The EveryConsole VST itself is also not a usable reference for most
algorithms: `EveryConsoleProc.cpp` (lines 19 and 199) selects with
`int console = (int) A*11.999;`, which is `((int) A) * 11.999`, so only case
0 (A < 1) and case 11 (A = 1) ever run, whatever the display says.

## Decision

1. **Two project fields.** `project.console_encode` and
   `project.console_decode`, each one of `none | console9 | original |
   sin_asin | console6 | console7 | bshifty | console_zero`, both defaulting
   to `console9`. Writers emit `supple.project/2.24`. The old
   `project.console9` bool stays readable and is written as
   `encode ≠ none ∨ decode ≠ none` so an older reader keeps the nearest
   behaviour; a 2.24 reader ignores it when either new field is present. Older
   files migrate `console9: true` to `console9`/`console9` and `false` to
   `none`/`none` (identical audio: ADR-0019 §6's linear stages are `none`).
2. **Stage placement is ADR-0019's, unchanged.** The encode is every strip's
   channel stage (end of channels and busses, every send encoder); the decode
   is every buss's and master's input stage. There is no decode at a channel
   input and no encode after a master. A stem is the strip's encoded output
   through a neutral decode of the project's `console_decode`. One encode and
   one decode algorithm apply project-wide, so every summing input carries the
   same encoding. `none` is the level-matched linear stage (Console 9 off).
   Changing either field is a plan rebuild with the usual 10 ms crossfade;
   the dither streams continue across it (`carry`). *(Stage 2 note,
   2026-12-02: within Console 9/`none`, within the everyconsole algorithms,
   and from an everyconsole algorithm into Console 9 the new stage continues
   the old one's streams. From Console 9 into an everyconsole algorithm it
   continues that stage's own last everyconsole streams instead, because
   `libs/console9` exposes no stream state; the result is still
   deterministic. Switching back during a fade reverses it from where it
   stands; a third choice fades afresh from the current stage.)*
3. **The DSP.** Console 9 stays in `libs/console9`. The six other algorithms
   are `libs/everyconsole` (`supple::everyconsole`): `Original` (EveryConsole
   0/1), `SinAsin` (2/3), `Console6` (Console6Channel/Buss, the Herbie
   reformulation rather than EveryConsole's `pow` form), `Console7` (6/7),
   `BShifty` (8/9 = PurestConsole3Channel/Buss) and `ConsoleZero` (10/11).
   Same guarantees as `libs/console9`: `SUPPLE_RT`, no allocation, locks,
   syscalls, filters or sample rate; nonfinite input is 0; upstream's denormal
   guard, xorshift32 streams seeded by `seedsFor` (console9's derivation) and
   float-only dither. `Staging::Native` is upstream's arithmetic exactly and
   is null-tested bit for bit; `Staging::Unity` is what the engine uses.
4. **Unity level matching.** Every Unity encode and every Unity decode has a
   small-signal slope of exactly 1, so all 64 encode × decode choices
   (including `console9` and `none`) are level-matched for small signals
   (tested: the 36 everyconsole pairs within 0.002 dB, measured 0.00029 dB,
   and each curve against Console 9 Unity on the other side):
   - **Console 9** (ADR-0066 §6): encode `x·g·0.618` into a curve of slope
     φ; decode curve of slope 0.618 then ×φ.
   - **Console 6:** encode `u = x·g·0.5`, clamp ±1, `u(2 − u)` (slope 2, so
     1 overall); decode clamp ±1, `y / (1 + √(1 − y))` (slope ½), then ×2.
     The matched pair is the identity to 3.3e-15 for |x| ≤ 1.9 (±2 at most).
   - **ConsoleZero:** encode `u = x·g / 1.4137166941154`, clamp ±1.4137166941154,
     `(u/2)(2.8274333882308 − u)` (slope 1.4137…, so 1 overall); decode clamp
     ±2.8, `2y / (3 − y)` (slope ⅔), then ×1.5.
   - **SinAsin, Console7:** slope 1 already; upstream clamps kept (±π/2 and
     ±1; ±1.097 and ±1).
   - **Original:** slope 1 already. Encode clamps at ±0.7635231934029856 =
     1/√(3·0.83³), the cubic's stationary crest (beyond it the curve folds
     back); decode clamps at ±1 (the cubic grows without bound).
   - **BShifty:** slope 1 already. Encode clamps at ±2.0458081538970943, the
     first zero of the polynomial's slope; decode clamps at ±1 (`x⁹/32` grows
     without bound).
   The encode's fader gain multiplies before the curve, as Console 9 Unity
   does. With these clamps every Unity stage is bounded for any input
   (decode peak ±42, ConsoleZero at its upstream ±2.8 clamp). Matched pairs
   other than SinAsin and Console 6 are not inverses; up to 0 dBFS a single
   track through them changes level by at most −4.4 dB (Original, whose encode
   clamps at −2.34 dBFS), +1.3 dB (BShifty), −0.36 dB (Console7) and
   +0.21 dB (ConsoleZero). That is their character, not a staging error.
5. **Reference.** The unmodified upstream `Console9Channel`, `Console9Buss`
   (and its mono AU reference text), `EveryConsole`, `Console6Channel`,
   `Console6Buss`, `PurestConsole3Channel` and `PurestConsole3Buss` sources
   (commit `3db867bb543dc19a334e77736873a3010e7ffa97`, MIT) live together in
   `third_party/airwindows-everyconsole/` and build only as test targets
   against our own VST2 stand-in. Because of the `(int) A*11.999` bug the
   EveryConsole null covers cases 0 and 11 only; Console 6 and BShifty null
   against their own plug-ins, and every stage is also checked against
   independent statements of its equations. The bug is recorded in that
   directory's README; the files are not patched.
6. **Mixer UI.** The mixer header shows `Encode` and `Decode` dropdown
   buttons; each opens a menu of the eight choices (None,
   Console 9, Original, Sin/Asin, Console 6, Console 7, BShifty, Console
   Zero) and sets the project field through the command bus, so it is undoable
   and scriptable. The two buttons replace the Console 9 on/off toggle.

## Consequences

- Projects that never touch the fields sound exactly as before (`console9`
  both ways is today's path).
- A mismatched pair is a deliberate sound, not an error: it is level-matched
  but not transparent; commands and the skill say so.
- Stems decode with the project's decode, so they still do not sum exactly
  to the master (ADR-0019 §10).
- Stage 2 adds the fields, migration, round-trip tests, the engine's choice
  of stage type per strip, real-time/offline bit-equivalence tests for each
  algorithm, the commands and generated references, and the GUI.

## Alternatives considered

- **One `console` field of matched pairs.** Simpler, but it forbids the
  cross-pairings EveryConsole exists for; with Unity staging a mismatched
  pair costs nothing in level, so there is no reason to forbid it.
- **Airwindows' own (Native) scaling in the engine.** Faithful to each
  plug-in in isolation, but switching or mixing algorithms would move the mix
  level by several dB, and Console 9 already runs at Unity (ADR-0066).
- **Per-strip algorithms.** Possible for the decode (each buss decodes its
  own sum), but every input to a sum must carry the same encoding, which a
  per-strip encode would break silently. Project-wide first; a per-buss
  decode can be added later without changing the file fields' meaning.
- **EveryConsole's `pow` form of Console 6.** Its `1 − (1 − x)^0.5` loses
  precision near zero; the Console6Channel/Buss Herbie reformulation is
  upstream's own fix and nulls against those plug-ins.
- **Repeated products for BShifty.** Faster than `std::pow`, but they round
  differently in most samples, so the port would no longer null against
  PurestConsole 3.
