// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Audio engine commands: engine.devices, engine.start, engine.stop and engine.inputs.
#include "devices/device_commands.h"
#include "commands/command_helpers.h"

namespace supple::engine {
namespace {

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

auto backendSchema() {
    return schema::enumeration<BackendArg>({{BackendArg::Jack, "jack"},
                                            {BackendArg::Dummy, "dummy"},
                                            {BackendArg::PortAudio, "portaudio"}});
}

void addEngineDevices(cmd::Registry& registry) {
    Command<EngineDevicesArgs, EngineDevicesResult> c("engine.devices", Kind::Query);
    c.summary = "List audio devices: names, host APIs, rates, channel counts.";
    c.description =
        "Enumerates PortAudio devices on macOS/Windows without opening a stream. "
        "backend defaults to portaudio; dummy returns an empty list without initializing "
        "hardware. Use exact host_api and name values with engine.start. Linux uses JACK "
        "ports and returns backend.unsupported; engine.inputs lists running JACK inputs.";
    c.tags = {"engine"};
    c.args = schema::object<EngineDevicesArgs>("engine_devices_args")
                 .field("backend", &EngineDevicesArgs::backend, backendSchema())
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
}

Result<EngineStatus> engineStart(const EngineStartArgs& a, Context& ctx) {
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
}

void addEngineStart(cmd::Registry& registry) {
    Command<EngineStartArgs, EngineStatus> c("engine.start", Kind::Action, cmd::Exposure::McpTool);
    c.summary = "Start playback through JACK, native PortAudio, or a device-free dummy.";
    c.mcpHint =
        "Use engine.devices for exact PortAudio device names. The dummy backend needs no "
        "hardware.";
    c.description =
        "Use backend jack (Linux default), portaudio (native macOS/Windows) or dummy (paced, "
        "no device, default elsewhere). For portaudio use exact host_api, input_device and "
        "output_device names from engine.devices. inputs defaults to 0 (JACK opens up to 64). "
        "outputs defaults to "
        "JACK's physical playback port count (2-64), otherwise 2. Route masters with "
        "track.set hw_output. PortAudio opens up to 16 MIDI ports each way (engine.inputs). "
        "block requests 256 frames by default. Check period for the actual size. rate "
        "defaults to the project rate. CoreAudio tries to switch rates and WASAPI converts. "
        "On PipeWire JACK, a rate request suggests node.rate when idle and allowed. "
        "force_graph=true forces block and any supplied rate while running. Playback follows "
        "the device rate with media resampling. Renders use the project rate. "
        "anticipative=true (default) renders ahead on workers, delaying edits up to 200 ms. "
        "Set false for all processing in the callback. The app's Audio processing threads "
        "setting limits both pools (default Automatic). Live helpers add no latency. "
        "hybrid_scheduling=false leaves placement to the OS for this start. Otherwise the "
        "app preference applies (default Automatic). cpu_placement reports the active policy. "
        "memory_lock reports host memory locking (default off). On Linux, cpu_idle_latency "
        "reports a 20 microsecond idle limit requested while enabled or a bridged plug-in "
        "plays live. Stopping releases it. thp_opt_out excludes Linux transparent huge pages "
        "while running (advised_only allows explicit requests). Protection failures allow "
        "startup. See engine.status for diagnostics. "
        "midi_warnings and midi_output_warnings list skipped ports with OS errors and hints. "
        "midi_output_latency gives signed audio minus MIDI frames per output.";
    c.tags = {"engine"};
    c.args = schema::object<EngineStartArgs>("engine_start_args")
                 .field("backend", &EngineStartArgs::backend, backendSchema())
                 .field("host_api", &EngineStartArgs::hostApi)
                 .field("input_device", &EngineStartArgs::inputDevice)
                 .field("output_device", &EngineStartArgs::outputDevice)
                 .field("rate", &EngineStartArgs::rate, schema::number().range(1, 768000))
                 .field("inputs", &EngineStartArgs::inputs,
                        schema::integer().range(0, model::kMaxDeviceInputs))
                 .field("outputs", &EngineStartArgs::outputs,
                        schema::integer().range(2, model::kMaxDeviceOutputs))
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
        {"backend.busy", "another stream or process holds the device", "stop it, then start again"},
        {"backend.driver", "the ASIO driver or the JACK server did not start",
         "close other apps using the driver, or start PipeWire with pipewire-jack"},
        {"backend.rate", "the device does not support the rate (ASIO: or is absent)",
         "name a rate engine.devices lists as the device's default_rate"},
        {"backend.config", "device format is invalid", "check rate and channel capacities"},
        {"backend.unavailable", "JACK is not installed", "install pipewire-jack"},
        {"backend.open", "the device did not open for another reason",
         "check engine.devices, rate and channels"},
        {"backend.unsupported", "backend is unavailable on this platform", "select dummy"}};
    c.examples = {{"Without a device", j(R"({"backend": "dummy", "block": 128})"),
                   j(R"({"running": true, "backend": "dummy", "sample_rate": 48000.0, "block": 128,
                 "period": 128, "plan_latency": 0, "device_latency": 0, "xruns": 0, "bridge_late": 0, "bridge_timing": {"calls": 0, "late": 0, "settles": 0, "past_deadline": 0, "spun": 0, "wait_max_us": 0, "wait_mean_us": 0, "wake_max_us": 0, "wake_mean_us": 0, "work_max_us": 0, "return_max_us": 0, "wakes_over_200us": 0, "wakes_over_1ms": 0, "bridge_cpus": [], "migrations": 0, "class_mismatches": 0, "longest_cycle_us": 0, "overruns_late_wait": 0, "overruns_slow_bridge": 0, "overruns_not_waiting": 0}, "deadline": "<any>", "midi_dropped": 0, "midi_warnings": [], "midi_out_dropped": 0, "midi_output_warnings": [], "midi_output_latency": [], "midi_inputs": [], "midi_outputs": [], "midi_lead_frames": 0,
                 "midi_devices_changed": false, "midi_devices_message": "",
                 "preparing_audio": false, "preparation_error": "",
                 "prepared_version": "<any>", "preparation_version": 0,
                 "cycles": "<any>", "process_errors": 0, "restart_needed": false,
                 "anticipative": true, "anticipation_misses": 0, "disk_misses": 0, "live_helpers": "<any>",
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
    c.run = engineStart;
    addChecked(registry, std::move(c));
}

void addEngineStop(cmd::Registry& registry) {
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
        if (auto warning = a.captures().keptWarning())
            out.warnings = std::vector<std::string>{std::move(*warning)};
        return out;
    };
    addChecked(registry, std::move(c));
}

json::Value channelsJson(std::uint32_t count, const std::vector<std::string>& ports) {
    json::Value out = json::Value::array();
    for (std::uint32_t ch = 0; ch < count; ++ch)
        out.push_back(json::Value::object({{"channel", static_cast<std::int64_t>(ch + 1)},
                                           {"port", ch < ports.size() ? ports[ch] : ""}}));
    return out;
}

json::Value namesJson(const std::vector<std::string>& names) {
    json::Value out = json::Value::array();
    for (const auto& name : names) out.push_back(name);
    return out;
}

Result<json::Value> engineInputs(const NoArgs&, Context& ctx) {
    const Backend* backend = app(ctx).backend();
    if (!backend)
        return json::Value::object({{"running", false},
                                    {"audio", json::Value::array()},
                                    {"midi", json::Value::array()},
                                    {"midi_outputs", json::Value::array()},
                                    {"outputs", json::Value::array()}});
    return json::Value::object(
        {{"running", true},
         {"audio", channelsJson(backend->config().inputs, backend->inputNames())},
         {"midi", namesJson(backend->midi().inputs().names)},
         {"midi_outputs", namesJson(backend->midi().outputs().names)},
         {"outputs", channelsJson(backend->config().outputs, backend->outputNames())},
         {"backend", backend->name()}});
}

void addEngineInputs(cmd::Registry& registry) {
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
    c.run = engineInputs;
    addChecked(registry, std::move(c));
}

}  // namespace

void registerDeviceCommands(cmd::Registry& registry) {
    addEngineDevices(registry);
    addEngineStart(registry);
    addEngineStop(registry);
    addEngineInputs(registry);
}

}  // namespace supple::engine
