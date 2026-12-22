// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/engine/midi_ports.h"
#include <cmath>
#include <system_error>
#include "supple/base/files.h"
#include "supple/base/paths.h"
#include "supple/json/config.h"
#include "supple/json/json.h"
namespace supple::engine {
MidiPortSettings midiPortSettings(const MidiPortPreferences& preferences, std::string_view name) {
    MidiPortSettings result;
    const auto found = preferences.find(name);
    if (found == preferences.end()) return result;
    const auto& record = found->second;
    if (const auto* value = record.find("enabled")) result.enabled = value->asBool();
    if (const auto* value = record.find("offset_ms")) result.offsetMs = value->asDouble();
    if (const auto* value = record.find("reset_on_stop")) result.resetOnStop = value->asBool();
    auto flag = [&](const char* key, bool& out) {
        if (const auto* value = record.find(key)) out = value->asBool();
    };
    flag("clock", result.clock);
    flag("transport", result.transport);
    flag("spp", result.spp);
    flag("mtc", result.mtc);
    flag("clock_while_stopped", result.clockWhileStopped);
    return result;
}
namespace {
bool outputFlag(std::string_view key) {
    return key == "reset_on_stop" || key == "clock" || key == "transport" || key == "spp" ||
           key == "mtc" || key == "clock_while_stopped";
}
}  // namespace
bool midiPortRecordIdle(const json::Value& record) {
    if (!record.isObject()) return false;
    for (const auto& field : record.asObject()) {
        const auto& v = field.value;
        const bool idle = field.key == "enabled" || field.key == "reset_on_stop"
                              ? v.isBool() && v.asBool()
                          : field.key == "offset_ms" ? v.isNumber() && v.asDouble() == 0
                          : outputFlag(field.key)    ? v.isBool() && !v.asBool()
                                                     : false;
        if (!idle) return false;
    }
    return true;
}
Result<MidiPortPreferences> parseMidiPortPreferences(const json::Value& value, bool output) {
    const std::string path = output ? "/midi_outputs" : "/midi_inputs";
    auto fail = [&](const std::string& at) -> Result<MidiPortPreferences> {
        return Error("midi.preferences", "invalid MIDI port settings", at,
                     "use port-name objects with enabled boolean, finite offset_ms in -1000..1000, "
                     "and output booleans reset_on_stop, clock, transport, spp, mtc and "
                     "clock_while_stopped");
    };
    if (!value.isObject()) return fail(path);
    MidiPortPreferences result;
    for (const auto& entry : value.asObject()) {
        if (entry.key.empty() || !entry.value.isObject()) return fail(path);
        for (const auto& field : entry.value.asObject()) {
            if ((field.key == "enabled" || outputFlag(field.key)) && !field.value.isBool())
                return fail(path + "/" + entry.key + "/" + field.key);
            if (field.key == "offset_ms" &&
                (!field.value.isNumber() || !std::isfinite(field.value.asDouble()) ||
                 std::abs(field.value.asDouble()) > 1000))
                return fail(path + "/" + entry.key + "/offset_ms");
            if (!output && outputFlag(field.key))
                return fail(path + "/" + entry.key + "/" + field.key);
        }
        result.emplace(entry.key, entry.value);
    }
    return result;
}
namespace {
constexpr std::string_view kSchema = "supple.midi_ports/1.0";
const char* section(bool output) { return output ? "midi_outputs" : "midi_inputs"; }
MidiPortPreferences validRecords(const json::Value& value, bool output,
                                 std::vector<MidiPortPreferenceWarning>& warnings) {
    MidiPortPreferences result;
    if (!value.isObject()) {
        auto parsed = parseMidiPortPreferences(value, output);
        warnings.push_back({"", parsed.error(), value, true});
        return result;
    }
    for (const auto& entry : value.asObject()) {
        auto single = json::Value::object();
        single[entry.key] = entry.value;
        auto parsed = parseMidiPortPreferences(single, output);
        if (parsed)
            result.insert(parsed->begin(), parsed->end());
        else
            warnings.push_back({entry.key, parsed.error(), entry.value});
    }
    return result;
}
void readRecords(const json::Value& doc, MidiPortRecords& out) {
    for (bool output : {false, true})
        if (const auto* value = doc.find(section(output)))
            (output ? out.outputs : out.inputs) =
                validRecords(*value, output, out.warnings[output ? 1 : 0]);
}
}  // namespace
std::filesystem::path defaultMidiPortsFile(std::string_view slug) {
    const auto root = paths::config();
    return root.empty() ? root : root / slug / "midi_ports.json";
}
MidiPortRecords loadMidiPorts(const std::filesystem::path& file) {
    MidiPortRecords out;
    if (file.empty()) return out;
    std::error_code ec;
    if (!std::filesystem::exists(file, ec) && !ec) {
        const auto text = readTextFile(file.parent_path() / "preferences.json");
        const auto doc = text ? json::parse(*text) : Result<json::Value>(json::Value());
        if (!doc || !doc->isObject() || (!doc->find(section(false)) && !doc->find(section(true))))
            return out;
        readRecords(*doc, out);
        (void)saveMidiPorts(file, out);  // else they are read from there again next time
        return out;
    }
    auto loaded = json::loadConfig(file, kSchema, MidiPortRecords{},
                                   [](const json::Value& doc, MidiPortRecords& records,
                                      std::vector<Error>&) { readRecords(doc, records); });
    for (const Error& problem : loaded.problems)
        for (auto& warnings : loaded->warnings) warnings.push_back({"", problem, {}, true});
    return std::move(loaded.value);
}
Status saveMidiPorts(const std::filesystem::path& file, const MidiPortRecords& records) {
    auto doc = json::Value::object({{"schema", std::string(kSchema)}});
    for (bool output : {false, true}) {
        const auto& preferences = output ? records.outputs : records.inputs;
        auto saved = midiPortPreferencesJson(preferences);
        for (const auto& warning : records.warnings[output ? 1 : 0]) {
            if (!warning.section) {
                if (!preferences.contains(warning.port)) saved[warning.port] = warning.raw;
            } else if (preferences.empty() && !warning.raw.isNull()) {
                saved = warning.raw;
            }
        }
        doc[section(output)] = std::move(saved);
    }
    return json::saveConfig(file, doc);
}
json::Value midiPortPreferencesJson(const MidiPortPreferences& preferences) {
    auto result = json::Value::object();
    for (const auto& [name, value] : preferences) result[name] = value;
    return result;
}
}  // namespace supple::engine
