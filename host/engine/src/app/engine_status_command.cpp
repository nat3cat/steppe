// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// engine.status, and the schema of everything the engine says about itself.
#include "commands/command_helpers.h"
#include "devices/device_commands.h"

namespace supple::engine {
namespace {

schema::Schema<MeterDrops> meterDropsSchema() {
    return schema::object<MeterDrops>("meter_drops")
        .field("renderer", &MeterDrops::renderer)
        .field("callback", &MeterDrops::callback)
        .build();
}

schema::Schema<RuntimeProtectionError> runtimeProtectionErrorSchema() {
    return schema::object<RuntimeProtectionError>("runtime_protection_error")
        .field("code", &RuntimeProtectionError::code)
        .field("message", &RuntimeProtectionError::message)
        .field("path", &RuntimeProtectionError::path)
        .field("hint", &RuntimeProtectionError::hint)
        .field("errno", &RuntimeProtectionError::errnoValue)
        .build();
}

schema::Schema<RuntimeProtectionStatus> runtimeProtectionSchema() {
    return schema::object<RuntimeProtectionStatus>("runtime_protection_status")
        .field("requested", &RuntimeProtectionStatus::requested)
        .field("active", &RuntimeProtectionStatus::active)
        .field("error", &RuntimeProtectionStatus::error, runtimeProtectionErrorSchema())
        .build();
}

// memory_lock's fields, and whether a live bridged plug-in holds it (ADR-0081).
schema::Schema<RuntimeProtectionStatus> cpuIdleLatencySchema() {
    return schema::object<RuntimeProtectionStatus>("cpu_idle_latency_status")
        .field("requested", &RuntimeProtectionStatus::requested)
        .field("active", &RuntimeProtectionStatus::active)
        .field("automatic", &RuntimeProtectionStatus::automatic)
        .field("error", &RuntimeProtectionStatus::error, runtimeProtectionErrorSchema())
        .build();
}

schema::Schema<ThpOptOutStatus> thpOptOutSchema() {
    return schema::object<ThpOptOutStatus>("thp_opt_out_status")
        .field("active", &ThpOptOutStatus::active)
        .field("advised_only", &ThpOptOutStatus::advisedOnly)
        .field("inherited", &ThpOptOutStatus::inherited)
        .field("error", &ThpOptOutStatus::error, runtimeProtectionErrorSchema())
        .build();
}

schema::Schema<EngineStatus::AudioPageFaults> audioPageFaultsSchema() {
    return schema::object<EngineStatus::AudioPageFaults>("audio_page_faults")
        .field("scope", &EngineStatus::AudioPageFaults::scope,
               schema::string().pattern("^(audio_threads|process|none)$",
                                        "audio_threads, process or none"))
        .field("minor", &EngineStatus::AudioPageFaults::minor)
        .field("major", &EngineStatus::AudioPageFaults::major)
        .field("threads", &EngineStatus::AudioPageFaults::threads)
        .field("saturated", &EngineStatus::AudioPageFaults::saturated)
        .build();
}

schema::Schema<ThreadClass> threadClassSchema() {
    return schema::object<ThreadClass>("thread_class")
        .field("policy", &ThreadClass::policy,
               schema::enumeration<ThreadPolicy::Kind>({{ThreadPolicy::Kind::None, "none"},
                                                        {ThreadPolicy::Kind::Normal, "normal"},
                                                        {ThreadPolicy::Kind::Fifo, "fifo"},
                                                        {ThreadPolicy::Kind::RoundRobin, "rr"},
                                                        {ThreadPolicy::Kind::High, "high"}}))
        .field("priority", &ThreadClass::priority, schema::integer().range(0, 99))
        .build();
}

schema::Schema<EngineScheduling> engineSchedulingSchema() {
    return schema::object<EngineScheduling>("engine_scheduling")
        .field("callback", &EngineScheduling::callback, threadClassSchema())
        .field("live", &EngineScheduling::live, threadClassSchema())
        .field("renderer", &EngineScheduling::renderer, threadClassSchema())
        .field("background", &EngineScheduling::background, threadClassSchema())
        .build();
}

schema::Schema<EngineBridgeTiming> engineBridgeTimingSchema() {
    using T = EngineBridgeTiming;
    return schema::object<T>("engine_bridge_timing")
        .field("calls", &T::calls)
        .field("late", &T::late)
        .field("settles", &T::settles)
        .field("past_deadline", &T::pastDeadline)
        .field("spun", &T::spun)
        .field("wait_max_us", &T::waitMaxUs)
        .field("wait_mean_us", &T::waitMeanUs)
        .field("wake_max_us", &T::wakeMaxUs)
        .field("wake_mean_us", &T::wakeMeanUs)
        .field("work_max_us", &T::workMaxUs)
        .field("return_max_us", &T::returnMaxUs)
        .field("wakes_over_200us", &T::wakesOver200us)
        .field("wakes_over_1ms", &T::wakesOver1ms)
        .field("bridge_cpus", &T::bridgeCpus)
        .field("migrations", &T::migrations)
        .field("class_mismatches", &T::classMismatches)
        .field("longest_cycle_us", &T::longestCycleUs)
        .field("overruns_late_wait", &T::overrunsLateWait)
        .field("overruns_slow_bridge", &T::overrunsSlowBridge)
        .field("overruns_not_waiting", &T::overrunsNotWaiting)
        .build();
}

schema::Schema<DeadlineReport> deadlineSchema() {
    using T = DeadlineReport;
    const auto count = [](std::string text) {
        return schema::integerOf<std::uint64_t>().doc(std::move(text));
    };
    return schema::object<T>("engine_deadline")
        .field("quanta", &T::quanta, count("callbacks with frames since start (backend chunks)"))
        .field("over_budget", &T::overBudget,
               count("quanta that took longer than their frames at the device rate"))
        .field("p99_load", &T::p99Load,
               schema::number().doc("elapsed over budget at the 99th percentile, rounded up to "
                                    "0.01; 2 means twice the budget or more"))
        .field("max_us", &T::maxUs, schema::number().doc("the longest quantum"))
        .field("oversize", &T::oversize,
               count("callbacks longer than the plan's block, played silent"))
        .field("nonfinite_samples", &T::nonfinite,
               count("NaN or infinite output samples played as 0"))
        .build();
}

schema::Schema<CpuPlacement> cpuPlacementSchema() {
    using Method = CpuPlacement::Method;
    return schema::object<CpuPlacement>("cpu_placement")
        .field("method", &CpuPlacement::method,
               schema::enumeration<Method>({{Method::System, "system"},
                                            {Method::Hybrid, "hybrid"},
                                            {Method::Ideal, "ideal"},
                                            {Method::Workgroup, "workgroup"}}))
        .field("preferred_live_helpers", &CpuPlacement::preferredLiveHelpers,
               schema::integer().min(0).doc("helpers given preference, excluding the callback"))
        .build();
}

schema::Schema<EngineWorkgroup> engineWorkgroupSchema() {
    return schema::object<EngineWorkgroup>("engine_workgroup")
        .field("state", &EngineWorkgroup::state)
        .field("joined", &EngineWorkgroup::joined)
        .field("failed", &EngineWorkgroup::failed)
        .field("os_error", &EngineWorkgroup::osError)
        .field("message", &EngineWorkgroup::message)
        .field("hint", &EngineWorkgroup::hint)
        .build();
}

schema::Schema<MidiPortWarning> midiInputWarningSchema() {
    return schema::object<MidiPortWarning>("midi_input_warning")
        .field("device", &MidiPortWarning::device)
        .field("os_error", &MidiPortWarning::osError)
        .field("message", &MidiPortWarning::message)
        .field("hint", &MidiPortWarning::hint)
        .build();
}

}  // namespace

schema::Schema<EngineStatus> engineStatusSchema() {
    return schema::object<EngineStatus>("engine_status")
        .field("running", &EngineStatus::running)
        .field("preparing_audio", &EngineStatus::preparingAudio)
        .field("prepared_version", &EngineStatus::preparedVersion)
        .field("preparation_version", &EngineStatus::preparationVersion)
        .field("preparation_error", &EngineStatus::preparationError)
        .field("backend", &EngineStatus::backend)
        .field("sample_rate", &EngineStatus::sampleRate)
        .field("block", &EngineStatus::block)
        .field("period", &EngineStatus::period)
        .field("plan_latency", &EngineStatus::planLatency)
        .field("device_latency", &EngineStatus::deviceLatency)
        .field("xruns", &EngineStatus::xruns)
        .field("bridge_late", &EngineStatus::bridgeLate)
        .field("bridge_timing", &EngineStatus::bridgeTiming, engineBridgeTimingSchema())
        .field("deadline", &EngineStatus::deadline, deadlineSchema())
        .field("midi_dropped", &EngineStatus::midiDropped)
        .field("midi_inputs", &EngineStatus::midiInputs)
        .field("midi_outputs", &EngineStatus::midiOutputs)
        .field("midi_lead_frames", &EngineStatus::midiLeadFrames)
        .field("midi_out_dropped", &EngineStatus::midiOutDropped)
        .field("midi_output_warnings", &EngineStatus::midiOutputWarnings,
               schema::arrayOf(midiInputWarningSchema()))
        .field("midi_output_latency", &EngineStatus::midiOutputLatency)
        .field("midi_warnings", &EngineStatus::midiWarnings,
               schema::arrayOf(midiInputWarningSchema()))
        .field("midi_devices_changed", &EngineStatus::midiDevicesChanged)
        .field("midi_devices_message", &EngineStatus::midiDevicesMessage)
        .field("cycles", &EngineStatus::cycles)
        .field("process_errors", &EngineStatus::processErrors)
        .field("restart_needed", &EngineStatus::restartNeeded)
        .field("anticipative", &EngineStatus::anticipative)
        .field("anticipation_misses", &EngineStatus::anticipationMisses)
        .field("disk_misses", &EngineStatus::diskMisses,
               schema::integer().doc("Callback cycles without sound because the disk had not "
                                     "brought the audio in time"))
        .field("live_helpers", &EngineStatus::liveHelpers)
        .field("scheduling", &EngineStatus::scheduling, engineSchedulingSchema())
        .field("cpu_placement", &EngineStatus::cpuPlacement, cpuPlacementSchema())
        .field("workgroup", &EngineStatus::workgroup, engineWorkgroupSchema())
        .field("warnings", &EngineStatus::warnings)
        .field("memory_lock", &EngineStatus::memoryLock, runtimeProtectionSchema())
        .field("cpu_idle_latency", &EngineStatus::cpuIdleLatency, cpuIdleLatencySchema())
        .field("thp_opt_out", &EngineStatus::thpOptOut, thpOptOutSchema())
        .field("audio_page_faults", &EngineStatus::audioPageFaults, audioPageFaultsSchema())
        .field("meter_drops", &EngineStatus::meterDrops, meterDropsSchema())
        .field("failed_fx", &EngineStatus::failedFx)
        .field("disabled_fx", &EngineStatus::disabledFx,
               schema::arrayOf(schema::string())
                   .doc("fx whose plug-in this run has disabled (plugin.override): the strip "
                        "passes audio through"))
        .field("bridge_threads_refused", &EngineStatus::bridgeThreadsRefused)
        .field("dropped", &EngineStatus::dropped)
        .field("voice_dropped", &EngineStatus::voiceDropped)
        .field("modulation_deferred", &EngineStatus::modulationDeferred,
               schema::integer().doc("Modulation events that waited past their grid point for "
                                     "room in a block"))
        .field("failed_errors", &EngineStatus::failedErrors)
        .field("sync", &EngineStatus::sync, syncStatusSchema())
        .build();
}

void registerEngineStatusCommand(cmd::Registry& registry) {
    Command<NoArgs, EngineStatus> c("engine.status", Kind::Query);
    c.summary = "Engine state: backend, rate, block, device period, latency, xruns.";
    c.description =
        "During preparing_audio the previous plan stays audible; just after a start, playback "
        "waits for the audio. prepared_version names the last compiled version, "
        "preparation_version the pending target (0 when idle), "
        "preparation_error any failure. plan_latency includes plug-in delay and "
        "midi_lead_frames. device_latency counts frames to the device. On restart_needed "
        "(rate change or device loss), use engine.stop then engine.start. "
        "midi_inputs and midi_outputs mirror midi.inputs.get and midi.outputs.get, including "
        "timing, loss and sent sync types. midi_devices_changed is advisory. Audio continues "
        "with fixed port names until restart (see midi_devices_message). midi_dropped counts "
        "rejected or lost inputs. midi_out_dropped includes rejections, queue/device loss "
        "and events discarded at shutdown. midi_warnings and midi_output_warnings list "
        "skipped ports with device, numeric os_error, message and hint. midi_output_latency "
        "gives signed audio minus MIDI frames per output. sync matches sync.get status. "
        "Since start, deadline.quanta counts nonempty callbacks, over_budget counts overruns "
        "and max_us gives the longest callback. p99_load is the 99th percentile of elapsed "
        "time divided by budget (2 means 200% or more). oversize counts silenced blocks and "
        "nonfinite_samples counts invalid samples zeroed before output. meter_drops counts "
        "missing peak/RMS records per renderer or callback ring. Audio continues. dropped "
        "and voice_dropped count lost plug-in output and voice records. "
        "memory_lock reports host-only requested/active status and optional OS error and "
        "hint even while stopped. Linux cpu_idle_latency reports the same for the 20 "
        "microsecond idle limit. automatic means live bridging triggered it without the "
        "option, with no warning on refusal. CPU frequency policy stays unchanged. Linux "
        "thp_opt_out reports active, advised_only, inherited (preserved at stop) and any "
        "error excluding transparent huge pages. audio_page_faults reports faults since "
        "start. scope is audio_threads on Linux (callback and live helpers), process on "
        "macOS and Windows (major omitted), or none while stopped. If saturated, minor=0 and "
        "major absent mean unavailable. "
        "live_helpers is capacity. cpu_placement.method reports system, hybrid (Linux "
        "masks), ideal (Windows hints) or workgroup (macOS width). preferred_live_helpers "
        "excludes the callback. scheduling reports policy (none, normal, fifo, rr, high) and "
        "priority at start for callback, live helpers, renderer and background workers. "
        "Background RT runs below the RT callback where possible. CoreAudio workgroup "
        "reports state (none, ready, joined, partial or failed), helper joins, refusals and "
        "last OS error with hint. warnings includes scheduling fallbacks and plan warnings. "
        "failed_fx lists instances with processing errors, non-finite output or bridge "
        "failures. failed_errors gives code, message, path, hint and optional incident "
        "(crash.read may lack the report). Use fx.restart to recover. bridge_late counts "
        "callbacks missing a bridge deadline (larger of one period and 2 ms), also counted "
        "in xruns. Late or failed effects pass compensated dry audio. Instruments contribute "
        "no wet signal. bridge_threads_refused lists plug-ins whose bridge kept its previous "
        "scheduling and may fall behind. Grant real-time privileges and restart.";
    c.tags = {"engine"};
    c.result = engineStatusSchema();
    c.examples = {{"Not running", j("{}"),
                   j(R"({"running": false, "backend": "", "sample_rate": 0.0, "block": 0,
                 "period": 0, "plan_latency": 0, "device_latency": 0, "xruns": 0, "bridge_late": 0, "bridge_timing": {"calls": 0, "late": 0, "settles": 0, "past_deadline": 0, "spun": 0, "wait_max_us": 0, "wait_mean_us": 0, "wake_max_us": 0, "wake_mean_us": 0, "work_max_us": 0, "return_max_us": 0, "wakes_over_200us": 0, "wakes_over_1ms": 0, "bridge_cpus": [], "migrations": 0, "class_mismatches": 0, "longest_cycle_us": 0, "overruns_late_wait": 0, "overruns_slow_bridge": 0, "overruns_not_waiting": 0}, "deadline": {"quanta": 0, "over_budget": 0, "p99_load": 0, "max_us": 0, "oversize": 0, "nonfinite_samples": 0}, "midi_dropped": 0, "midi_warnings": [], "midi_out_dropped": 0, "midi_output_warnings": [], "midi_output_latency": [], "midi_inputs": [], "midi_outputs": [], "midi_lead_frames": 0,
                 "midi_devices_changed": false, "midi_devices_message": "",
                 "preparing_audio": false, "preparation_error": "",
                 "prepared_version": 0, "preparation_version": 0,
                 "cycles": 0, "process_errors": 0, "restart_needed": false,
                 "anticipative": false, "anticipation_misses": 0, "disk_misses": 0, "live_helpers": 0,
                 "scheduling": {"callback": {"policy": "none", "priority": 0},
                                "live": {"policy": "none", "priority": 0},
                                "renderer": {"policy": "none", "priority": 0},
                                "background": {"policy": "none", "priority": 0}},
                 "cpu_placement": {"method": "system", "preferred_live_helpers": 0},
                 "workgroup": {"state": "none", "joined": 0, "failed": 0, "os_error": 0,
                               "message": "", "hint": ""},
                 "warnings": [],
                 "memory_lock": {"requested": false, "active": false},
                 "cpu_idle_latency": {"requested": false, "active": false, "automatic": false},
                 "thp_opt_out": {"active": false, "advised_only": false, "inherited": false},
                 "audio_page_faults": {"scope": "none", "minor": 0, "major": 0, "threads": 0,
                                       "saturated": false},
                 "meter_drops": {"renderer": 0, "callback": 0}, "failed_fx": [], "disabled_fx": [],
                 "bridge_threads_refused": [],
                 "dropped": 0, "voice_dropped": 0, "modulation_deferred": 0, "failed_errors": [], "sync": "<any>"})"),
                   "empty"}};
    c.run = [](const NoArgs&, Context& ctx) -> Result<EngineStatus> {
        return app(ctx).engineStatus();
    };
    addChecked(registry, std::move(c));
}

}  // namespace supple::engine
