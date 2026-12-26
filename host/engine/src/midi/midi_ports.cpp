// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/engine/midi_ports.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <numeric>
#include <system_error>
#include "supple/base/ascii.h"
#include "supple/base/files.h"
#include "supple/base/paths.h"
#include "supple/engine/device_midi.h"
#include "supple/json/config.h"
#include "supple/json/json.h"
#include "supple/model/session.h"
namespace supple::engine {
std::string_view midiPortFamily(std::string_view name) {
    const auto open = name.rfind(" (");
    if (open == std::string_view::npos || open == 0 || !name.ends_with(')')) return name;
    const auto number = name.substr(open + 2, name.size() - open - 3);
    const bool digits = !number.empty() && std::all_of(number.begin(), number.end(),
                                                       [](char c) { return c >= '0' && c <= '9'; });
    return digits ? name.substr(0, open) : name;
}
namespace {
// 2 for "Keys (2)", 0 for a name without a number.
long numberOf(std::string_view name) {
    const auto family = midiPortFamily(name);
    return family.size() == name.size() ? 0
                                        : std::strtol(name.data() + family.size() + 2, nullptr, 10);
}
bool isFamily(std::string_view port, std::string_view family) {
    return ascii::equalsIgnoreCase(midiPortFamily(port), family);
}
constexpr std::size_t kMaskPorts = 64;

// The one port `name`, a numbered one, may stand for: see midiInputPorts.
std::uint64_t portAlone(const std::vector<std::string>& ports, std::string_view name,
                        const std::vector<std::string>& names, bool output) {
    const auto family = midiPortFamily(name);
    if (family.size() == name.size()) return 0;
    std::size_t alone = ports.size();
    for (std::size_t p = 0; p < std::min(ports.size(), kMaskPorts); ++p) {
        if (!isFamily(ports[p], family)) continue;
        if (alone != ports.size() || ports[p].size() != family.size()) return 0;
        alone = p;
    }
    if (alone == ports.size()) return 0;
    const auto nearer = [&](const std::string& other) {
        if (other.empty() || other == "*") return false;
        return (output ? ascii::equalsIgnoreCase(ports[alone], other)
                       : ascii::containsIgnoreCase(ports[alone], other)) ||
               (isFamily(other, family) && numberOf(other) < numberOf(name));
    };
    return std::any_of(names.begin(), names.end(), nearer) ? 0 : std::uint64_t{1} << alone;
}
}  // namespace
std::vector<std::string> midiPortNames(const model::Session& s, bool output) {
    std::vector<std::string> names;
    for (const auto& route : s.routes) {
        const auto& device = output ? route.value->to.midiDevice : route.value->from.midiDevice;
        if (device && std::find(names.begin(), names.end(), *device) == names.end())
            names.push_back(*device);
    }
    return names;
}
std::uint64_t midiInputPorts(const std::vector<std::string>& ports, std::string_view name,
                             const std::vector<std::string>& names) {
    const auto mask = midiPortMask(ports, name);
    return mask ? mask : portAlone(ports, name, names, false);
}
std::uint64_t midiOutputPorts(const std::vector<std::string>& ports, std::string_view name,
                              const std::vector<std::string>& names) {
    std::uint64_t exact = 0, shared = 0;
    for (std::size_t p = 0; p < std::min(ports.size(), kMaskPorts); ++p) {
        const auto bit = std::uint64_t{1} << p;
        if (ascii::equalsIgnoreCase(ports[p], name)) exact |= bit;
        if (isFamily(ports[p], name)) shared |= bit;
    }
    return exact ? exact : shared ? shared : portAlone(ports, name, names, true);
}
void numberMidiPorts(std::vector<std::string>& names, const std::vector<std::string>& keys) {
    const std::vector<std::string> given = names;
    std::vector<std::size_t> order(names.size());
    std::iota(order.begin(), order.end(), std::size_t{0});
    std::stable_sort(order.begin(), order.end(),
                     [&](std::size_t a, std::size_t b) { return keys[a] < keys[b]; });
    std::map<std::string, int> last;
    for (const std::size_t i : order) {
        if (std::count(given.begin(), given.end(), given[i]) < 2) continue;
        int& number = last[given[i]];
        do {  // not one that another device is called
            names[i] = given[i] + " (" + std::to_string(++number) + ")";
        } while (std::find(given.begin(), given.end(), names[i]) != given.end());
    }
}
const json::Value* midiPortRecord(const MidiPortPreferences& preferences, std::string_view name) {
    auto found = preferences.find(name);
    if (found == preferences.end()) found = preferences.find(midiPortFamily(name));
    if (found != preferences.end()) return &found->second;
    const json::Value* only = nullptr;
    for (const auto& [port, record] : preferences) {
        if (midiPortFamily(port) != name) continue;
        if (only) return nullptr;
        only = &record;
    }
    return only;
}
MidiPortSettings midiPortSettings(const MidiPortPreferences& preferences, std::string_view name) {
    MidiPortSettings result;
    const auto* found = midiPortRecord(preferences, name);
    if (!found) return result;
    const auto& record = *found;
    const bool numbered =
        !preferences.contains(name) && !preferences.contains(midiPortFamily(name));
    if (const auto* value = record.find("enabled")) result.enabled = numbered || value->asBool();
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
