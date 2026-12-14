# ADR-0107: One executor lifecycle, typed executors, Engine state by thread

**Status:** Accepted, 2026-12-05 (proposed 2026-12-05); implemented.
Behaviour is pinned by characterization tests in
`host/engine/tests/test_realtime_threaded.cpp`. Builds on ADR-0012
(anticipation), ADR-0014 (live nodes, the split plan), ADR-0024 (live
helpers), ADR-0028 (renderer waits) and ADR-0097 (epoch leaves, heard ends).
Contracts: `docs/specs/engine.md` §1.6 and §2 (real-time execution).

**Amended 2026-12-14.** The play request and count-in now travel with the
epoch in one transport snapshot. Each executor resets once when leaving the
epoch on pause. See [the engine spec, §2.5](../specs/engine.md).

**Amendment, 2026-12-14:** Transport requests (epoch, seek, loop, `wantPlaying_`
and count-in) now publish together under `xportSeq_` as one bounded
`TransportSnapshot`, and `CallbackState::xport_` replaces
`ExecutorState::xportSeen_` and separate callback play and count fields.
`leaveEpoch` returns `void` and `transition(ExecutorState&, bool want)` drops
`relocated` and its stop reset because every pause carries a new epoch. See
`docs/specs/engine.md` §2.5 for current state and lifecycle rules.

## Context

`Engine` (`host/engine/include/supple/engine/realtime.h`) runs a plan
through one of three executors, all inside the one class:

| Executor | Thread | Code | Plan, owned instances, position |
|---|---|---|---|
| In-callback (`anticipative = false`) | device callback (+ live helpers) | `cycleBody` in `realtime.cpp` | `plan_`, `processing_`, `pos_`, `playing_` |
| Renderer (anticipative) | `audio-render` (+ background `Workers`) | `rendererLoop`, `relocate`, `adoptRendererSources`, `publishRendererPlan` in `realtime_renderer.cpp` | `plan_`, `processing_`, `pos_`, `playing_` |
| Live region (anticipative, split plans) | device callback (+ live helpers) | `anticipativeCycle`, `adoptLive`, `liveRender`, `pullAhead` in `realtime.cpp` | `livePlan_`, `liveProcessing_`, `livePos_`, `liveStream_` |

Each executor does the same three things: **adopt** a new plan, **leave an
epoch** (a seek, a pause, a loop change: `epoch_` moves) and **start or
stop** the transport. Each has its own copy of all three, written at
different times, with the steps in different orders:

**Adoption.**
- In-callback (`cycleBody`, `realtime.cpp:2062`): `carryLiveNotes` →
  `carryRateSources(-1)` → `carryMix(-1)` → `ackReturns(-1)` →
  `adoptRackModules` → `adoptShare` → swap → `locate(…, false)` →
  `stoppedGen_`.
- Renderer (`realtime_renderer.cpp:215–263`, called at `:348–354`):
  `carryRateSources(0)` → `carryMix(0)` (+ `carryMix(1, 0)` when
  continuable) → `adoptRackModules` → `adoptShare` (handing the live share
  over unreset) → swap → *relocate if the epoch moved* → `locateClass(…,
  false, false)` → `ackReturns(-1, renderer)` → `planHandoffs_.push` →
  `stoppedGen_`, `handPlan_`.
- Live (`adoptLive`, `realtime.cpp:2409`, from `anticipativeCycle:2516`):
  `ackClassMoves` → `carryRateSources(1)` → `carryLiveNotes(true)` →
  `carryMix(1)` → `adoptRackModules` → `adoptShare` → swap →
  `locateClass(…, true, false)` now or deferred to `liveRender`,
  `restartJoined` per joined node → `callbackGen_` → `ackReturns(1)`.

**Epoch leave.**
- In-callback (`realtime.cpp:2079–2165`): relocate first (`locate` of every
  node + `resetOwned`), then the start/stop transition, then the leave:
  `leaveLaunchEpoch(3, judge)` → `noteHeardEnd` → `launchLeft*_[1]` →
  `takeBackNodes(-1)` (on the plan already relocated) → `markLeft(3)` →
  publish `rtEpoch_`, `rtStream_ = 0`, `rtPos_`, `rtPosEpoch_`.
- Live (`anticipativeCycle:2459–2480`): the leave first
  (`leaveLaunchEpoch(2, judge)` … `markLeft(2)`), publish `rtEpoch_`,
  `rtEpochSeen_`; relocation deferred to `liveRender:2570` once the renderer
  has placed the epoch (`locateClass(…, true, !liveEntered_)` +
  `resetOwned(liveProcessing_)`).
- Renderer (`relocate`, `realtime_renderer.cpp:22–129`): a bounded wait for
  the callback to enter the epoch (a pause always, `:67–78`; a seek only with
  launch undos, `:44–55`), the leave without a verdict
  (`leaveLaunchEpoch(1)` … `markLeft(1)`, or pending until `settleLeave`),
  then `locateClass(…, false)` + `resetOwned`, then publish `epochDone_`;
  the start/stop transition follows in `rendererLoop:362`.

**Values without types.** The executor travels as bare integers: a "live
class" `int` of `-1` (in-callback: every node), `0` (renderer), `1` (live)
in ten declarations and their definitions (`plan.h`: `prepareRateWindow`,
`wrapTo`, `carryRateSources`, `carryMix`, `syncMix`, …; `Engine::ackReturns`,
`settleLeave`, `takeBackNodes`, `launchesAt`), and a `std::uint8_t` mask of
`1` (renderer), `2` (live), `3` (in-callback: both) in `leaveLaunchEpoch`,
`markLeft` and `LaunchSlot::{left, done, required}`. Two-sided arrays are
indexed `[0]` renderer, `[1]` callback (`launchLeftEpoch_`,
`launchLeftEnd_`, `launchHorizon_`, `launchLastEpoch_`, …), three-sided ones
by path. A wrong literal compiles.

**State without owners.** `Engine` has about 240 data members in one flat
private section. Ownership is in comments, where there is one, and for five
members it flips with the mode: `plan_`, `processing_`, `playing_`, `pos_`
and `seekSeen_` are the callback's in-callback and the renderer's when
anticipative (`realtime.h:1890–1903`, `:1298`); `xportSeen_` is used
in-callback only. A reader cannot tell from a declaration which thread may
touch a member or by which protocol.

### Findings (2026-12-05)

Pinned by `test_realtime_threaded.cpp` (threaded dummy device, every
executor, no wall-clock pass/fail):

- **F1, play start: same intent, different mechanism.** In-callback
  (`realtime.cpp:2108–2120`) re-locates the non-live nodes, resets every
  *processing* instance on them and clears their stages' voices; the
  renderer (`realtime_renderer.cpp:366–370`) re-locates and calls
  `resetOwned` (`realtime.cpp:1644`), which resets every instance it *owns*
  and also zeroes `held`, `liveHeld` and take `held` for owned note targets.
  The plug-in sets are equal (in-callback is the only executor; the
  renderer owns exactly the non-live nodes' instances), the live region
  resets nothing at a play start on both engines, and both clear held notes
  through `locateClass` → `locateNode` (`plan.cpp:145`, `:153`). The one
  difference: on a node with a release pending (`releaseHeld`, set by a loop
  wrap not yet processed) `locateNode` skips the clear, the in-callback path
  leaves `held` set until its next block consumes the release
  (`plan_process.cpp:1604–1613`), the renderer zeroes it at once. No audible
  consequence found (voices cleared, instance reset in both). Both paths
  were added together in `fb1eb8cc` (2026-10-06), the in-callback one
  commented "starts over, as in the renderer", and ADR-0014's 2026-10-06
  note describes one behaviour. **Verdict: intended to be identical; the
  divergence is accidental, in mechanism only.** Behaviour unchanged here.
- **F2, pause: the renderer resets twice.** A pause is a new epoch and a
  stop. In-callback resets once (`restarted`, `realtime.cpp:2079–2107`,
  round 217: the second reset was a second round trip to each bridged
  plug-in); the live region once (`liveRender`). The renderer resets in
  `relocate` (`realtime_renderer.cpp:119`) and again in the stop transition
  (`:364`). Accidental; the test records 2 for the renderer today.
- **F3, missed wakes are invisible.** Both bounded waits in `relocate` end
  at a timeout (1 s stopped, half the render-ahead span playing) as well as
  at the callback's wake, and the result is correct either way when the
  callback is not running. A missed wake costs time, never a wrong result,
  so no test can see it without a clock.
- **F4, live strips run on through a pre-roll.** After a seek or a play
  start a split plan's live region processes its nodes, unheard, while time
  holds for the pre-roll (`liveRender`, "the monitored input is heard"), and
  live strips process while stopped on both engines. Their state (Console 9
  noise, plug-in idle processing) is then ahead of an offline render from the
  epoch's start. As designed; it limits offline equality after a relocation
  to sessions whose live strips are silent and noise-free (the tests use
  Console 9 only without live strips). Out of scope here.
- No data race or deadlock found under ThreadSanitizer in adoption, seek,
  pause, restart or a renderer that genuinely falls behind.

## Decision

1. **Types for executors.** In `realtime.h`, which `plan.h` includes, so
   that `Engine`'s own declarations use them too (shared by engine and plan
   code):

   ```cpp
   enum class Executor : std::uint8_t { Callback, Renderer, Live };  // who runs
   enum class NodeClass : std::int8_t { All = -1, Rendered = 0, Live = 1 };
   constexpr NodeClass nodeClass(Executor) noexcept;  // Callback → All, …
   struct ExecutorMask { std::uint8_t bits; /* constexpr |, &, contains */ };
   inline constexpr ExecutorMask kRendererBit{1}, kLiveBit{2}, kBothBits{3};
   enum class Side : std::uint8_t { Renderer = 0, Callback = 1 };
   template <class T> struct PerSide { std::array<T, 2> v; T& operator[](Side); };
   ```

   `NodeClass` replaces every `int liveClass`; `ExecutorMask` every `mine`
   and the `LaunchSlot` bit fields (same bit values: the atomics keep their
   width and meaning, through `AtomicExecutorMask`, one atomic byte); `Side`
   the executors' `bool renderer` where it picks a side; `PerSide` every
   `[0]`/`[1]` array; the multi-path counters get their own enums
   (`PlayStartMiss`, `PassedPending`). `static_assert`s pin the old values.
2. **Engine state grouped by owner.** The flat section becomes:
   - `StartConstants` (written in `start()` before the backend runs, read
     only after): `deviceInputs_`, `deviceOutputs_`, `deviceRate_`,
     `midiSource_`, `aheadFrames_`, `ring_`, `workers_`, `liveWorkers_`,
     `hardwareMidi_`, `config_`, `options_`.
   - `ControlState` (main thread only): `plans_`, `ringPool_`,
     `bufferPool_`, `latest_`, `compiled_`, `publishedGen_`, warnings,
     write holds, rate deferral and preparation (`ratePreparedTail_`,
     `rateReseekServiced_`, …), the launch log and its judges
     (`launchLog_`, `launchMeta_`, `returnKeys_`, `judgedEnds_`, …), audition
     ownership, sync runtimes, recording bookkeeping, every `*Seen_` that
     `service()` compares, the test hooks only it runs (those an executor
     reads are `Shared`).
   - `ExecutorState`, one per executor, each touched by one thread for the
     engine's life: plan, owned instances (whose address is its owner tag on
     instances and rack modules), position, stream, epoch start,
     `seekSeen`, `xportSeen`, loop, `playing`, and the live region's
     ready/entered flags. `exec(Executor::Callback)` and
     `exec(Executor::Live)` live on the device thread, `exec(Renderer)` on
     the renderer; the epoch the device thread plays (`rtEpoch_`) and its
     loop stay in `CallbackState`, shared by its two executors. This ends
     the mode-dependent ownership of `plan_`, `processing_`, `playing_`,
     `pos_` and `seekSeen_`.
   - `CallbackState` (device thread, beyond its executors): `rtOffset_`,
     `rtPrimed_`, `classBase_`, sync runtime and device frame, audition
     playback, click and count-in state, `outputWakeSeen_`, `deviceMidi_`.
   - `RendererState` (renderer thread): `launchLeavePending_`,
     `launchLeaveUndos_`, `launchPassedEpoch_`, idle-block clocks.
   - `Shared`, one struct per protocol, each with its writer and reader
     named in its comment: the transport seqlock (`xportSeq_`, `epoch_`,
     `seekSeq_`, `seekSample_`, `seekEpoch_`, loop, `wantPlaying_`); plan
     handoff (`latestPlan_`, `handPlan_`, `planHandoffs_`,
     `ratePlanRequests_`, `stoppedGen_`, `callbackGen_`); renderer progress
     and wakes (`epochDone_`, `epochStart_`, `renderedStream_`,
     `rendererEvent_`, `rendererWakeAt_`, holds); callback progress
     (`rtStream_`, `rtPosEpoch_`, `rtPos_`, `rtEpochSeen_`, timeline and
     rate clock words, `reportedPos_`, `reportedPlaying_`, `cycles_`,
     `cycleSeq_`, `heardEnds_`); launch exchange (slots, ack rings, drop
     rings, horizons); the test hooks an executor reads; outputs and
     meters; counters (`processErrors_`, `misses_`, bridge lateness);
     shutdown flags.

   In Debug builds without RealtimeSanitizer (`SUPPLE_ENGINE_OWNER_CHECKS`)
   engine code reaches `ControlState`, `CallbackState`, `RendererState` and
   the `ExecutorState`s through accessors (`control()`, `callback()`,
   `render()`, `exec()`) that abort, naming the group, when the calling
   thread does not own it: `ControlState` on an executor's thread (inside
   `cycle()`, or the renderer); the device thread's groups outside
   `cycle()` while a backend may call it (`start()` to `stop()`); the
   renderer's on another thread while the renderer runs. Release and rtsan
   builds compile the checks out. A test hook that acts as the main thread
   during a cycle runs with the cycle's claim lifted.
3. **One adoption routine.** `adopt(ExecutorState&, Plan* next,
   AdoptArgs)`, the same on all three, in one order: (a) carry from the old
   plan for this `NodeClass` (live notes where the executor hears the
   device, rate sources, mix; the renderer's continuable carry into the live
   share); (b) rack modules, then `adoptShare` (with the handed-over set
   when continuable); (c) swap and the rate hand position; (d) locate at
   the continuation (`locateClass(…, restartConsole = false)`), or mark it
   for the live region's first block; (e) acknowledgements (`ackReturns`
   for the class; `ackClassMoves` on the live side); (f) publish the
   executor's generation. What differs stays as named arguments, not
   reordered copies: the renderer's handoff push and `handAt`, the live
   region's `restartJoined`, the relocation the renderer runs between (c)
   and (d) when the epoch moved.
4. **One epoch-leave routine and one transition.**
   `leaveEpoch(ExecutorState&, const TransportSnapshot&, HeardEnd)` in one
   order: (a) the heard end (the callback's own stream; the renderer's
   bounded wait, `heardEnd`, or pending); (b) the leave bookkeeping
   (`leaveLaunchEpoch` with a verdict only on the callback,
   `noteHeardEnd` on the callback, `launchLeft*` for its `Side`,
   `takeBackNodes(NodeClass)`, `markLeft(ExecutorMask)`); (c) relocate (the
   seek's sample or the heard position, `locateClass(…, restartConsole =
   true)`, `resetOwned`); (d) publish the epoch (`rtEpoch_`/`rtPosEpoch_`/
   `rtEpochSeen_`, or `epochDone_`/`epochStart_`). Then
   `transition(ExecutorState&, bool want, bool relocated)`: a stop resets
   what the executor owns unless this pass relocated (fixes F2: the
   renderer then resets once); a start re-locates the executor's non-live
   nodes and runs `resetOwned` on them (one mechanism for F1; the live
   region continues). This order is the renderer's; for the in-callback
   executor it moves `takeBackNodes` before the relocation, a behaviour
   change proven in its own step or kept as a documented exception.
5. **A patient relocate for tests.** A test-only switch
   (`EngineTestAccess`) makes the bounded waits in `relocate` unbounded, so
   a missed wake hangs a threaded test instead of costing a timeout (F3),
   and the test runner's timeout reports it. The renderer's quit still ends
   the waits. Under the switch `awaitRendered()` also stops waking a
   renderer still relocating (its 200 µs poll otherwise stands in for a
   missed callback wake: with the callback's entry wake removed, the
   threaded tests passed in 2 s without it and hang with it).

## Migration (each step one commit, behaviour and tests green)

| Step | Change | What proves it safe |
|---|---|---|
| 1 | `Executor`, `NodeClass`, `ExecutorMask`, `Side`, `PerSide`: types only, same values. | Compiles with `static_assert`s of the old values; whole `gcc` preset 0 warnings; `dev` suite; `plan_dump` goldens unchanged. |
| 2 | Group members into `StartConstants`, `ControlState`, `CallbackState`, `RendererState`, `Shared` (moves only, no logic). | `dev`, `asan`, `tsan` (engine entries, `test_realtime_threaded` `--repeat until-fail:3`), `rtsan` (`rt` label); `sizeof(Engine)` reported; RT/offline equivalence (`test_realtime*`, "live multiprocessing: exact offline output"). |
| 3 | `ExecutorState` ×3; mode-dependent members split; optional debug owner-thread checks (dev/asan/tsan only). | As step 2, plus the owner checks silent over the whole engine suite; native CI (Linux, macOS, Windows). |
| 4 | `EngineTestAccess` patient relocate; `test_realtime_threaded` uses it. | `tsan` repeat; a deliberately removed wake (local probe, not committed) hangs the test. |
| 5 | Shared `adopt()`, introduced on the live region, then the renderer, then in-callback, one executor per commit, reordering only where the table above is identical. | Plan swap tests on both engines (`test_realtime.cpp` plan swaps, `test_realtime_threaded` adoption), `engine-plan-soak.tests` and its replays, launch sequences (`test_launch_sequence*`, `SUPPLE_TESTS_FULL=1`), `tsan`, `rtsan`. |
| 6 | Shared `leaveEpoch()` + `transition()`, renderer first (F2 changes here: the threaded play-start test expects one reset on a pause for every executor), then live, then in-callback (the `takeBackNodes` order). | As step 5, plus `test_launch_unheard*`, `test_launch_capture_*`, `test_clip_player_rate*` (epoch leaves under playrate), the round 217 reset count test, `bench` neutrality on the callback path. |
| 7 | Docs: `engine.md` §1.6 and §2 describe the one lifecycle; this ADR Accepted with an Implementation note. | `run-all.sh`, native CI all platforms. |

Steps 1–5 change no behaviour. Step 6 changes the renderer's pause (one
reset) and possibly the in-callback leave order; nothing else may change,
and each executor's move is reverted on its own if a sequence test shows a
difference.

## Consequences

- One place to read and review each lifecycle step; a new executor rule is
  written once, and a divergence like F1/F2 cannot recur unnoticed.
- The executor and its thread are in the types: a wrong class or mask no
  longer compiles, and ownership is visible at each declaration.
- Bridged plug-ins on the renderer get one reset per pause, not two.
- A large mechanical diff in `realtime*.cpp`, `launch_runtime.cpp`,
  `mix_runtime.cpp`, `plan*.{h,cpp}` and `engine_test_access.h`; rebases of
  open engine branches across steps 2 and 3 cost effort.
- No file format, command schema or protocol changes.

## Alternatives considered

- **Three executor classes** (`CallbackExecutor`, `Renderer`,
  `LiveRegion`) with virtual adopt/leave. Clearer still, but the RT path
  avoids virtual dispatch by convention and the executors share most of
  `Engine`'s cross-thread state; grouping state and sharing free routines
  gets the benefit without a class hierarchy. Reconsider after step 6.
- **Leave the copies, add comments.** Cheapest; F1 and F2 show comments did
  not keep the copies in step.
- **Unify on the in-callback order** (relocate before the leave). It would
  move two executors instead of one, and the renderer's order is the one
  ADR-0097's settle logic was designed around.

## Implementation (2026-12-05)

All seven migration steps are implemented, one commit each (steps 5 and 6
one commit per executor):

1. Typed executors: `Executor`, `NodeClass`, `ExecutorMask` (with
   `AtomicExecutorMask`), `Side`, `PerSide`, `PlayStartMiss`,
   `PassedPending` in `realtime.h`, the old values pinned by
   `static_assert`s.
2. `Engine` state grouped by owner: `StartConstants`, `ControlState`,
   `CallbackState`, `RendererState`, `Shared` (one struct per protocol).
3. `ExecutorState` ×3, ending the mode-dependent ownership of `plan_`,
   `processing_`, `playing_`, `pos_` and `seekSeen_`; the debug
   owner-thread checks (`SUPPLE_ENGINE_OWNER_CHECKS`: Debug builds without
   RealtimeSanitizer; compiled out in release and rtsan).
4. The patient relocate (`EngineTestAccess`), used by
   `test_realtime_threaded.cpp`.
5. One adoption routine, `Engine::adopt` (`adoptSwap`, `adoptSettle`); below.
6. One epoch leave and transition, `Engine::leaveEpoch` and
   `Engine::transition`; F2 fixed, F1 one mechanism, the in-callback
   `takeBackNodes` order unified; below.
7. `docs/specs/engine.md` §1.6 (adoption) and §2.5 (executors, their state
   and lifecycle) describe the result; this ADR accepted.

### Step 5: one adoption routine

`Engine::adopt(ExecutorState&, Plan*, const AdoptArgs&)` runs two
`SUPPLE_RT` halves, `adoptSwap` ((a) to (c)) and `adoptSettle` ((d) to
(f)). The renderer calls the halves itself: its relocation between (c)
and (d) may wait for the callback, which no real-time function may, so it
stays outside both, as it was between `adoptRendererSources` and
`publishRendererPlan`. `AdoptArgs` carries the per-adoption inputs
(`epoch`, `stream`, the live region's `skipped` and `continuous`, the
renderer's `queuedRate`) and names the rules that follow from the
executor as predicates (`splitOnly`, `hearsDevice`, `handsOff`,
`takesRateHand`, `returnsOf`). Placements kept where they were: the
renderer sets the plan's hand position
(`handAt`/`handEpoch`, or its stream at `handAt` when stopped) and
consumes its rate request after the locate and before `ackReturns`, which
acknowledges at that stream; the live region tells the hardware MIDI
routes of the plan right after the swap. Moves, each shown not to be
observable: `carryLiveNotes` first on the live region (it alone writes
`liveHeld`; `releaseLive` is only set or OR-ed); `ackClassMoves` from
before the live region's carry to (e) (nothing it reads is written by
(a) to (d), and both plans live until `callbackGen_` moves at (f));
`ackReturns` before the live region's `callbackGen_` store rather than
after (the main thread drains the ack rings regardless of
`callbackGen_`, which only gates plan retirement); the in-callback
`ackReturns` from (a) to (e) and run without an old plan too (only
`carryLaunch`, inside the carry, marks a return, and the same adoption
clears it, so a first plan has none to acknowledge).

### Step 6: one epoch leave and transition

`Engine::leaveEpoch(ExecutorState&, const TransportSnapshot&, const
LeaveArgs&)` runs (b) to (d), `SUPPLE_RT`; (a), the heard end, is the
caller's: the in-callback executor's own stream (`rtStream_` while
`rtPosEpoch_` is the epoch left), the live region's `playedStream`, and the
renderer's `relocate()`, which keeps its bounded (or patient) wait for the
callback outside real-time code, as step 5 kept it outside the adoption
halves, and passes the end it found (or none: the leave goes pending until
`settleLeave`) and a pause's heard position. `LeaveArgs` carries those
inputs and names the executor's rules as predicates (`mask`, `side`,
`judges`, `defersRelocation`). `Engine::transition(ExecutorState&, bool
want, bool relocated)` serves the in-callback executor and the renderer.
The live region has no transition: it plays on through a start, and a
pause's new epoch resets it once, in `liveRender`, which is its (c),
deferred until the renderer has placed the epoch. `resetOwned` takes a
`NodeClass`, so that the in-callback start resets only what it owns on
non-live nodes.

Behaviour changes, as planned:

- **F2 fixed.** A stop resets what the executor owns unless the same pass
  relocated. The renderer resets its plug-ins once per pause (it reset
  them in `relocate` and again in its stop transition); the threaded
  play-start test expects one reset on a pause for every executor.
- **F1, one mechanism.** The in-callback start re-locates its non-live
  nodes and runs `resetOwned` on them, as the renderer does: the same
  plug-ins reset, and the voices, held notes and take held notes of the
  stages it owns cleared, with a release pending too (the one difference
  F1 found; its old path left `held` for the release to consume).

**The in-callback `takeBackNodes` order: unified, not an exception.** The
leave's bookkeeping, `takeBackNodes` included, now precedes the
relocation, and the start/stop transition follows both (it preceded the
leave). The two steps commute but for one field. `takeBackLaunches`
writes a node's launch state, its readers' rotation, `releaseHeld` and
`launchFresh` (and its rack feeds' launch, `releaseHeld` and
`launchFresh`), then calls `launchRelocated` when it restored anything;
`takeBackNodes` reads the slots, the records, `timelineShift` and the
players, none of which a locate writes. `locateNode` writes the launch
state only through `launchRelocated` (idempotent: `unanchored`, `fadeFrom`,
`launchFresh`), and reads `releaseHeld`, which gates its clear of `held`
and of the chain stages' voices. In-callback, `resetOwned` follows the
locate in both orders and clears the voices, sleep and held notes of every
stage whose plug-in it owns, which is every running plug-in there, so the
gated clears are overwritten. What remains is a stage with no running
plug-in (refused, or missing), whose voices the locate now clears or keeps
by the restored `releaseHeld`, the state the node plays on from, as the
renderer's order already did. The renderer itself takes back after its
locate when its leave settles late (`settleLeave`, round 211 F2: no
locate there, as `takeBackLaunches` relocates each node it restores), so
the design already relied on both orders agreeing. Tests:
`test_launch_sequence*` with `SUPPLE_TESTS_FULL=1` (release), and
`test_launch_unheard*`, `test_launch_capture_*`,
`test_clip_player_rate*`, `test_realtime*` and `engine-plan-soak` on every
preset run, pass unchanged.

Moves, each shown not to be observable:

- In-callback: the epoch-taken test hook (`epochTakenForTests_`, part of
  (d)) now runs before the transition, which it followed; it acts as the
  main thread, which reads none of what the transition writes (`playing_`,
  plug-in resets, voices). `xportSeen_` and the loop are taken before the
  leave rather than after the transition (device-thread members neither
  reads). The executor relocates on a new epoch only, no longer on a seek
  sequence alone: `writeTransport` moves the epoch with every seek, and
  the callback takes `seekSeen_` and `rtEpoch_` from one snapshot, so a
  seek never arrives without a new epoch.
- Renderer: the seek's `seekSeen_`/`pos_` update follows the wait
  (renderer-private, read by neither wait); `launchLeft*` follows
  `leaveLaunchEpoch` (written, never read).
- Live region: `ready_`/`entered_` cleared before the `rtEpoch_`,
  `rtOffset_` and `rtPrimed_` stores, all plain device-thread members
  before the `rtEpochSeen_` release store.
