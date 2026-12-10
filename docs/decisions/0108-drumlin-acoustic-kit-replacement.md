# ADR-0108: Drumlin becomes an acoustic drum kit, replaced in place

**Status:** Accepted, 2026-12-08; implemented (`plugins/drumlin`). Amends
ADR-0047 decision 5, which named Drumlin "the drum machine". Builds on
ADR-0033 (licensing) and on `plugins/FITTING.md` (no audio in the
repository, no brand names; moved to `docs/specs/fitting.md` on 2026-12-09).
Contracts: `docs/specs/drumlin.md`; `docs/specs/effects.md` (the stock
plugins' identifiers, unchanged).

## Context

Drumlin (ADR-0047, 2026-10-29) was a drum machine: sixteen pads, each on a
MIDI note of its own, playing thirty-two sounds in a classic and a studio
kit. Each sound was a recipe (resonant modes, bands of noise, a modelled
EPROM, DAC and clock) fitted by `plugins/drumlin/fit` to recordings of
drum machines.

Those recordings came from a commercially licensed sample library with
restrictive terms. No audio from it ever entered the repository: only
fitted numbers did (`plugins/FITTING.md` §1), and a synthesis fitted to
measurements is not a copy of a recording. The maintainer chose not to
rest a stock plugin on that argument all the same, and to have Drumlin
fitted to a reference whose licence plainly allows it.

Such a reference was at hand for drums: a Creative Commons licensed library
of one acoustic stave-shell kit and its cymbals, one hit a file, recorded
by a stereo pair overhead, in up to four dynamic layers of 3 to 20
round-robin takes each (536 files). It is another instrument altogether. A
drum machine is a set of unrelated one-shots, each at a DAC's clock; an
acoustic kit is pieces that go on ringing, answer each other and are
struck in several ways. Nothing in the pad model (a sound per pad, a tune
that is a clock, choke groups) describes it, so the old parameters could
not be kept with new sounds under them.

That left three questions: the name and the identifiers, the parameters,
and what a session saved with the old Drumlin does.

## Decision

1. **Replace it in place, under the same name.** Drumlin stays Drumlin,
   and keeps every identifier a host knows it by, which are permanent
   (`plugins/AGENTS.md`): the CLAP id `com.suppleaudio.drumlin`, the AU
   subtype `Drml`, the state tag `WkjN`, its features (`instrument`,
   `drum-machine`, `synthesizer`), its eight extra stereo outputs `Out 1`
   to `Out 8`, and the `output` parameter (the same key, −36 to +12 dB,
   0 dB by default, the level of every output).
2. **Remove everything fitted to the commercial library.** The EPROM,
   DAC and clock model, the thirty-two recipes, the nine factory kits, the
   fitter's `measure.py` and the sixteen pads' 160 parameters (`padN.key`,
   `.sound`, `.tune`, `.decay`, `.level`, `.pan`, `.velocity`, `.vary`,
   `.choke`, `.output`) are gone from the tree. Nothing derived from those
   recordings remains in it; git history has them.
3. **The new kit is fitted to the Creative Commons library**
   (`docs/specs/drumlin.md`): eighteen pieces that ring on by themselves,
   synthesized without samples. No audio and no spectrum of the library is
   in the repository, and no maker's name is anywhere in the script, the
   editor or the documents.
4. **No old key is used again with a new meaning.** The 61 parameters have
   keys of their own in snake_case, by group: `kick_*`, `snare_*` and
   `snare2_*`, `toms_*`, `hat_*`, `ride_*`, `crash_*` and `china_level`,
   `perc_*`, then `humanize`, `dynamics`, `stick`, `sympathetic`, `width`,
   `space`, `space_mix`, `space_decay`, `tone`, `punch`, `glue` and
   `output`. `output` is the only key both Drumlins have, and it means the
   same in both. A parameter's saved ID is a hash of its key, so no saved
   value of a pad can land on a parameter of the kit.
5. **The keys stay General MIDI's.** The kit plays on GM's drum keys (36
   kick, 38 snare, 42, 44 and 46 the hi-hat, the toms, crashes and rides
   where GM has them), with its further articulations and the hands that
   choke cymbals on keys 21 to 34 below them and the dark ride on 59.
6. **No latency.** The kit runs at the session's rate with no
   oversampling and reports 0 samples; the drum machine reported 2 (its
   DAC's steps at 2×).
7. **Old settings are not converted.** A pad's sound, clock and choke group
   have no counterpart in a kit's piece, and a conversion would have to
   carry a table of the removed sounds.

## Consequences

- A drum part written for the old Drumlin plays the new one as written:
  kick, snare, hats, toms, crash, ride and cowbell are on the same keys.
  Four keys change what they play: 37 is a cross-stick (it was a rimshot),
  39 the snare with its wires off (a clap), 54 a light stick on the
  hi-hat (a tambourine); 63 and 69 (a conga, a cabasa) are silent.
- The sound, the levels and the latency all change. A mix made with the
  drum machine has to be made again: the kit is an overhead recording's
  balance, in which the kick is naturally low, and it is 2 samples earlier.
- **Other hosts' sessions and presets** (saved CLAP state, parameters by
  ID): unknown IDs are skipped and absent parameters take their defaults
  (`plugins/template/framework/core/StateFormat.h`), so such a session
  loads the kit at its defaults with the saved `output`.
- **Steppe projects, as measured on 2026-12-08** (a project saved by 0.7.3
  with the drum machine, opened by this build):
  - An instance that was never edited saved no patch. It opens as the kit
    at its defaults and plays.
  - An instance that was edited saved its whole patch, all 161 old
    parameters. The project opens, but the plugin refuses that patch
    (`host.semantic.rejected`, a `params.unknown_key` for each pad
    parameter): the plan warns `the patch was rejected by the plugin;
    passing audio through`, the track is silent, and `fx.describe`,
    `fx.patch.get`, `fx.patch.merge` and `fx.patch.set` on that instance
    fail the same way. Removing the instance and adding Drumlin again
    (`fx.remove`, `fx.add`) gives the kit at its defaults. Nothing drops
    the old keys on the way in; `STATUS.md` lists it.
  - A patch or a user preset that names a pad parameter is refused with
    `params.unknown_key` and its hint, as any unknown key is. The patch
    schema's name is still `supple.drumlin-patch/1.0`.
- Automation, modulation routes and MIDI learn bindings on pad parameters
  have nothing to drive. `output`'s still apply.
- `plugins/drumlin/fit` is the same tool rewritten for stereo recordings in
  dynamic layers (its `README.md`); `plugins/FITTING.md` §2.2 describes it.
- The two journey tests that named pad parameters
  (`tests/integration/mcp_journey.py`, `mcp_journey_song.py`) use the
  kit's.

## Alternatives considered

- **A new plugin with a new id, the drum machine removed.** Sessions would
  then show a missing plugin rather than a different one, which is more
  honest about what happened. The maintainer wanted the name kept ("a
  drumlin" has no better use), and two stock plugins cannot share it.
- **Both, the drum machine kept beside the kit.** It would keep the
  material the decision exists to remove.
- **The pad model kept, with acoustic sounds on the pads.** The pads' ten
  parameters would stay valid, but a pad cannot hold a hi-hat's pedal, a
  snare's wires, a cymbal that a hand stops or drums that answer each
  other, and the depth of control the other fitted instruments have would
  be lost.
- **Converting old patches** (tune to a piece's tune, level to a group's
  level). The mapping is lossy and arbitrary (thirty-two sounds onto
  eighteen pieces; a clock is not a head's tension), and it would keep the
  removed sounds' names in the tree. Dropping the retired keys when a
  project is opened, so that an edited instance opens at the kit's
  defaults as an unedited one does, is a smaller step that remains open.
