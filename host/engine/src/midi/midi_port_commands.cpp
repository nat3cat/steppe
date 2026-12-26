// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <algorithm>
#include <set>
#include "supple/base/ascii.h"
#include "supple/engine/app.h"
#include "supple/json/json.h"
#include "sync/midi_clock_outputs.h"
namespace supple::engine {
Status EngineApp::setMidiPreferences(MidiPortPreferences inputs, MidiPortPreferences outputs,
                                     bool save) {
    return applyMidiPreferences(std::move(inputs), std::move(outputs), save,
                                midiPreferencesWarnings_);
}
Status EngineApp::applyMidiPreferences(
    MidiPortPreferences inputs, MidiPortPreferences outputs, bool save,
    std::array<std::vector<MidiPortPreferenceWarning>, 2> warnings) {
    SUPPLE_TRY(parseMidiPortPreferences(midiPortPreferencesJson(inputs), false));
    SUPPLE_TRY(parseMidiPortPreferences(midiPortPreferencesJson(outputs), true));
    const auto oldInputs = midiInputsPreferences_, oldOutputs = midiOutputsPreferences_;
    // The ports belong to the plan, so what plays is compiled again. An edit whose audio is still
    // being made is loaded once that is there.
    const auto reload = [&] {
        const auto playing = engine()->latestSession();  // load() replaces it
        return engine()->load(playing ? *playing : head(), projectDir());
    };
    if (engine()) {
        engine()->setMidiPreferences(inputs, outputs);
        auto loaded = reload();
        if (!loaded) {
            engine()->setMidiPreferences(oldInputs, oldOutputs);
            return loaded;
        }
    }
    if (save) {
        auto written = saveMidiPorts(options_.midiPortsFile, {inputs, outputs, warnings});
        if (!written) {
            if (engine()) {
                engine()->setMidiPreferences(oldInputs, oldOutputs);
                (void)reload();
            }
            return written;
        }
    }
    ++midiPreferencesRevision_;
    midiInputsPreferences_ = std::move(inputs);
    midiOutputsPreferences_ = std::move(outputs);
    midiPreferencesWarnings_ = std::move(warnings);
    sync_.apply();  // clock and MTC output read the same records (ADR-0070)
    for (bool output : {false, true}) {
        const auto& preferences = output ? midiOutputsPreferences_ : midiInputsPreferences_;
        std::erase_if(midiPreferencesWarnings_[output ? 1 : 0], [&](const auto& warning) {
            return warning.section ? !preferences.empty() : preferences.contains(warning.port);
        });
    }
    return {};
}
Status EngineApp::setMidiPort(bool output, const std::string& name, const json::Value& edits) {
    if (name.empty())
        return Error("midi.port", "a MIDI port name is required", "/port",
                     "use a name from midi.inputs.get or midi.outputs.get");
    const auto state = midiPortsState(output);
    std::set<std::string> names, matches;
    for (const auto& port : state.asArray()) {
        const auto& exact = port.find("name")->asString();
        names.insert(exact);
        if (ascii::equalsIgnoreCase(name, exact)) matches.insert(exact);
    }
    std::string hint = "Exact port names:";
    for (const auto& exact : names) hint += " \"" + exact + "\"";
    hint += names.empty() ? " none; connect a MIDI device and restart the engine, or load its "
                            "recorded preferences"
                          : "; resolve ambiguous names or remove stale records, then retry";
    if (matches.size() != 1)
        return Error(matches.empty() ? "midi.port_unknown" : "midi.port_ambiguous",
                     matches.empty() ? "unknown MIDI port" : "MIDI port name is ambiguous", "/port",
                     hint);
    if (!edits.isObject())
        return Error("midi.preferences", "port edits must be an object", "/",
                     "use enabled and offset_ms, and for outputs reset_on_stop, clock, transport, "
                     "spp, mtc and clock_while_stopped");
    const auto& canonical = *matches.begin();
    auto inputs = midiInputsPreferences_, outputs = midiOutputsPreferences_;
    auto& preferences = output ? outputs : inputs;
    // What sets it up until it has a record of its own.
    auto others = preferences;
    others.erase(canonical);
    const auto* shared = midiPortRecord(others, canonical);
    const bool on = midiPortSettings(others, canonical).enabled;
    auto& record = preferences[canonical];
    if (!record.isObject()) {
        record = shared ? *shared : json::Value::object();
        if (record.find("enabled")) record["enabled"] = on;
        // An explicit correction starts from the skipped raw record, so valid
        // peers and future fields survive fixing its invalid member.
        for (const auto& warning : midiPreferencesWarnings_[output ? 1 : 0])
            if (!warning.section && warning.port == canonical && warning.raw.isObject())
                record = warning.raw;
    }
    for (const auto& entry : edits.asObject()) record[entry.key] = entry.value;
    // Under its canonical name, a record back at every default is dropped, unless one
    // it shares would then set the port up.
    if (!shared && midiPortRecordIdle(record)) preferences.erase(canonical);
    // The edit replaces a skipped record, idle or not: its raw value is not
    // written back and its warning goes once the edit succeeds.
    auto warnings = midiPreferencesWarnings_;
    std::erase_if(warnings[output ? 1 : 0], [&](const auto& warning) {
        return !warning.section && warning.port == canonical;
    });
    return applyMidiPreferences(std::move(inputs), std::move(outputs), true, std::move(warnings));
}
json::Value EngineApp::midiPortsState(bool output) const {
    auto ports = json::Value::array();
    const auto opened = !backend() ? MidiPorts{}
                        : output   ? backend()->midi().outputs()
                                   : backend()->midi().inputs();
    const auto& names = opened.names;
    const auto latency =
        backend() && output ? backend()->midiOutputLatency() : std::vector<std::int64_t>{};
    const auto& warnings = opened.warnings;
    const auto& preferences = output ? midiOutputsPreferences_ : midiInputsPreferences_;
    const auto& loadWarnings = midiPreferencesWarnings_[output ? 1 : 0];
    const std::string sectionName = output ? "MIDI outputs" : "MIDI inputs";
    const auto clockWarningsByPort = output && engine()
                                         ? clockWarnings(*engine(), midiOutputsPreferences_)
                                         : std::vector<std::vector<std::string>>{};
    std::vector<std::string> all = names;
    // A name several ports share stands for those that are there.
    const auto shared = [&](std::string_view name) {
        return std::any_of(names.begin(), names.end(), [&](const std::string& port) {
            return port != name && ascii::equalsIgnoreCase(midiPortFamily(port), name);
        });
    };
    for (const auto& warning : loadWarnings) {
        const auto& name = warning.port.empty() ? sectionName : warning.port;
        if (std::find(all.begin(), all.end(), name) == all.end()) all.push_back(name);
    }
    for (const auto& [name, settings] : preferences) {
        (void)settings;
        if (std::find(all.begin(), all.end(), name) == all.end() && !shared(name))
            all.push_back(name);
    }
    // A refused/busy port remains an addressable header with its startup
    // warning, even though the backend could not give it an open index.
    for (const auto& warning : warnings) {
        if (!warning.device.empty() && warning.device != "MIDI inputs" &&
            warning.device != "MIDI outputs" &&
            std::find(all.begin(), all.end(), warning.device) == all.end())
            all.push_back(warning.device);
    }
    const auto named = midiPortNames(view(), output);
    for (const auto& device : named) {
        if (output ? midiOutputPorts(names, device, named) != 0
                   : device.empty() || device == "*" || midiInputPorts(names, device, named))
            continue;
        if (std::none_of(all.begin(), all.end(),
                         [&](const auto& n) { return ascii::equalsIgnoreCase(n, device); }))
            all.push_back(device);
    }
    for (const auto& name : all) {
        const auto found = std::find(names.begin(), names.end(), name);
        const auto index = static_cast<std::size_t>(found - names.begin());
        const auto settings = midiPortSettings(preferences, name);
        const auto* record = midiPortRecord(preferences, name);
        auto port = record ? *record : json::Value::object();
        port["name"] = name;
        port["index"] = found == names.end() ? std::int64_t{-1} : static_cast<std::int64_t>(index);
        port["enabled"] = settings.enabled;
        port["offset_ms"] = settings.offsetMs;
        if (output) port["reset_on_stop"] = settings.resetOnStop;
        if (output)
            port["lead_ms"] = engine()
                                  ? double(engine()->midiLeadForOffset(index, settings.offsetMs)) *
                                        1000. / engine()->config().sampleRate
                                  : 0.;
        port["latency_ms"] = output && index < latency.size()
                                 ? double(latency[index]) * 1000. / backend()->config().sampleRate
                                 : 0.;
        // Routed MIDI, clock and MTC, and the backend's asynchronous loss.
        port["dropped"] =
            engine() && found != names.end()
                ? static_cast<std::int64_t>(engine()->midiPortDropped(output, index) +
                                            (output ? backend()->midi().outputDropped(index) +
                                                          engine()->syncOutputDropped(index)
                                                    : 0))
                : std::int64_t{0};
        port["warnings"] = json::Value::array();
        for (const auto& warning : loadWarnings)
            if (warning.port.empty() || warning.port == name) {
                auto w = json::Value::object(
                    {{"device", warning.port.empty() ? sectionName : warning.port},
                     {"os_error", 0},
                     {"code", warning.error.code},
                     {"path", warning.error.path},
                     {"message",
                      "Skipped malformed MIDI preference record: " + warning.error.message},
                     {"hint", warning.error.hint}});
                port["warnings"].push_back(std::move(w));
            }
        for (const auto& warning : warnings)
            if (warning.device == name || warning.device == "MIDI outputs" ||
                warning.device == "MIDI inputs") {
                auto w = json::Value::object({{"device", warning.device},
                                              {"os_error", warning.osError},
                                              {"message", warning.message},
                                              {"hint", warning.hint}});
                port["warnings"].push_back(std::move(w));
            }
        if (found == names.end()) {
            auto w = json::Value::object(
                {{"device", name},
                 {"os_error", 0},
                 {"message", "MIDI port is not currently available"},
                 {"hint", "connect the device and explicitly restart the engine"}});
            port["warnings"].push_back(std::move(w));
        }
        if (output)
            addClockReport(port, found == names.end() ? -1 : static_cast<int>(index), settings,
                           engine(), clockWarningsByPort);
        ports.push_back(std::move(port));
    }
    return ports;
}
namespace {
struct PortEdit {
    std::string port;
    std::optional<bool> enabled, reset;
    std::optional<double> offset;
    std::optional<bool> clock, transport, spp, mtc, clockWhileStopped;  // outputs
};
}  // namespace
void registerMidiPortCommands(cmd::Registry& registry) {
    for (bool output : {false, true}) {
        const std::string prefix = output ? "midi.outputs" : "midi.inputs";
        cmd::Command<cmd::NoArgs, json::Value> get(prefix + ".get", cmd::Kind::Query);
        get.summary = output ? "Hardware MIDI outputs: settings, clock/MTC, timing, loss, warnings."
                             : "Hardware MIDI inputs, timing, settings, loss and startup warnings.";
        get.description =
            output
                ? "ports contains name, zero-based index (-1 absent), enabled, offset_ms, "
                  "reset_on_stop, latency_ms (audio minus MIDI), dropped (routed MIDI, clock and "
                  "MTC, and device loss) and structured warnings. lead_ms is the shared lead "
                  "added to all audio, including monitoring. Clock output: clock, "
                  "transport, spp, mtc and clock_while_stopped as set; sends, what goes out now; "
                  "suppressed, what is set but not sent back to the sync master's device; "
                  "delay_ms (plan latency + latency + offset) and sent, the clock and MTC "
                  "messages since the engine started. Settings are machine preferences keyed by "
                  "exact port name; they are not project state."
                : "ports contains name, zero-based index (-1 absent), enabled, offset_ms, "
                  "latency_ms, dropped and structured warnings. A disabled input feeds nothing, "
                  "the sync chase included; offset_ms moves played and recorded MIDI, not the "
                  "chase (sync.set has its own offset). Settings are machine preferences keyed "
                  "by exact port name; they are not project state.";
        get.tags = {"midi", "engine"};
        get.examples = {
            {"No devices", json::Value::object(), json::parse(R"({"ports":[]})").value(), "empty"}};
        get.run = [output](const cmd::NoArgs&, cmd::Context& ctx) -> Result<json::Value> {
            return json::Value::object(
                {{"ports", ctx.service<EngineApp>().midiPortsState(output)}});
        };
        registry.add(std::move(get));
        cmd::Command<PortEdit, json::Value> set(prefix + ".set", cmd::Kind::Action);
        set.summary = output ? "Change one MIDI output: enabled, offset, reset, clock, SPP, MTC."
                             : "Change one machine MIDI port's enabled state and timing offset.";
        set.description =
            std::string(
                "port is a unique case-insensitive match to a present or recorded name; settings "
                "use its exact spelling. Omitted members keep their values; a record back at "
                "every default is removed. offset_ms is signed -1000..1000 milliseconds. "
                "Positive offsets delay. ") +
            (output ? "reset_on_stop defaults true. clock sends MIDI clock (24 per quarter "
                      "note) while playing; transport Start, Continue and Stop; spp Song "
                      "Position before Continue and on locates; mtc MIDI time code at the "
                      "project's timecode; clock_while_stopped keeps clocking at the tempo while "
                      "stopped. Clock and MTC leave with the audio they belong to, after the "
                      "plan's latency, the output's latency and offset_ms; nothing is sent "
                      "during a count-in. Applying settings releases disabled/changed output "
                      "routes. "
                    : "Inputs retain the existing channel input mechanism. ") +
            "Machine settings: not an undo step, not saved in the project. Returns the updated "
            "ports list.";
        auto fields = schema::object<PortEdit>("midi_port_edit");
        fields.field("port", &PortEdit::port, schema::string().minLength(1));
        fields.field("enabled", &PortEdit::enabled);
        fields.field("offset_ms", &PortEdit::offset, schema::number().range(-1000, 1000));
        if (output) {
            fields.field("reset_on_stop", &PortEdit::reset);
            fields.field("clock", &PortEdit::clock);
            fields.field("transport", &PortEdit::transport);
            fields.field("spp", &PortEdit::spp);
            fields.field("mtc", &PortEdit::mtc);
            fields.field("clock_while_stopped", &PortEdit::clockWhileStopped);
        }
        set.args = fields.build();
        set.tags = {"midi", "engine"};
        set.examples = {{"Disable a recorded port",
                         json::parse(R"({"port":"Test port","enabled":false})").value(),
                         json::parse(R"({"ports":"<any>"})").value(), "midi_ports"}};
        set.run = [output](const PortEdit& args, cmd::Context& ctx) -> Result<json::Value> {
            auto& app = ctx.service<EngineApp>();
            auto edits = json::Value::object();
            if (args.enabled) edits["enabled"] = *args.enabled;
            if (args.offset) edits["offset_ms"] = *args.offset;
            if (args.reset) edits["reset_on_stop"] = *args.reset;
            auto flag = [&](const char* key, const std::optional<bool>& value) {
                if (value) edits[key] = *value;
            };
            flag("clock", args.clock);
            flag("transport", args.transport);
            flag("spp", args.spp);
            flag("mtc", args.mtc);
            flag("clock_while_stopped", args.clockWhileStopped);
            SUPPLE_TRY(app.setMidiPort(output, args.port, edits));
            return json::Value::object({{"ports", app.midiPortsState(output)}});
        };
        registry.add(std::move(set));
    }
}
}  // namespace supple::engine
