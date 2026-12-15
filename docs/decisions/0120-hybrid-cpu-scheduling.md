# ADR-0120: Hybrid CPU scheduling for live audio

**Accepted 2026-12-15.** Amends [ADR-0024](0024-live-multiprocessing.md),
[ADR-0026](0026-background-thread-scheduling.md),
[ADR-0038](0038-native-device-audio.md) and
[ADR-0114](0114-callback-deadlines-device-timing-and-live-helpers.md).
Contracts: [engine.md](../specs/engine.md) §2.2, §6, §7.1 and Native device
backend, and [gui.md](../specs/gui.md) Preferences.

## Context

Hybrid CPUs pair fast performance cores with slower efficient cores. Under
short live audio blocks, equal-priority live helpers that land on efficient
cores or contend on SMT siblings can extend the fork-join critical path past
the next cycle. Blanket thread pinning creates separate hazards: restricting
the anticipative renderer shrinks background throughput, pinning a single fast
core invites contention with other audio clients, and constraining a
normal-priority callback degrades under desktop load.

On Windows, PortAudio's WASAPI callback used the MMCSS `Audio` task while
Steppe's render-ahead threads used `Pro Audio` at high priority. Background
work could outrank the callback. On macOS, Core Audio already exposes the
device workgroup's recommended parallel width for the hardware deadline.

## Decision

1. **Automatic default, opt-out and status reporting.** Hybrid CPU scheduling
   is **Automatic** by default across the application preference
   (`hybrid_scheduling` in `supple.preferences/1.12`, default `true`),
   `EngineApp::setHybridScheduling`, `EngineOptions::hybridScheduling` and
   `engine.start`. Passing `hybrid_scheduling: false` to `engine.start`
   disables hybrid placement for that start and for its automatic device
   recovery. Passing `true` or omitting the field still respects an
   application-level opt-out. Changes to the preference take effect on the next
   engine start. `engine.status.cpu_placement` reports the active policy as
   `method` (`system`, `hybrid`, `ideal` or `workgroup`) and
   `preferred_live_helpers` (excluding the callback). On macOS, `workgroup`
   reports the recommended parallel width applied to automatic sizing, while
   actual thread joins stay in `engine.status.workgroup`.
2. **Scope and system boundaries.** Placement applies only to live audio
   execution on backends that own their audio thread. GUI threads, the
   anticipative renderer and background worker pool, offline renders, device
   drivers and plug-in bridge processes remain under OS placement. Steppe makes
   no changes to system configuration, CPU governors or external cpusets, and
   any existing process, thread or cpuset restriction takes precedence.
3. **Linux JACK affinity placement (`method: "hybrid"`).** On the control thread
   at start, after live helper priorities are configured and before the live
   pool is published to callbacks, `JackPlacement` applies hybrid affinity when
   all of the following hold:
   - The callback runs real-time (`SCHED_FIFO` or `SCHED_RR`) and the thread
     observed in the first callback matches `jack_client_thread_id`.
   - The control thread, callback thread and every live helper have
     unrestricted affinity masks matching `/sys/devices/system/cpu/online`, and
     live helper count is strictly below the online CPU count.
   - Sysfs exposes a hybrid topology with symmetric `topology/core_cpus_list`
     groups, uniform class per physical core and at least two fast physical
     cores (`P >= 2`), read from disjoint `cpu_core` and `cpu_atom` PMU lists
     covering all online CPUs, or from `cpu_capacity` with exactly two
     well-separated levels (`low * 8 <= high * 7`).

   One logical sibling per fast physical core forms the fast mask (`first`).
   The callback thread and the first `min(helpers, P - 1)` live helpers in wake
   order share `first`. Any additional live helpers share the remaining online
   CPUs (`extra`), including efficient cores and unused SMT siblings. Helper
   masks are installed first and the borrowed callback thread last. Every
   `pthread_setaffinity_np` write is verified by `pthread_getaffinity_np`
   readback. Any refusal or readback mismatch rolls back every changed thread
   to `online` with readback verification. A clean rollback falls back to
   `system`. A failed rollback returns `engine.cpu_placement`, records a start
   warning and discards the unpublished live pool so callbacks stay serial. On
   `JackBackend::stop()`, `JackPlacement::restore` restores the borrowed
   callback thread's original mask only when `jack_client_thread_id` still
   identifies the same thread and its current mask still matches the applied
   mask.
4. **Linux Automatic helper adaptation (`LiveDemand`).** With
   `method: "hybrid"`, `fastHelpers_` equals `preferred_live_helpers`
   (`min(helpers, P - 1)`). Within that width, `LiveDemand` keeps ADR-0114 growth (2 high
   callbacks above 28% of period in 128, earliest after 16 callbacks) and
   retirement (15% busy threshold). Expanding past `fastHelpers_` requires
   sustained pressure: 17 high callbacks above 28% in 128 (`high_ > 128 / 8`)
   or 3 full budget overruns (`elapsedNs > budgetNs`), earliest after 16
   callbacks. Retirement above `fastHelpers_` uses the 28% elevated threshold
   across `hold` consecutive quiet windows. When a wide graph settles below its
   initial estimate, learned reductions survive small edits by capping the
   fresh seed at `fastHelpers_`, while proportional weight carry scales up on
   large cost increases. Cold heavy or saturated graphs, the blocking bridged
   floor and explicit worker counts retain full concurrency.
5. **macOS Core Audio workgroup width (`method: "workgroup"`).** Under
   Automatic workers (`workers < 0`), when the opened device exposes a
   workgroup and `os_workgroup_max_parallel_threads` returns a positive width
   `W`, `PortAudioBackend` reports `method: "workgroup"` and
   `preferred_live_helpers = min(W - 1, helpers)`, counting the HAL callback as
   one thread. `LiveDemand` clamps automatic growth to
   `clamp(W - 1, floor, cap)`, so the blocking bridged floor takes precedence.
   Explicit worker limits or an unknown width (`<= 0`) fall back to `system`.
6. **Windows ideal processor hints and MMCSS priorities (`method: "ideal"`).**
   When a single active processor group exists, the process and every live
   helper thread have unrestricted group-0 affinity and no CPU Sets, and
   `GetSystemCpuSetInformation` reports an unallocated hybrid layout with at
   least two fast physical cores, `PortAudioBackend` applies advisory
   `SetThreadIdealProcessorEx` hints to the first `min(helpers, P - 1)` live
   helpers in wake order, selecting one logical processor per fast core and
   leaving one fast core unhinted for the driver callback. On refusal the
   backend tries to restore earlier hints and reports `system`.
   Because hints leave all helpers runnable, explicit helper counts receive
   them too. Independently of `hybrid_scheduling`, WASAPI streams request the
   MMCSS `Pro Audio` task (`paWinWasapiThreadPriority` with
   `eThreadPriorityProAudio`, leaving the callback at normal priority when
   MMCSS applies), live helpers run at `Pro Audio` `AVRT_PRIORITY_CRITICAL`,
   and render-ahead threads run at `Pro Audio` `AVRT_PRIORITY_LOW`. ASIO
   callback priority stays under the driver's control.
7. **Benchmark instrumentation.** B1 (`engine-bench` and `tools/bench/run.py`)
   adds `--hybrid-scheduling on|off` (default `on`) and advances run output to
   `supple.capacity-run/2.6`, recording `hybrid_scheduling` and
   `cpu_placement` so comparisons can verify applied placement.

## Prototype evidence

Controlled prototypes on Linux guided this design using a private PipeWire JACK
virtual test driver at 48 kHz on an Intel Core Ultra 5 225F (6P+4E, no SMT).
To count late completions we compared the end of Steppe's work with JACK's
prediction of the next cycle. This catches delayed starts that elapsed
callback time alone can miss. JACK reports xruns separately.

- **Small sessions.** On the OS policy, all 270,119 sampled real-time
  callbacks began on fast cores, yet 2,733 of 302,996 sampled helper tasks
  finished on efficient cores. In a separate six-instrument test with
  32-frame buffers, a rule that added helpers after two callbacks above
  40% load kept slower helpers active after two simulated spikes. Requiring
  sustained load reduced the median p90 callback time on chord attacks from
  384 to 228 µs across three trials. The OS result was 197 µs.
- **Live instruments.** At 48 instruments and 32 frames, four runs per
  choice gave about 228,000 callbacks each. We counted zero late completions
  with extra helpers available under pressure, seven with a strict limit
  to the fast cores and three with OS placement.
- **Anticipative playback.** At 128 tracks and 64 frames, both live-only
  placement and OS placement recorded zero late completions in about 57,000
  callbacks each. All three tested restrictions on the renderer produced late
  completions, and an E-core-only renderer failed to keep up at 96 tracks.
- **Contention.** With another audio client on the same core, a pinned
  callback missed 752 predicted completions at 24 live instruments and 32
  frames. A shared mask avoided these misses. Forcing a normal-priority
  JACK callback onto P cores also regressed under desktop load.

## Validation and limits

Hermetic unit tests cover Linux sysfs topology parsing, affinity write
readback, rollback and conditional stop restoration (`test_jack_placement.cpp`),
hybrid CPU selection and all-or-none hinting (`test_portaudio.cpp`),
`LiveDemand` expansion, retirement, edit carryover, workgroup bounds and
bridged floors (`test_live_workers.cpp`), start/status/recovery opt-out
(`test_app.cpp`, `test_realtime.cpp`) and preferences schema 1.12
(`test_mixer.cpp`).

Physical audio interface latency, SMT hybrid CPUs, Apple Silicon macOS hardware
and Windows hybrid hardware remain unmeasured and require manual hardware
verification.

## Alternatives considered

- **Pinning the callback to a single P core:** risks contention with PipeWire
  and other audio clients sharing the system.
- **Restricting the anticipative renderer or background pool:** regressed in
  the 128-track and 96-track prototypes while OS placement had zero late
  completions.
- **Hard-capping live helpers to fast core width:** increased late completions
  under 48-instrument live overload compared with allowing extra helpers under
  sustained pressure.
- **Applying fast-core masks to normal-priority JACK callbacks:** regressed
  under desktop load when normal threads competed for fast cores.
- **Changing system-wide cpusets or PipeWire settings:** violates Steppe's
  process-local policy.
