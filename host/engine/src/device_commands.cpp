// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Audio engine commands: engine.devices, engine.start, engine.stop, engine.inputs and
// engine.status.
#include "command_helpers.h"

namespace supple::engine {

namespace {

// --- engine / transport -------------------------------------------------------------------

enum class BackendArg { Jack, Dummy, PortAudio };

struct EngineStopDone {
    std::optional<std::vector<std::string>> warnings;
};
struct EngineDevicesArgs {
    std::optional<BackendArg> backend;
};

struct EngineDevicesResult {
    std::vector<AudioDevice> devices;
};

struct EngineStartArgs {
    std::optional<BackendArg> backend;
    std::optional<std::string> hostApi, inputDevice, outputDevice;
    std::optional<double> rate;
    std::optional<std::int64_t> inputs, outputs;
    std::optional<std::int64_t> block;
    std::optional<bool> anticipative, forceGraph, hybridScheduling;
};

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

// memory_lock's fields, and whether a live bridged plug-in holds it (ADR-0086).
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

schema::Schema<MidiInputWarning> midiInputWarningSchema() {
    return schema::object<MidiInputWarning>("midi_input_warning")
        .field("device", &MidiInputWarning::device)
        .field("os_error", &MidiInputWarning::osError)
        .field("message", &MidiInputWarning::message)
        .field("hint", &MidiInputWarning::hint)
        .build();
}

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
                                     "room in a block (ADR-0096)"))
        .field("failed_errors", &EngineStatus::failedErrors)
        .field("sync", &EngineStatus::sync, syncStatusSchema())
        .build();
}

}  // namespace

void registerDeviceCommands(cmd::Registry& registry) {
    const auto backendSchema =
        schema::enumeration<BackendArg>({{BackendArg::Jack, "jack"},
                                         {BackendArg::Dummy, "dummy"},
                                         {BackendArg::PortAudio, "portaudio"}});
    // ---------------------------------------------------------------- engine.*
    [&] {
        Command<EngineDevicesArgs, EngineDevicesResult> c("engine.devices", Kind::Query);
        c.summary = "List audio devices: names, host APIs, rates, channel counts.";
        c.description =
            "Enumerates PortAudio devices on macOS/Windows without opening a stream. "
            "backend defaults to portaudio; dummy returns an empty list without initializing "
            "hardware. Use exact host_api and name values with engine.start. Linux uses JACK "
            "ports and returns backend.unsupported; engine.inputs lists running JACK inputs.";
        c.tags = {"engine"};
        c.args = schema::object<EngineDevicesArgs>("engine_devices_args")
                     .field("backend", &EngineDevicesArgs::backend, backendSchema)
                     .build();
        const auto device = schema::object<AudioDevice>("audio_device")
                                .field("host_api", &AudioDevice::hostApi)
                                .field("name", &AudioDevice::name)
                                .field("inputs", &AudioDevice::inputs)
                                .field("outputs", &AudioDevice::outputs)
                                .field("default_rate", &AudioDevice::defaultRate)
                                .field("default_input", &AudioDevice::defaultInput)
                                .field("default_output", &AudioDevice::defaultOutput)
                                .build();
        c.result = schema::object<EngineDevicesResult>("engine_devices_result")
                       .field("devices", &EngineDevicesResult::devices, schema::arrayOf(device))
                       .build();
        c.errors = {{"backend.unsupported", "native device enumeration is unavailable",
                     "use engine.inputs with JACK"}};
        c.examples = {
            {"Without hardware", j(R"({"backend":"dummy"})"), j(R"({"devices":[]})"), "empty"}};
        c.run = [](const EngineDevicesArgs& args, Context&) -> Result<EngineDevicesResult> {
            if (args.backend == BackendArg::Dummy) return EngineDevicesResult{};
            if (args.backend == BackendArg::Jack)
                return Error("backend.unsupported", "JACK exposes graph ports", "/backend",
                             "use engine.inputs while JACK is running");
            auto devices = PortAudioBackend::devices();
            if (!devices) return std::move(devices).error();
            return EngineDevicesResult{std::move(*devices)};
        };
        addChecked(registry, std::move(c));
    }();
    [&] {
        Command<EngineStartArgs, EngineStatus> c("engine.start", Kind::Action,
                                                 cmd::Exposure::McpTool);
        c.summary = "Start playback through JACK, native PortAudio, or a device-free dummy.";
        c.description =
            "backend: jack (Linux default), portaudio (macOS/Windows native device), or dummy "
            "(default "
            "elsewhere, no device). For portaudio, host_api, input_device and output_device "
            "select exact names from engine.devices. inputs defaults to 0 (playback only); "
            "outputs (the device channels masters can play to, track.set hw_output) defaults to "
            "one per physical playback port with JACK (2 to 64) and 2 otherwise. rate defaults to "
            "the project rate; a rate given is asked of "
            "the device (CoreAudio switches the device's rate when it can, WASAPI converts) or, "
            "with JACK on PipeWire, suggested to the graph (node.rate: applied only while the "
            "devices are idle and the rate is allowed). force_graph (JACK on PipeWire, default "
            "false) instead forces block as the graph's quantum, and rate if given, while the "
            "engine runs. PortAudio opens up to "
            "16 native MIDI inputs and outputs; engine.inputs lists their names. Dummy is paced "
            "like a device. "
            "block: the device block in frames "
            "(default 256); the device's "
            "period may differ and is reported. anticipative (default true): render ahead of "
            "the playhead on worker threads (edits are heard up to 200 ms later); false renders "
            "everything in the audio callback. The engine runs at the device's rate (media "
            "is resampled; renders stay at the project's rate). Background and live thread "
            "capacities "
            "follow the app's Audio processing threads preference (Automatic by default). "
            "hybrid_scheduling defaults to the app preference (Automatic). Set false to leave "
            "CPU placement to the OS for this start. True respects a disabled preference. "
            "cpu_placement reports the applied policy. "
            "Live helpers join each callback with no added latency. memory_lock reports the "
            "default-off host-process memory policy: requested, active, and a structured OS "
            "error on failure. cpu_idle_latency reports the 20 microsecond PM QoS request: "
            "requested by the default-off option, or automatic, held on Linux while a bridged "
            "plug-in plays live; released on engine stop. thp_opt_out: on Linux the process is "
            "kept out of "
            "transparent huge pages while the engine runs (advised_only: regions a plug-in "
            "advised keep them). A protection failure does not prevent audio "
            "startup. MIDI output refusals are in midi_output_warnings; midi_output_latency "
            "reports signed audio-minus-MIDI frames per output. MIDI inputs that refuse to open "
            "are skipped: midi_warnings reports each "
            "device, numeric os_error, message and corrective hint; audio continues.";
        c.tags = {"engine"};
        c.args = schema::object<EngineStartArgs>("engine_start_args")
                     .field("backend", &EngineStartArgs::backend, backendSchema)
                     .field("host_api", &EngineStartArgs::hostApi)
                     .field("input_device", &EngineStartArgs::inputDevice)
                     .field("output_device", &EngineStartArgs::outputDevice)
                     .field("rate", &EngineStartArgs::rate, schema::number().range(1, 768000))
                     .field("inputs", &EngineStartArgs::inputs, schema::integer().range(0, 64))
                     .field("outputs", &EngineStartArgs::outputs, schema::integer().range(2, 64))
                     .field("block", &EngineStartArgs::block, schema::integer().range(16, 4096))
                     .field("anticipative", &EngineStartArgs::anticipative)
                     .field("force_graph", &EngineStartArgs::forceGraph)
                     .field("hybrid_scheduling", &EngineStartArgs::hybridScheduling)
                     .build();
        c.result = engineStatusSchema();
        c.errors = {
            {"engine.running", "the engine is already running", "engine.stop first"},
            {"backend.device.not_found", "the input or output device was not found",
             "choose an exact name from engine.devices"},
            {"backend.device.ambiguous", "two devices share the name",
             "rename one in its driver, or choose another host API"},
            {"backend.device.no_inputs", "the input device is listed without inputs",
             "set inputs to zero for playback only"},
            {"backend.device.channels", "the device has too few channels",
             "reduce inputs or outputs to the counts engine.devices shows"},
            {"backend.device.invalid", "the device is gone or held in exclusive mode",
             "list engine.devices again, or free the device"},
            {"backend.host_api.not_found", "the host API was not found",
             "choose an exact host_api from engine.devices"},
            {"backend.busy", "another stream or process holds the device",
             "stop it, then start again"},
            {"backend.driver", "the ASIO driver or the JACK server did not start",
             "close other apps using the driver, or start PipeWire with pipewire-jack"},
            {"backend.rate", "the device does not support the rate (ASIO: or is absent)",
             "name a rate engine.devices lists as the device's default_rate"},
            {"backend.config", "device format is invalid", "check rate and channel capacities"},
            {"backend.unavailable", "JACK is not installed", "install pipewire-jack"},
            {"backend.open", "the device did not open for another reason",
             "check engine.devices, rate and channels"},
            {"backend.unsupported", "backend is unavailable on this platform", "select dummy"}};
        c.examples = {
            {"Without a device", j(R"({"backend": "dummy", "block": 128})"),
             j(R"({"running": true, "backend": "dummy", "sample_rate": 48000.0, "block": 128,
                     "period": 128, "plan_latency": 0, "device_latency": 0, "xruns": 0, "bridge_late": 0, "bridge_timing": {"calls": 0, "late": 0, "settles": 0, "past_deadline": 0, "spun": 0, "wait_max_us": 0, "wait_mean_us": 0, "wake_max_us": 0, "wake_mean_us": 0, "work_max_us": 0, "return_max_us": 0, "wakes_over_200us": 0, "wakes_over_1ms": 0, "bridge_cpus": [], "migrations": 0, "class_mismatches": 0, "longest_cycle_us": 0, "overruns_late_wait": 0, "overruns_slow_bridge": 0, "overruns_not_waiting": 0}, "deadline": "<any>", "midi_dropped": 0, "midi_warnings": [], "midi_out_dropped": 0, "midi_output_warnings": [], "midi_output_latency": [], "midi_inputs": [], "midi_outputs": [], "midi_lead_frames": 0,
                     "midi_devices_changed": false, "midi_devices_message": "",
                     "preparing_audio": false, "preparation_error": "",
                     "prepared_version": "<any>", "preparation_version": 0,
                     "cycles": "<any>", "process_errors": 0, "restart_needed": false,
                     "anticipative": true, "anticipation_misses": 0, "live_helpers": "<any>",
                     "scheduling": {"callback": {"policy": "normal", "priority": 0},
                                    "live": "<any>",
                                    "renderer": {"policy": "normal", "priority": 0},
                                    "background": "<any>"},
                     "cpu_placement": {"method": "system", "preferred_live_helpers": 0},
                     "workgroup": {"state": "none", "joined": 0, "failed": 0, "os_error": 0,
                                   "message": "", "hint": ""},
                     "warnings": [],
                     "memory_lock": {"requested": false, "active": false},
                     "cpu_idle_latency": {"requested": false, "active": false, "automatic": false},
                     "thp_opt_out": "<any>", "audio_page_faults": "<any>",
                     "meter_drops": {"renderer": 0, "callback": 0}, "failed_fx": [], "disabled_fx": [],
                     "bridge_threads_refused": [],
                     "dropped": 0, "voice_dropped": 0, "modulation_deferred": 0, "failed_errors": [], "sync": "<any>"})"),
             "empty"}};
        c.run = [](const EngineStartArgs& a, Context& ctx) -> Result<EngineStatus> {
            EngineApp& app = engine::app(ctx);
#if defined(__linux__)
            constexpr auto defaultBackend = BackendArg::Jack;
#else
            constexpr auto defaultBackend = BackendArg::Dummy;
#endif
            const auto backend = a.backend.value_or(defaultBackend);
            EngineDeviceOptions device;
            device.native.hostApi = a.hostApi.value_or("");
            device.native.inputDevice = a.inputDevice.value_or("");
            device.native.outputDevice = a.outputDevice.value_or("");
            device.rate = a.rate.value_or(0);
            device.inputs = static_cast<std::uint32_t>(a.inputs.value_or(0));
            device.outputs = static_cast<std::uint32_t>(a.outputs.value_or(0));
            device.forceGraph = a.forceGraph.value_or(false);
            device.hybridScheduling = a.hybridScheduling.value_or(true);
            SUPPLE_TRY(app.startEngine(backend == BackendArg::Dummy  ? "dummy"
                                       : backend == BackendArg::Jack ? "jack"
                                                                     : "portaudio",
                                       static_cast<std::uint32_t>(a.block.value_or(256)),
                                       a.anticipative.value_or(true), device));
            return app.engineStatus();
        };
        addChecked(registry, std::move(c));
    }();
    [&] {
        Command<NoArgs, EngineStopDone> c("engine.stop", Kind::Action);
        c.summary = "Stop real-time playback and release the audio device.";
        c.description =
            "A clip launcher capture is kept, not lost: one running ends here, at what was heard. "
            "warnings names a capture launch.commit has not written; it stays committable "
            "after the engine starts again (launch.state's capture_kept).";
        c.tags = {"engine"};
        c.result = schema::object<EngineStopDone>("engine_stop_done")
                       .field("warnings", &EngineStopDone::warnings)
                       .build();
        c.examples = {{"Stop", j("{}"), j("{}"), "engine_running"}};
        c.run = [](const NoArgs&, Context& ctx) -> Result<EngineStopDone> {
            EngineApp& a = app(ctx);
            a.stopEngine();
            EngineStopDone out;
            // The same line a client in-process reads (captureKeptWarning).
            if (auto warning = a.captureKeptWarning())
                out.warnings = std::vector<std::string>{std::move(*warning)};
            return out;
        };
        addChecked(registry, std::move(c));
    }();
    [&] {
        Command<NoArgs, json::Value> c("engine.inputs", Kind::Query);
        c.summary = "The device's audio inputs, MIDI devices and master outputs.";
        c.description =
            "audio: one entry per input channel (channel, the 1-based number track.set "
            "record_input takes, and the device port it is connected to). midi: the MIDI devices "
            "(names track.set record_midi matches; JACK ports or native CoreMIDI/WinMM inputs, "
            "fixed until restart). midi_outputs: destination names for the hardware output API "
            "(routing and clock generation are separate). outputs: one entry per output channel "
            "(channel, the number "
            "track.set hw_output takes for a master, and the port it is connected to). While the "
            "engine is stopped: running false and "
            "empty lists (engine.start opens the device).";
        c.tags = {"engine", "record"};
        c.examples = {
            {"Stopped", j("{}"),
             j(R"({"running": false, "audio": [], "midi": [], "outputs": [], "midi_outputs": []})"),
             "empty"}};
        c.run = [](const NoArgs&, Context& ctx) -> Result<json::Value> {
            EngineApp& app = engine::app(ctx);
            const Backend* backend = app.backend();
            auto out = json::Value::object({{"running", backend != nullptr},
                                            {"audio", json::Value::array()},
                                            {"midi", json::Value::array()},
                                            {"midi_outputs", json::Value::array()},
                                            {"outputs", json::Value::array()}});
            if (!backend) return out;
            json::Value audio = json::Value::array();
            const auto names = backend->inputNames();
            const std::uint32_t count = backend->config().inputs;
            for (std::uint32_t ch = 0; ch < count; ++ch) {
                audio.push_back(
                    json::Value::object({{"channel", static_cast<std::int64_t>(ch + 1)},
                                         {"port", ch < names.size() ? names[ch] : std::string()}}));
            }
            json::Value outputs = json::Value::array();
            const auto outNames = backend->outputNames();
            for (std::uint32_t ch = 0; ch < backend->config().outputs; ++ch) {
                outputs.push_back(json::Value::object(
                    {{"channel", static_cast<std::int64_t>(ch + 1)},
                     {"port", ch < outNames.size() ? outNames[ch] : std::string()}}));
            }
            json::Value midi = json::Value::array();
            for (const std::string& name : backend->midiPorts()) midi.push_back(name);
            out["backend"] = backend->name();
            out["audio"] = std::move(audio);
            out["outputs"] = std::move(outputs);
            out["midi"] = std::move(midi);
            for (const auto& name : backend->midiOutputPorts()) out["midi_outputs"].push_back(name);
            return out;
        };
        addChecked(registry, std::move(c));
    }();
    [&] {
        Command<NoArgs, EngineStatus> c("engine.status", Kind::Query);
        c.summary = "Engine state: backend, rate, block, device period, latency, xruns.";
        c.description =
            "preparing_audio: source preparation is pending; the previous ready plan stays "
            "audible. "
            "prepared_version is the last compiled version, preparation_version the pending target "
            "(zero when idle); preparation_error explains a failed preparation. "
            "plan_latency: plugin delay plus prepared MIDI audio lead in frames; midi_lead_frames "
            "reports the latter. midi_inputs/midi_outputs give per-port "
            "enabled/timing/loss/warnings, and for outputs what each sends (clock, transport, "
            "spp, mtc), as midi.inputs.get/midi.outputs.get. device_latency: frames from "
            "the engine's outputs to the device. restart_needed: the device changed rate or went "
            "away; engine.stop and engine.start again. midi_devices_changed is advisory: "
            "MIDI topology changed but audio keeps running. midi_devices_message asks for an "
            "explicit engine restart to pick up the new set; existing port names stay fixed. "
            "midi_out_dropped counts hardware output rejections, queue/device loss and pending "
            "events discarded at shutdown. midi_output_warnings lists outputs skipped at start; "
            "midi_output_latency is signed audio-minus-MIDI latency per output, in frames. "
            "deadline compares each callback with its frame budget since start. quanta counts "
            "callbacks with frames, over_budget counts overruns, p99_load is the 99th percentile "
            "of elapsed time divided by budget (2 means 200% or more), max_us the longest "
            "callback. oversize counts blocks silenced, nonfinite_samples counts invalid samples "
            "zeroed before the device. "
            "sync: external sync (sync.get has the same status with the settings). "
            "midi_dropped: MIDI input messages/packets rejected or lost to bounded queues "
            "(JACK, native and dummy). midi_warnings lists inputs skipped at "
            "start, with "
            "device, numeric os_error, message and corrective hint. meter_drops: entries a full "
            "ring "
            "dropped (the renderer's, the audio callback's) — a track's peak/RMS missed a block, "
            "never audio. dropped/voice_dropped count lost plug-in output/voice records. "
            "memory_lock reports requested/active and an optional OS error with errno and a "
            "corrective hint, including while stopped. Bridges are excluded. cpu_idle_latency "
            "reports the owned 20 microsecond request with the same status/error fields, and "
            "automatic: held without the option because a bridged plug-in plays live (Linux; "
            "an automatic failure is no warning). It affects system idle while held and leaves "
            "CPU frequency policy unchanged. "
            "thp_opt_out: active, advised_only, inherited (the process was already kept out "
            "when the engine started; left as it was, not undone at stop) and an optional "
            "error, Linux only (khugepaged "
            "collapsing memory would stall audio threads). audio_page_faults: page faults since "
            "the engine started; scope audio_threads counts the callback's and live helpers' "
            "(Linux), process the whole process's (macOS, Windows, where major is omitted), none "
            "while stopped; saturated: the platform's counter stopped at its limit (macOS 32-bit "
            "counts), so minor is 0 and major omitted, not counts. "
            "live_helpers is the enabled live helper capacity. cpu_placement reports system "
            "placement, hybrid CPU masks on Linux, ideal processor hints on Windows or the macOS "
            "workgroup recommendation. scheduling: each thread class's "
            "policy (none, normal, fifo, rr, high) and priority as applied at start: the device "
            "callback, live helpers, renderer and background helpers (real-time below a "
            "real-time callback when permitted). workgroup: whether the live helpers joined the "
            "device's audio workgroup (macOS CoreAudio; state none, ready, joined, partial or "
            "failed, with the helper counts and the last refusal's OS error, message and hint). "
            "warnings includes scheduling fallbacks and "
            "plan warnings with corrective actions. failed_errors adds structured code, "
            "message, path and hint to each failure, and `incident`, the id of the local crash "
            "report the bridge's death may have caused (crash.read; the report may not exist), "
            "when it died of a signal or an exception. "
            "failed_fx lists failed instances, including processing errors, non-finite output "
            "and bridge failures. Use fx.restart to recreate an instance. "
            "bridge_late counts callback cycles with a missed bridge deadline (the larger of "
            "one period and 2 ms). xruns includes these cycles. Late or failed effects pass "
            "latency-compensated dry audio and instruments contribute no wet signal. "
            "bridge_threads_refused: isolated plugins whose bridge audio thread was refused "
            "the scheduling it asked for (it runs at what it had and can fall behind under "
            "load; grant real-time scheduling to the user and restart the engine).";
        c.tags = {"engine"};
        c.result = engineStatusSchema();
        c.examples = {{"Not running", j("{}"),
                       j(R"({"running": false, "backend": "", "sample_rate": 0.0, "block": 0,
                     "period": 0, "plan_latency": 0, "device_latency": 0, "xruns": 0, "bridge_late": 0, "bridge_timing": {"calls": 0, "late": 0, "settles": 0, "past_deadline": 0, "spun": 0, "wait_max_us": 0, "wait_mean_us": 0, "wake_max_us": 0, "wake_mean_us": 0, "work_max_us": 0, "return_max_us": 0, "wakes_over_200us": 0, "wakes_over_1ms": 0, "bridge_cpus": [], "migrations": 0, "class_mismatches": 0, "longest_cycle_us": 0, "overruns_late_wait": 0, "overruns_slow_bridge": 0, "overruns_not_waiting": 0}, "deadline": {"quanta": 0, "over_budget": 0, "p99_load": 0, "max_us": 0, "oversize": 0, "nonfinite_samples": 0}, "midi_dropped": 0, "midi_warnings": [], "midi_out_dropped": 0, "midi_output_warnings": [], "midi_output_latency": [], "midi_inputs": [], "midi_outputs": [], "midi_lead_frames": 0,
                     "midi_devices_changed": false, "midi_devices_message": "",
                     "preparing_audio": false, "preparation_error": "",
                     "prepared_version": 0, "preparation_version": 0,
                     "cycles": 0, "process_errors": 0, "restart_needed": false,
                     "anticipative": false, "anticipation_misses": 0, "live_helpers": 0,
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
    }();
}

}  // namespace supple::engine
