// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The external sync settings (ADR-0070): what each may be, read and written as JSON.
#include "supple/engine/sync_settings.h"
#include <algorithm>
#include <cmath>
#include <variant>

namespace supple::engine {
namespace {
using S = SyncSettings;

// One setting. A text with `choices` is one of them, a number lies in [low, high].
struct Setting {
    std::string_view name;
    std::variant<std::string S::*, int S::*, double S::*, bool S::*> member;
    std::string_view wrong = {}, hint = {};
    std::vector<std::string_view> choices = {};
    double low = 0, high = 0;
};
const std::vector<Setting>& settings() {
    static const std::vector<Setting> all = {
        {.name = "source",
         .member = &S::source,
         .wrong = "source is off, midi_clock, mtc or ltc",
         .hint = "choose one of off, midi_clock, mtc and ltc",
         .choices = {"off", "midi_clock", "mtc", "ltc"}},
        {.name = "midi_input", .member = &S::midiInput},
        {.name = "ltc_input",
         .member = &S::ltcInput,
         .wrong = "ltc_input is a device input channel from 1 to 64",
         .hint = "use the input channel the LTC cable is on, 1-based",
         .low = 1,
         .high = 64},
        {.name = "follow_tempo", .member = &S::followTempo},
        {.name = "offset_ms",
         .member = &S::offsetMs,
         .wrong = "offset_ms is from -10000 to 10000",
         .hint = "use a small offset in milliseconds; positive plays behind the master",
         .low = -10000,
         .high = 10000},
        {.name = "on_loss",
         .member = &S::onLoss,
         .wrong = "on_loss is stop or freewheel",
         .hint = "stop stops the transport when the signal stops; freewheel keeps "
                 "going for freewheel_frames first",
         .choices = {"stop", "freewheel"}},
        {.name = "freewheel_frames",
         .member = &S::freewheelFrames,
         .wrong = "freewheel_frames is from 1 to 300",
         .hint = "the timecode frames to keep playing after the signal stops",
         .low = 1,
         .high = 300},
        {.name = "ltc_output", .member = &S::ltcOutput},
        {.name = "ltc_output_channel",
         .member = &S::ltcOutputChannel,
         .wrong = "ltc_output_channel is a device output channel from 1 to 64",
         .hint = "use a free output channel (not one a master plays to), 1-based",
         .low = 1,
         .high = 64},
        {.name = "ltc_level_db",
         .member = &S::ltcLevelDb,
         .wrong = "ltc_level_db is from -60 to 0",
         .hint = "-18 dBFS is the usual line-up level",
         .low = -60,
         .high = 0},
    };
    return all;
}

Error settingError(std::string_view name, std::string message, std::string hint) {
    return Error("sync.settings", std::move(message), "/" + std::string(name), std::move(hint));
}

// Whether a value is one the setting may have.
bool allowed(const Setting& s, const std::string& v) {
    return s.choices.empty() || std::ranges::find(s.choices, v) != s.choices.end();
}
bool allowed(const Setting& s, double v) { return std::isfinite(v) && v >= s.low && v <= s.high; }
bool allowed(const Setting&, bool) { return true; }
bool allowed(const Setting& s, int v) { return allowed(s, double(v)); }

// `v` as the type of the member; `out` is untouched when it is another type.
Status read(const Setting& s, const json::Value& v, std::string& out) {
    if (!v.isString())
        return settingError(s.name, std::string(s.name) + " must be a string",
                            "give it as a string");
    out = v.asString();
    return {};
}
Status read(const Setting& s, const json::Value& v, bool& out) {
    if (!v.isBool())
        return settingError(s.name, std::string(s.name) + " must be true or false",
                            "use a boolean");
    out = v.asBool();
    return {};
}
Status read(const Setting& s, const json::Value& v, double& out) {
    if (!v.isNumber())
        return settingError(s.name, std::string(s.name) + " must be a number", "use a number");
    out = v.asDouble();
    return {};
}
Status read(const Setting& s, const json::Value& v, int& out) {
    if (!v.isNumber() || v.asDouble() != std::floor(v.asDouble()) || std::abs(v.asDouble()) > 1e6)
        return settingError(s.name, std::string(s.name) + " must be a whole number",
                            "use an integer");
    out = static_cast<int>(v.asDouble());
    return {};
}

const char* typeName(const Setting& s) {
    constexpr const char* kTypes[] = {"string", "integer", "number", "boolean"};
    return kTypes[s.member.index()];
}
}  // namespace

std::optional<SyncSource> syncSourceNamed(std::string_view name) {
    for (SyncSource s : {SyncSource::Off, SyncSource::MidiClock, SyncSource::Mtc, SyncSource::Ltc})
        if (syncSourceName(s) == name) return s;
    return std::nullopt;
}

Status validateSyncSettings(const SyncSettings& values) {
    for (const Setting& s : settings())
        if (!std::visit([&](auto member) { return allowed(s, values.*member); }, s.member))
            return settingError(s.name, std::string(s.wrong), std::string(s.hint));
    return {};
}

Result<SyncSettings> parseSyncSettings(const json::Value& value, SyncSettings base) {
    if (!value.isObject())
        return settingError("", "sync settings must be an object",
                            "e.g. {\"source\": \"mtc\", \"midi_input\": \"Interface\"}");
    for (const auto& given : value.asObject()) {
        const auto s = std::ranges::find(settings(), given.key, &Setting::name);
        if (s == settings().end()) {
            std::string names;
            for (const Setting& each : settings())
                names += (names.empty() ? "" : ", ") + std::string(each.name);
            return settingError(given.key, "unknown sync setting " + given.key,
                                "the settings are " + names);
        }
        SUPPLE_TRY(std::visit([&](auto member) { return read(*s, given.value, base.*member); },
                              s->member));
    }
    SUPPLE_TRY(validateSyncSettings(base));
    return base;
}

json::Value syncSettingsJson(const SyncSettings& values) {
    json::Value out = json::Value::object();
    for (const Setting& s : settings())
        std::visit([&](auto member) { out[std::string(s.name)] = json::Value(values.*member); },
                   s.member);
    return out;
}

json::Value syncSettingsSchema() {
    json::Value properties = json::Value::object();
    for (const Setting& s : settings()) {
        auto property = json::Value::object({{"type", typeName(s)}});
        if (!s.choices.empty()) {
            property["enum"] = json::Value::array();
            for (const auto choice : s.choices) property["enum"].push_back(std::string(choice));
        }
        if (s.low < s.high) {
            property["minimum"] = static_cast<std::int64_t>(s.low);
            property["maximum"] = static_cast<std::int64_t>(s.high);
        }
        properties[std::string(s.name)] = std::move(property);
    }
    return json::Value::object({{"type", "object"},
                                {"properties", std::move(properties)},
                                {"additionalProperties", false}});
}

}  // namespace supple::engine
