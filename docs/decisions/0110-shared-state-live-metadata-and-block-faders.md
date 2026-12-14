# ADR-0110: Shared command registries, copy-on-write drafts, unified live-edit classification and block faders

**Status:** Accepted, 2026-12-13, implemented. Amends
[ADR-0007](0007-command-bus-and-control-protocol.md),
[ADR-0008](0008-session-model-undo-branches.md),
[ADR-0060](0060-mix-value-edits.md) and
[ADR-0095](0095-context-track.md).

Contracts live in `docs/specs/core-json.md`, `docs/specs/command-bus.md`,
`docs/specs/session-model.md`, `docs/specs/engine.md` and `ARCHITECTURE.md`.

## Context

Several hot paths across command dispatch, session editing, live plan updates
and real-time mixing carried duplicated work and parallel code paths.

1. Project validation, the headless CLI, the GUI and test harnesses each built
   fresh copies of the engine command registry. Every command invocation also
   validated arguments once and then decoded them a second time inside the
   handler, copied every `LogRecord` into the host and serialized full result
   JSON before slicing a 200-byte digest.
2. `EditTxn` maintained separate per-collection builders alongside the base
   session, copied `BlobStore` maps and `extraSections` JSON values across
   snapshots, rebuilt `TimeMap` unless callers tracked storage manually, and
   ran numeric, group and strip checks twice across command guards and commit.
   Invocation savepoints copied the full transaction invocation log and event
   queue on every step inside a batch or script.
3. Live plan shortcuts grew as four separate paths (`loadContextOnly`,
   `loadScalarRate`, `loadMixValues` and `loadPatches`) with repeated session
   comparisons. Harmless metadata edits such as renaming a track, editing
   notes, moving a rack module on the canvas or placing a marker still compiled
   a full replacement plan.
4. Steady strip and send faders stepped sample by sample through gain, pan and
   console encoding even when no ramp, envelope, modulation or VCA was active.
   Arrangement clips, rate transitions and launched clip players each built
   their own copy of the tape resampler coefficient table.

## Decision

1. **Shared immutable registries, single-decode prepared calls and owned logs.**
   `cmd::Registry` stores each `CommandInfo` behind a shared immutable pointer
   so copying a registry (for example to append GUI commands) shares schemas,
   examples and handlers. `core-schema` shares immutable schema descriptors
   across fluent modifiers and compiles regex patterns once on first match with
   `std::call_once`. `engine::engineCommands()` exposes one process-wide engine
   registry reused by project file validation, dispatch and downstream callers.
   `CommandInfo` decodes and validates arguments once through a private
   `prepare()` step before entering a transaction while preserving
   `validateResult()` on handler output. `Host::log(LogRecord)` takes records
   by value so dispatch moves arguments and digests directly into host storage,
   and `resultDigest` formats at most 200 bytes through
   `json::writeCompactPrefix`.
2. **Copy-on-write session drafts, shared blobs/metadata and scoped validation.**
   `IdMap<T>` detaches its entry vector only on a write after sharing
   (`use_count() != 1`), letting `EditTxn` edit a copy-on-write `Session` draft
   directly. `BlobStore` shares its lookup map and immutable `Blob` payloads
   across snapshots with copy-on-write updates, and `Session::extraSections`
   uses `std::shared_ptr<const json::Value>`. `SessionTimeMap` retains its
   source `tempo` and `meters` maps so `EditTxn::updateViews()` skips
   rebuilding the time map in constant time when both are unchanged.
   `EngineApp::invocationSavepoint()` saves only the lengths of
   `record_.invocations` and `events_` and truncates them in place on rollback
   so earlier entries remain untouched. `addChecked` passes step-local fields
   into `checkFrozen` and `finishEdit`, where those step-local fields govern
   `modulation.cycle` checks across each primary and linked-peer step.
   `finishEdit` checks `validateFrozenTransition(before, after)` followed by
   `validateFrozenState(after)` and on the final step calls
   `EditTxn::validateEdit(playbackRate, fields)` with the top-level command
   arguments. `validateEdit(playbackRate, fields)` remaps only
   `validateNumeric` error paths matching a supplied argument key to
   `/<field>`, preserving full group and VCA model paths from
   `validateGroups(draft_)`. When `playbackRate` does not exceed
   `project.sampleRate`, a passing `validateEdit` sets `editValidated_` so
   `EditTxn::commit(Source::Command)` runs actionable strip rules first and
   skips redundant numeric and group passes, keeping all structural and
   audio-warp checks intact. `validateFrozenTransition` checks lock violations
   independently of `validateFrozenState`, and `EditTxn::commit` runs
   `validateFrozenState(draft_)` before
   `validateFrozenTransition(base_, draft_)` so malformed saved projects report
   invalid freeze state ahead of lock violations.
3. **Unified conservative live-edit classification keeping plans for metadata.**
   `Engine::tryLiveEdit` and `classify` in `mix_runtime.cpp` unify metadata,
   context, scalar playrate, patch-only FX and mix-value shortcuts under one
   shared guard and one conservative comparison. `detail::sameInputsExcept`
   walks `model::forEachCollection` and compares `blobs` and `extraSections`,
   and `classify` copies only accepted fields onto each prior object before
   comparing whole objects for equality. Any collection or field added later
   defaults to recompiling. Metadata-only edits (project metadata and render
   defaults, track labels/visibility/locking, item color/notes/lock/snap
   offset, scene/clip/group name and color, rack module layout/label, markers,
   regions and unfollowed context edits) keep the running plan without audio
   publication. An edit needing two publication mechanisms still recompiles so
   both switch atomically, and loading an identical session still performs a
   maintenance compile. `Engine::stop()` samples `shared_.shutdown.shutDown_`
   after thread joins to record audio-thread shutdown cleanly.
4. **Block-rate steady faders and one shared tape coefficient table.**
   `FaderControl::run` in `strip.h` renders constant, non-ramping blocks in one
   span and steps sample by sample whenever automation, modulation, VCA
   evaluation, mute curves or active smoothing ramps apply.
   `ConsoleStage::process` runs constant-gain spans through the active console
   algorithm in a single block call outside algorithm crossfades. `TapeReader`
   builds one process-wide `static const` coefficient table shared by
   arrangement clips, rate transitions and launched clip players. Fully
   filtered quanta filter groups of four independent frames with 4-wide float
   vectors that sum the exact same 256 taps in the exact same order per frame,
   and non-looping tape-only passes skip audio outside a clip's span.

## Consequences

- Command schemas, formats, wire protocols, timing guarantees, error codes and
  bit-identical RT/offline rendering contracts stay unchanged.
- `Host::log(LogRecord)` changes its virtual parameter from `const LogRecord&`
  to `LogRecord` by value, `EditTxn::commit` adds an optional `Source` argument
  defaulting to `Source::Model`, `EditTxn::validateEdit` takes
  `(double playbackRate, const json::Value& fields = {})` (later narrowed to
  a lazy `EditTxn::EditFields` callback so arguments materialize to JSON only
  when a guard needs them; `docs/specs/session-model.md` §3.2), and
  `validateFrozenTransition` checks locks separately from
  `validateFrozenState`.
- Future `Session` collections and fields automatically default to full plan
  recompilation until explicitly admitted by `classify`.

## Alternatives considered

- **Keep separate live-edit shortcut functions and add a fifth metadata path.**
  Every new `Session` member would still need five synchronized comparison
  lists, and combining metadata with a mix or patch edit would keep falling
  back to a full compile.
- **Skip `validateResult` in release builds.** Handler schema bugs would go
  undetected in production dispatch and break the strict command contract.
- **Change tape filter tap summation order for wider SIMD.** Reordering
  floating-point additions would alter rounding relative to the single-frame
  reference path.
