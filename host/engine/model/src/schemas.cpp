// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/model/schemas.h"
#include "music_recipe.h"
#include "note_turns.h"
#include "supple/model/follow.h"
#include "supple/model/render_settings.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <map>
#include <set>

namespace supple::model {

using schema::ObjectBuilder;
using schema::Schema;

namespace {

// Field helpers: `dflt(b, value)` marks the last field optional with that
// default and omits it from the output when equal.
template <class T, class M>
ObjectBuilder<T>& dflt(ObjectBuilder<T>& b, M value) {
    return b.defaultValue(std::move(value)).omitIfDefault();
}

Schema<int> intS() { return schema::integerOf<int>(); }
Schema<int> oversamplingSchema() {
    const auto integer = intS();
    const std::array allowed{1, 2, 4, 8};
    auto spec = integer.jsonSchema();
    spec["enum"] = json::Value::array();
    for (const int factor : allowed) spec["enum"].asArray().push_back(factor);
    return {"oversampling",
            [integer, allowed](const json::Value& v, int& out, schema::DecodeCtx& ctx,
                               const std::string& path) {
                if (!integer.decodeInto(v, out, ctx, path)) return false;
                if (std::find(allowed.begin(), allowed.end(), out) == allowed.end()) {
                    ctx.error("fx.oversampling", "oversampling must be 1, 2, 4 or 8", path,
                              "set oversampling to one of 1, 2, 4 or 8");
                    return false;
                }
                return true;
            },
            [integer](int v) { return integer.encode(v); }, spec};
}
Schema<double> num() { return schema::number(); }
Schema<std::string> str() { return schema::string(); }
Schema<bool> boolean() { return schema::boolean(); }
Schema<std::vector<Id>> ids() {
    auto array = schema::arrayOf(idSchema());
    return {"ids",
            [array](const json::Value& v, std::vector<Id>& out, schema::DecodeCtx& ctx,
                    const std::string& path) {
                out.clear();  // project.masters has a nonempty default
                return array.decodeInto(v, out, ctx, path);
            },
            [array](const std::vector<Id>& v) { return array.encode(v); }, array.jsonSchema()};
}

Schema<json::Value> jsonObject() {
    auto spec = json::Value::object({{"type", "object"}});
    return {"JSON object",
            [](const json::Value& v, json::Value& out, schema::DecodeCtx& c, const std::string& p) {
                if (!v.isObject()) {
                    c.error("schema.type", "expected an object", p);
                    return false;
                }
                out = v;
                return true;
            },
            [](const json::Value& v) { return v; }, spec};
}

// project.render: the typed render settings (render_settings.h), stored as
// their canonical JSON. Members before schema 2.3 migrate first.
Schema<json::Value> renderSettings() {
    auto decode = [](const json::Value& v, json::Value& out, schema::DecodeCtx& c,
                     const std::string& p) {
        if (!jsonObject().decodeInto(v, out, c, p)) return false;
        if (auto migrated = render::migrateLegacy(out, p); !migrated) {
            c.error(migrated.error().code, migrated.error().message, migrated.error().path,
                    migrated.error().hint);
            return false;
        }
        render::Settings settings;
        if (!render::settingsSchema().decodeInto(out, settings, c, p)) return false;
        out = render::toJson(settings);
        return true;
    };
    return {"render settings", decode, [](const json::Value& v) { return v; },
            render::settingsSchema().jsonSchema()};
}

std::string hex2(unsigned v) {
    char b[3];
    std::snprintf(b, sizeof b, "%02X", v & 0xff);
    return b;
}

// MIDI sequences in the compact row form (session-model §5.1): notes
// [start, length, channel (1-based), pitch, velocity, off_velocity, turns?],
// turns [[index into knobs, signed amount], …], controls
// [tick, kind, channel, number, value], sysex [tick, "F0 .. F7"].
Schema<midi::Sequence> sequenceSchema() {
    static constexpr std::pair<midi::ControlKind, const char*> kKinds[] = {
        {midi::ControlKind::CC, "cc"},
        {midi::ControlKind::ProgramChange, "program"},
        {midi::ControlKind::ChannelPressure, "pressure"},
        {midi::ControlKind::PolyPressure, "poly"},
        {midi::ControlKind::PitchBend, "bend"}};
    auto decode = [](const json::Value& v, midi::Sequence& out, schema::DecodeCtx& c,
                     const std::string& p) {
        if (!v.isObject()) {
            c.error("schema.type", "expected a MIDI sequence object", p);
            return false;
        }
        if (c.warnings)
            for (const auto& field : v.asObject())
                if (field.key != "ppq" && field.key != "length" && field.key != "notes" &&
                    field.key != "controls" && field.key != "sysex" && field.key != "knobs")
                    c.warnings->push_back({"schema.unknown_member", "ignored unknown member",
                                           json::pointerJoin(p, field.key)});
        auto intAt = [&](const json::Value& row, std::size_t i, std::int64_t lo, std::int64_t hi,
                         const std::string& at, std::int64_t& x) {
            if (i >= row.size()) {
                c.error("schema.type", "expected an integer", at + "/" + std::to_string(i));
                return false;
            }
            const auto path = at + "/" + std::to_string(i);
            if (!schema::integer().decodeInto(row.at(i), x, c, path)) return false;
            if (x < lo || x > hi) {
                c.error("schema.out_of_range", "value out of range", path,
                        std::to_string(lo) + " .. " + std::to_string(hi));
                return false;
            }
            return true;
        };
        bool ok = true;
        if (const auto* ppq = v.find("ppq"))
            ok &= schema::integerOf<int>().range(1, 32767).decodeInto(*ppq, out.ppq, c, p + "/ppq");
        if (const auto* len = v.find("length"))
            ok &= schema::integer().min(0).decodeInto(*len, out.length, c, p + "/length");
        for (const char* key : {"notes", "controls", "sysex"})
            if (const auto* rows = v.find(key); rows && !rows->isArray()) {
                c.error("schema.type", "expected an array", p + "/" + key);
                ok = false;
            }
        std::vector<std::shared_ptr<const midi::Knob>> knobs;
        if (const auto* table = v.find("knobs")) {
            if (!table->isArray()) {
                c.error("schema.type", "expected an array of instrument knobs", p + "/knobs");
                return false;
            }
            std::set<midi::Knob> unique;
            for (std::size_t i = 0; i < table->size(); ++i) {
                const auto at = p + "/knobs/" + std::to_string(i);
                midi::Knob knob;
                if (!schemaOf<midi::Knob>().decodeInto(table->at(i), knob, c, at)) return false;
                if (!unique.insert(knob).second) {
                    c.error("schema.key", "duplicate instrument knob definition", at,
                            "refer to the same knob from each note");
                    return false;
                }
                knobs.push_back(std::make_shared<const midi::Knob>(std::move(knob)));
            }
        }
        std::vector<bool> used(knobs.size());
        if (const auto* notes = v.find("notes"); notes && notes->isArray()) {
            for (std::size_t i = 0; i < notes->size(); ++i) {
                const auto& row = notes->at(i);
                const std::string at = p + "/notes/" + std::to_string(i);
                std::int64_t s = 0, l = 0, ch = 0, key = 0, vel = 0, off = 0;
                if (!row.isArray() || row.size() < 5 || row.size() > 7 ||
                    (row.size() == 7 && !row.at(6).isArray())) {
                    c.error("schema.type",
                            "a note is [start, length, channel, pitch, velocity, off_velocity?, "
                            "turns?]",
                            at);
                    ok = false;
                    continue;
                }
                if (!intAt(row, 0, 0, INT64_MAX / 4, at, s) ||
                    !intAt(row, 1, 0, INT64_MAX / 4, at, l) || !intAt(row, 2, 1, 16, at, ch) ||
                    !intAt(row, 3, 0, 127, at, key) || !intAt(row, 4, 1, 127, at, vel) ||
                    (row.size() > 5 && !intAt(row, 5, 0, 127, at, off))) {
                    ok = false;
                    continue;
                }
                out.notes.push_back({s, l, static_cast<std::uint8_t>(ch - 1),
                                     static_cast<std::uint8_t>(key), static_cast<std::uint8_t>(vel),
                                     static_cast<std::uint8_t>(off)});
                if (row.size() < 7) continue;
                const auto& cell = row.at(6);
                const std::string path = at + "/6";
                if (cell.size() == 0 || cell.size() > midi::kMaxTurns) {
                    c.error("schema.out_of_range", "expected one to eight turns", path,
                            "omit the seventh field on a plain note");
                    return false;
                }
                auto& turns = out.notes.back().turns;
                turns.reserve(cell.size());
                for (std::size_t j = 0; j < cell.size(); ++j) {
                    const auto& entry = cell.at(j);
                    const auto where = path + "/" + std::to_string(j);
                    if (!entry.isArray() || entry.size() != 2) {
                        c.error("schema.type", "a turn is [knob index, amount]", where);
                        return false;
                    }
                    std::int64_t index = 0;
                    double amount = 0;
                    if (!intAt(entry, 0, 0, static_cast<std::int64_t>(knobs.size()) - 1, where,
                               index) ||
                        !schema::number().decodeInto(entry.at(1), amount, c, where + "/1"))
                        return false;
                    const auto ref = static_cast<std::size_t>(index);
                    used[ref] = true;
                    turns.push_back({knobs[ref], amount});
                }
                if (auto valid = detail::checkTurns(turns, path); !valid) {
                    const auto& err = valid.error();
                    c.error(err.code, err.message, err.path, err.hint);
                    return false;
                }
            }
        }
        if (ok && std::find(used.begin(), used.end(), false) != used.end()) {
            c.error("schema.key", "unused instrument knob", p + "/knobs",
                    "keep only knobs referenced by a note");
            return false;
        }
        if (const auto* controls = v.find("controls"); controls && controls->isArray()) {
            for (std::size_t i = 0; i < controls->size(); ++i) {
                const auto& row = controls->at(i);
                const std::string at = p + "/controls/" + std::to_string(i);
                if (!row.isArray() || row.size() != 5 || !row.at(1).isString()) {
                    c.error("schema.type", "a control is [tick, kind, channel, number, value]", at);
                    ok = false;
                    continue;
                }
                midi::Control ctl;
                bool known = false;
                for (auto [k, name] : kKinds)
                    if (row.at(1).asString() == name) {
                        ctl.kind = k;
                        known = true;
                    }
                if (!known) {
                    c.error("schema.enum", "unknown control kind", at + "/1",
                            "cc, program, pressure, poly, bend");
                    ok = false;
                    continue;
                }
                std::int64_t t = 0, ch = 0, n = 0, val = 0;
                if (!intAt(row, 0, 0, INT64_MAX / 4, at, t) || !intAt(row, 2, 1, 16, at, ch) ||
                    !intAt(row, 3, 0, 127, at, n) ||
                    !intAt(row, 4, ctl.kind == midi::ControlKind::PitchBend ? -8192 : 0,
                           ctl.kind == midi::ControlKind::PitchBend ? 8191 : 127, at, val)) {
                    ok = false;
                    continue;
                }
                ctl.tick = t;
                ctl.channel = static_cast<std::uint8_t>(ch - 1);
                ctl.number = static_cast<std::uint8_t>(n);
                ctl.value = static_cast<std::int32_t>(val);
                out.controls.push_back(ctl);
            }
        }
        if (const auto* sysex = v.find("sysex"); sysex && sysex->isArray()) {
            for (std::size_t i = 0; i < sysex->size(); ++i) {
                const auto& row = sysex->at(i);
                const std::string at = p + "/sysex/" + std::to_string(i);
                if (!row.isArray() || row.size() != 2 || !row.at(0).isNumber() ||
                    !row.at(1).isString()) {
                    c.error("schema.type", "sysex is [tick, \"F0 .. F7\"]", at);
                    ok = false;
                    continue;
                }
                midi::Sysex x;
                if (!intAt(row, 0, 0, INT64_MAX / 4, at, x.tick)) {
                    ok = false;
                    continue;
                }
                const std::string& hex = row.at(1).asString();
                bool valid = !hex.empty() && hex.size() % 3 == 2;
                for (std::size_t k = 0; valid && k < hex.size(); k += 3) {
                    unsigned byte = 0;
                    const auto [end, ec] =
                        std::from_chars(hex.data() + k, hex.data() + k + 2, byte, 16);
                    valid = ec == std::errc{} && end == hex.data() + k + 2 &&
                            (k + 2 == hex.size() || hex[k + 2] == ' ');
                    if (valid) x.bytes.push_back(static_cast<std::uint8_t>(byte));
                }
                if (!valid || x.bytes.size() < 2 || x.bytes.front() != 0xF0 ||
                    x.bytes.back() != 0xF7 ||
                    std::any_of(x.bytes.begin() + 1, x.bytes.end() - 1,
                                [](std::uint8_t byte) { return byte > 0x7F; })) {
                    c.error("schema.type", "expected a hexadecimal F0 .. F7 sysex message",
                            at + "/1", "e.g. F0 7E 7F 09 01 F7");
                    ok = false;
                    continue;
                }
                out.sysex.push_back(std::move(x));
            }
        }
        return ok;
    };
    auto encode = [](const midi::Sequence& s) {
        auto v = json::Value::object({{"ppq", s.ppq}, {"length", s.length}});
        std::map<midi::Knob, std::int64_t> indices;
        auto knobs = json::Value::array();
        json::Value notes = json::Value::array();
        for (const auto& n : s.notes) {
            json::Value row = json::Value::array();
            row.push_back(n.start);
            row.push_back(n.length);
            row.push_back(n.channel + 1);
            row.push_back(n.pitch);
            row.push_back(n.velocity);
            row.push_back(n.offVelocity);
            if (!n.turns.empty()) {
                auto cell = json::Value::array();
                for (const auto& turn : n.turns) {
                    // A transaction may be diffed before its invariants run.
                    // Use an invalid reference for a missing descriptor.
                    std::int64_t index = -1;
                    if (turn.knob) {
                        const auto [it, added] = indices.try_emplace(
                            *turn.knob, static_cast<std::int64_t>(indices.size()));
                        if (added) knobs.push_back(toJson(*turn.knob));
                        index = it->second;
                    }
                    auto entry = json::Value::array();
                    entry.push_back(index);
                    entry.push_back(turn.amount);
                    cell.push_back(std::move(entry));
                }
                row.push_back(std::move(cell));
            }
            notes.push_back(std::move(row));
        }
        v["notes"] = std::move(notes);
        if (knobs.size()) v["knobs"] = std::move(knobs);
        if (!s.controls.empty()) {
            json::Value controls = json::Value::array();
            for (const auto& c : s.controls) {
                json::Value row = json::Value::array();
                row.push_back(c.tick);
                const char* name = "cc";
                for (auto [k, nm] : kKinds)
                    if (k == c.kind) name = nm;
                row.push_back(name);
                row.push_back(c.channel + 1);
                row.push_back(c.number);
                row.push_back(c.value);
                controls.push_back(std::move(row));
            }
            v["controls"] = std::move(controls);
        }
        if (!s.sysex.empty()) {
            json::Value sysex = json::Value::array();
            for (const auto& x : s.sysex) {
                std::string hex;
                for (std::uint8_t b : x.bytes) hex += (hex.empty() ? "" : " ") + hex2(b);
                json::Value row = json::Value::array();
                row.push_back(x.tick);
                row.push_back(hex);
                sysex.push_back(std::move(row));
            }
            v["sysex"] = std::move(sysex);
        }
        return v;
    };
    json::Value ex = json::Value::object();
    ex["type"] = "object";
    ex["description"] =
        "MIDI item: ppq, length (ticks), notes [[start, length, channel, pitch, "
        "velocity, off_velocity, turns?]], optional turns [[knob index, amount]] referring to "
        "knobs [{key, name, min, max}], controls [[tick, kind, channel, number, "
        "value]], sysex [[tick, \"F0 .. F7\"]]";
    return Schema<midi::Sequence>("midi sequence", decode, encode, ex);
}

// CLAP id -> value, as a JSON object keyed by the decimal id.
Schema<std::map<std::uint32_t, double>> paramValuesSchema() {
    auto inner = schema::mapOf(schema::number());
    auto decode = [inner](const json::Value& v, std::map<std::uint32_t, double>& out,
                          schema::DecodeCtx& c, const std::string& p) {
        std::map<std::string, double> tmp;
        if (!inner.decodeInto(v, tmp, c, p)) return false;
        for (const auto& [k, x] : tmp) {
            std::uint32_t id = 0;
            const auto [end, ec] = std::from_chars(k.data(), k.data() + k.size(), id);
            if (ec != std::errc{} || end != k.data() + k.size()) {
                c.error("schema.key", "parameter keys are unsigned 32-bit decimal ids",
                        json::pointerJoin(p, k), "use decimal digits from 0 to 4294967295");
                return false;
            }
            out[id] = x;
        }
        return true;
    };
    auto encode = [](const std::map<std::uint32_t, double>& m) {
        json::Value v = json::Value::object();
        for (const auto& [k, x] : m) v[std::to_string(k)] = x;
        return v;
    };
    return Schema<std::map<std::uint32_t, double>>("param values", decode, encode,
                                                   inner.jsonSchema());
}

auto timebaseS() {
    return schema::enumeration<Timebase>({{Timebase::Time, "time"},
                                          {Timebase::Beats, "beats"},
                                          {Timebase::BeatsPosition, "beats_position"}});
}

constexpr auto kFollowChoices = std::array<std::pair<ClipFollow, std::string_view>, 3>{
    {{ClipFollow::None, "none"}, {ClipFollow::Key, "key"}, {ClipFollow::Chords, "chords"}}};

}  // namespace

template <>
const Schema<Monitor>& schemaOf<Monitor>() {
    static const auto choices = schema::enumeration<Monitor>(
        {{Monitor::Off, "off"}, {Monitor::On, "on"}, {Monitor::Auto, "auto"}});
    return choices;
}

template <>
const Schema<FadeShape>& schemaOf<FadeShape>() {
    static const auto choices = schema::enumeration<FadeShape>({{FadeShape::Linear, "linear"},
                                                                {FadeShape::Slow, "slow"},
                                                                {FadeShape::Fast, "fast"},
                                                                {FadeShape::SlowFast, "slow_fast"},
                                                                {FadeShape::FastSlow, "fast_slow"},
                                                                {FadeShape::Cos, "cos"},
                                                                {FadeShape::Exp, "exp"}});
    return choices;
}

template <>
const Schema<ChannelMode>& schemaOf<ChannelMode>() {
    static const auto choices =
        schema::enumeration<ChannelMode>({{ChannelMode::Normal, "normal"},
                                          {ChannelMode::ReverseStereo, "reverse_stereo"},
                                          {ChannelMode::MonoMix, "mono_mix"},
                                          {ChannelMode::Left, "left"},
                                          {ChannelMode::Right, "right"}});
    return choices;
}

template <>
const Schema<Isolation>& schemaOf<Isolation>() {
    static const auto choices =
        schema::enumeration<Isolation>({{Isolation::Inherit, "inherit"},
                                        {Isolation::InProcess, "in_process"},
                                        {Isolation::SharedBridge, "shared_bridge"},
                                        {Isolation::Dedicated, "dedicated"}});
    return choices;
}

template <>
const Schema<MidiOutputMode>& schemaOf<MidiOutputMode>() {
    static const auto choices = schema::enumeration<MidiOutputMode>(
        {{MidiOutputMode::Replace, "replace"}, {MidiOutputMode::Merge, "merge"}});
    return choices;
}

template <>
const Schema<Tap>& schemaOf<Tap>() {
    static const auto choices = schema::enumeration<Tap>(
        {{Tap::PostFader, "post_fader"}, {Tap::PreFader, "pre_fader"}, {Tap::PreFx, "pre_fx"}});
    return choices;
}

template <>
const Schema<PointShape>& schemaOf<PointShape>() {
    static const auto choices =
        schema::enumeration<PointShape>({{PointShape::Linear, "linear"},
                                         {PointShape::Square, "square"},
                                         {PointShape::Slow, "slow"},
                                         {PointShape::FastStart, "fast_start"},
                                         {PointShape::FastEnd, "fast_end"},
                                         {PointShape::Bezier, "bezier"}});
    return choices;
}

template <>
const Schema<EnvMode>& schemaOf<EnvMode>() {
    static const Schema<EnvMode> choices = [] {
        const auto modes = schema::enumeration<EnvMode>({{EnvMode::Read, "read"},
                                                         {EnvMode::Touch, "touch"},
                                                         {EnvMode::Latch, "latch"},
                                                         {EnvMode::Write, "write"}});
        // Projects and saved branch steps up to 2.29 may name two modes that
        // did exactly what read and latch do.
        auto decode = [modes](const json::Value& v, EnvMode& out, schema::DecodeCtx& ctx,
                              const std::string& path) {
            if (v == "trim") {
                out = EnvMode::Read;
                return true;
            }
            if (v == "latch_preview") {
                out = EnvMode::Latch;
                return true;
            }
            return modes.decodeInto(v, out, ctx, path);
        };
        return Schema<EnvMode>{"mode", decode, [modes](EnvMode m) { return modes.encode(m); },
                               modes.jsonSchema()};
    }();
    return choices;
}

template <>
const Schema<ClipMode>& schemaOf<ClipMode>() {
    static const auto choices =
        schema::enumeration<ClipMode>({{ClipMode::Loop, "loop"}, {ClipMode::Once, "once"}});
    return choices;
}

template <>
const Schema<ClipFollow>& schemaOf<ClipFollow>() {
    static const auto choices = schema::enumeration<ClipFollow>(kFollowChoices);
    return choices;
}

Schema<Timebase> timebaseSchema() { return timebaseS(); }

Schema<sync::FrameRate> frameRateSchema() {
    using sync::FrameRate;
    std::vector<std::pair<FrameRate, std::string>> names;
    for (FrameRate r : {FrameRate::Fps23976, FrameRate::Fps24, FrameRate::Fps25,
                        FrameRate::Fps2997Drop, FrameRate::Fps2997, FrameRate::Fps30})
        names.emplace_back(r, std::string(sync::rateName(r)));
    auto spec = json::Value::object({{"type", "string"}, {"enum", json::Value::array()}});
    for (const auto& [rate, name] : names) spec["enum"].asArray().push_back(name);
    return Schema<FrameRate>(
        "frame_rate",
        [names](const json::Value& v, FrameRate& out, schema::DecodeCtx& c, const std::string& p) {
            if (v.isString())
                for (const auto& [rate, name] : names)
                    if (v.asString() == name) {
                        out = rate;
                        return true;
                    }
            c.error("timecode.rate",
                    "a timecode frame rate is one of 23.976, 24, 25, 29.97df, "
                    "29.97 or 30",
                    p, "use \"29.97df\" for drop-frame and \"29.97\" for non-drop, as a string");
            return false;
        },
        [](const FrameRate& r) { return json::Value(std::string(sync::rateName(r))); }, spec);
}

Schema<sync::TimecodeMapping> timecodeSchema() {
    const auto rates = frameRateSchema();
    auto spec = json::Value::object({{"type", "object"}, {"properties", json::Value::object()}});
    spec["properties"]["rate"] = rates.jsonSchema();
    spec["properties"]["start"] = json::Value::object();
    spec["properties"]["start"]["type"] = "string";
    spec["properties"]["start"]["description"] =
        "the timecode at project time 0, HH:MM:SS:FF (\";\" before the frames in drop-frame)";
    spec["additionalProperties"] = false;
    return Schema<sync::TimecodeMapping>(
        "timecode",
        [rates](const json::Value& v, sync::TimecodeMapping& out, schema::DecodeCtx& c,
                const std::string& p) {
            if (!v.isObject()) {
                c.error("schema.type", "timecode must be an object", p,
                        "e.g. {\"rate\": \"25\", \"start\": \"01:00:00:00\"}");
                return false;
            }
            sync::TimecodeMapping m{sync::FrameRate::Fps30, {}};
            for (const auto& entry : v.asObject()) {
                if (entry.key == "rate" || entry.key == "start") continue;
                const auto at = json::pointerJoin(p, entry.key);
                if (c.options.unknownMembers == schema::UnknownMembers::Ignore) {
                    if (c.warnings)
                        c.warnings->push_back(
                            {"schema.unknown_member", "ignored unknown member", at});
                    continue;
                }
                c.error("schema.unknown_member", "unknown member \"" + entry.key + "\"", at,
                        "valid members: rate, start");
                return false;
            }
            if (const auto* r = v.find("rate"))
                if (!rates.decodeInto(*r, m.rate, c, json::pointerJoin(p, "rate"))) return false;
            if (const auto* s = v.find("start")) {
                if (!s->isString()) {
                    c.error("schema.type", "start must be a timecode string",
                            json::pointerJoin(p, "start"), "e.g. \"01:00:00:00\"");
                    return false;
                }
                auto label = sync::parse(s->asString(), m.rate);
                if (!label) {
                    c.error("timecode.start", label.error().message, json::pointerJoin(p, "start"),
                            label.error().hint);
                    return false;
                }
                m.start = *label;
            }
            out = m;
            return true;
        },
        [rates](const sync::TimecodeMapping& m) {
            json::Value o = json::Value::object();
            const sync::TimecodeMapping d{sync::FrameRate::Fps30, {}};
            if (m.rate != d.rate) o["rate"] = rates.encode(m.rate);
            if (!(m.start == d.start)) o["start"] = sync::format(m.start, m.rate);
            return o;
        },
        spec);
}
Schema<TrackTimebase> trackTimebaseSchema() {
    return schema::enumeration<TrackTimebase>({{TrackTimebase::Project, "project"},
                                               {TrackTimebase::Time, "time"},
                                               {TrackTimebase::Beats, "beats"},
                                               {TrackTimebase::BeatsPosition, "beats_position"}});
}
Schema<ChainMidi> chainMidiSchema() {
    return schema::enumeration<ChainMidi>(
        {{ChainMidi::Bus, "bus"}, {ChainMidi::Instrument, "instrument"}});
}
Schema<ItemTimebase> itemTimebaseSchema() {
    return schema::enumeration<ItemTimebase>({{ItemTimebase::Track, "track"},
                                              {ItemTimebase::Time, "time"},
                                              {ItemTimebase::Beats, "beats"},
                                              {ItemTimebase::BeatsPosition, "beats_position"}});
}

Schema<LaunchQuantize> launchQuantizeSchema() {
    return schema::enumeration<LaunchQuantize>({{LaunchQuantize::Bar, "bar"},
                                                {LaunchQuantize::Beat, "beat"},
                                                {LaunchQuantize::Half, "1/2"},
                                                {LaunchQuantize::Quarter, "1/4"},
                                                {LaunchQuantize::Eighth, "1/8"},
                                                {LaunchQuantize::Sixteenth, "1/16"},
                                                {LaunchQuantize::ThirtySecond, "1/32"},
                                                {LaunchQuantize::None, "none"}});
}

Schema<ConsoleAlgorithm> consoleAlgorithmSchema() {
    return schema::enumeration<ConsoleAlgorithm>({{ConsoleAlgorithm::None, "none"},
                                                  {ConsoleAlgorithm::Console9, "console9"},
                                                  {ConsoleAlgorithm::Original, "original"},
                                                  {ConsoleAlgorithm::SinAsin, "sin_asin"},
                                                  {ConsoleAlgorithm::Console6, "console6"},
                                                  {ConsoleAlgorithm::Console7, "console7"},
                                                  {ConsoleAlgorithm::BShifty, "bshifty"},
                                                  {ConsoleAlgorithm::ConsoleZero, "console_zero"}});
}

Schema<Id> idSchema() {
    auto ex = json::Value::object({{"type", "string"}, {"pattern", "^[a-z]{2}_[0-9]+$"}});
    return Schema<Id>(
        "id",
        [](const json::Value& v, Id& out, schema::DecodeCtx& c, const std::string& p) {
            if (!v.isString()) {
                c.error("schema.type", "expected an id string", p, "e.g. \"tr_1\"");
                return false;
            }
            auto id = Id::parse(v.asString());
            if (!id) {
                c.error("schema.id", "\"" + v.asString() + "\" is not an object id", p,
                        "ids look like tr_1, it_4, fx_2");
                return false;
            }
            out = *id;
            return true;
        },
        [](const Id& id) { return json::Value(id.str()); }, ex);
}

// --- per-type schemas -------------------------------------------------------------

template <>
const Schema<Playrate>& schemaOf<Playrate>() {
    static const Schema<Playrate> s = [] {
        ObjectBuilder<Playrate> b = schema::object<Playrate>("playrate");
        b.field("rate", &Playrate::rate, num().range(kMinPlayrate, kMaxPlayrate));
        dflt(b, 1.0);
        b.field("preserve_pitch", &Playrate::preservePitch, boolean());
        dflt(b, false);
        return b.build();
    }();
    return s;
}

// The pre-2.24 `console9` bool (ADR-0106 §1). Read: when neither
// console_encode nor console_decode is present, true is console9 both ways and
// false none both ways; otherwise it is ignored. Written: false only when both
// stages are none, so an older reader keeps linear summing (true, its default,
// is omitted).
constexpr std::string_view kLegacyConsole9 = "console9";
static Schema<Project> legacyConsole9(Schema<Project> base) {
    json::Value ex = base.jsonSchema();
    json::Value legacy = boolean().jsonSchema();
    legacy["description"] =
        "Legacy (before 2.24): true is console9 both ways, false none both ways; ignored when "
        "console_encode or console_decode is present";
    legacy["default"] = true;
    ex["properties"][std::string(kLegacyConsole9)] = std::move(legacy);
    auto shared = std::make_shared<const Schema<Project>>(std::move(base));
    const auto title = shared->title();
    return Schema<Project>(
        title,
        [shared](const json::Value& v, Project& out, schema::DecodeCtx& c, const std::string& p) {
            const json::Value* on = v.isObject() ? v.find(kLegacyConsole9) : nullptr;
            if (!on) return shared->decodeInto(v, out, c, p);
            if (!on->isBool()) {
                c.error("schema.type", "expected a boolean", json::pointerJoin(p, kLegacyConsole9),
                        "use console_encode and console_decode, e.g. \"console_encode\": "
                        "\"console9\"");
                return false;
            }
            json::Value rest = v;
            rest.asObject().erase(std::string(kLegacyConsole9));
            if (!shared->decodeInto(rest, out, c, p)) return false;
            if (!v.find("console_encode") && !v.find("console_decode"))
                out.setConsole9(on->asBool());
            return true;
        },
        [shared](const Project& x) {
            json::Value out = shared->encode(x);
            if (x.consoleEncode == ConsoleAlgorithm::None &&
                x.consoleDecode == ConsoleAlgorithm::None)
                out[std::string(kLegacyConsole9)] = false;
            return out;
        },
        std::move(ex));
}

template <>
const Schema<Project>& schemaOf<Project>() {
    static const Schema<Project> s = [] {
        const Project d;
        ObjectBuilder<Project> b = schema::object<Project>("project");
        b.field("name", &Project::name, str());
        dflt(b, d.name);
        b.field("title", &Project::title, str());
        dflt(b, d.title);
        b.field("author", &Project::author, str());
        dflt(b, d.author);
        b.field("notes", &Project::notes, str());
        dflt(b, d.notes);
        b.field("sample_rate", &Project::sampleRate, num().range(8000, 384000));
        dflt(b, d.sampleRate);
        b.field("ppq", &Project::ppq, intS().range(1, 32767));
        dflt(b, d.ppq);
        b.field("timebase", &Project::timebase, timebaseS());
        dflt(b, d.timebase);
        b.field("media_dir", &Project::mediaDir, str());
        dflt(b, d.mediaDir);
        b.field("console_encode", &Project::consoleEncode,
                consoleAlgorithmSchema().doc(
                    "Every strip's console encode (ADR-0106); none is linear summing"));
        dflt(b, d.consoleEncode);
        b.field("console_decode", &Project::consoleDecode,
                consoleAlgorithmSchema().doc(
                    "Every buss's and master's console decode (ADR-0106); none is linear"));
        dflt(b, d.consoleDecode);
        b.field("pan_law", &Project::panLaw, panLawSchema());
        dflt(b, d.panLaw);
        b.field("playrate", &Project::playrate, schemaOf<Playrate>());
        dflt(b, d.playrate);
        b.field("timecode", &Project::timecode, timecodeSchema());
        dflt(b, d.timecode);
        b.field("masters", &Project::masters, ids());
        dflt(b, d.masters);
        b.field("seed", &Project::seed);
        dflt(b, d.seed);
        b.field("history_budget_bytes", &Project::historyBudgetBytes,
                schema::integerOf<std::uint64_t>().min(1));
        dflt(b, d.historyBudgetBytes);
        b.field("render", &Project::render, renderSettings());
        dflt(b, d.render);
        b.field("launch_quantize", &Project::launchQuantize, launchQuantizeSchema());
        dflt(b, d.launchQuantize);
        return legacyConsole9(b.build());
    }();
    return s;
}

template <>
const Schema<TempoPointObj>& schemaOf<TempoPointObj>() {
    static const Schema<TempoPointObj> s = [] {
        ObjectBuilder<TempoPointObj> b = schema::object<TempoPointObj>("tempo_point");
        b.field("beat", &TempoPointObj::beat, num().min(0));
        b.field("bpm", &TempoPointObj::bpm, num().range(1, 1000));
        b.field("ramp", &TempoPointObj::ramp, boolean());
        dflt(b, false);
        return b.build();
    }();
    return s;
}

template <>
const Schema<MeterObj>& schemaOf<MeterObj>() {
    static const Schema<MeterObj> s = [] {
        ObjectBuilder<MeterObj> b = schema::object<MeterObj>("meter_change");
        b.field("bar", &MeterObj::bar, intS().min(1));
        b.field("numerator", &MeterObj::numerator, intS().range(1, 64));
        b.field("denominator", &MeterObj::denominator, intS().range(1, 64));
        return b.build();
    }();
    return s;
}

Schema<TrackFreeze> trackFreezeSchema() {
    return schema::object<TrackFreeze>("track_freeze")
        .field("source", &TrackFreeze::source, idSchema())
        .field("content_frames", &TrackFreeze::contentFrames, schema::integer().range(1, 1LL << 28))
        .field("tail_frames", &TrackFreeze::tailFrames, schema::integer().range(0, 1LL << 28))
        .field("latency_frames", &TrackFreeze::latencyFrames, schema::integer().range(0, 1LL << 28))
        .field("dependency_hash", &TrackFreeze::dependencyHash,
               str().pattern("^sha256:[0-9a-f]{64}$", "a SHA-256 dependency hash"))
        .build();
}

template <>
const Schema<Vca>& schemaOf<Vca>() {
    static const auto s = [] {
        auto b = schema::object<Vca>("vca");
        b.field("volume_db", &Vca::volumeDb, num().range(kSilenceDb, 12));
        dflt(b, 0.0);
        b.field("mute", &Vca::mute, boolean());
        dflt(b, false);
        b.field("solo", &Vca::solo, boolean());
        dflt(b, false);
        b.field("followers", &Vca::followers, ids());
        dflt(b, std::vector<Id>{});
        b.field("learn", &Vca::learn, schema::arrayOf(controlLearnSchema()));
        dflt(b, std::vector<ControlLearn>{});
        return b.build();
    }();
    return s;
}
template <>
const Schema<TrackGroup>& schemaOf<TrackGroup>() {
    static const auto s = [] {
        const TrackGroup d;
        auto b = schema::object<TrackGroup>("track_group");
        b.field("name", &TrackGroup::name, str());
        dflt(b, d.name);
        b.field("color", &TrackGroup::color, str());
        dflt(b, d.color);
        b.field("active", &TrackGroup::active, boolean());
        dflt(b, d.active);
        b.field("members", &TrackGroup::members, ids());
        dflt(b, d.members);
        b.field(
            "links", &TrackGroup::links,
            schema::arrayOf(str().pattern("^(volume|pan|mute|solo|armed|monitor|selection|edit)$",
                                          "a track group link")));
        dflt(b, d.links);
        b.field("vca", &TrackGroup::vca, schemaOf<Vca>());
        return b.build();
    }();
    return s;
}

template <>
const Schema<Track>& schemaOf<Track>() {
    static const Schema<Track> s = [] {
        const Track d;
        auto parentSend = schema::object<ParentSend>("parent_send")
                              .field("enabled", &ParentSend::enabled, boolean())
                              .build();
        auto record =
            schema::object<RecordSettings>("record")
                .field("armed", &RecordSettings::armed, boolean())
                .field("input", &RecordSettings::input, idSchema())
                .field("midi_input", &RecordSettings::midiInput, idSchema())
                .field("monitor", &RecordSettings::monitor, schemaOf<Monitor>())
                .field("mode", &RecordSettings::mode,
                       schema::enumeration<RecordMode>({{RecordMode::Input, "input"},
                                                        {RecordMode::Output, "output"},
                                                        {RecordMode::MidiOverdub, "midi_overdub"},
                                                        {RecordMode::MidiReplace, "midi_replace"}}))
                .build();
        ObjectBuilder<Track> b = schema::object<Track>("track");
        b.field("type", &Track::type, stripTypeSchema());
        dflt(b, d.type);
        b.field("name", &Track::name, str());
        dflt(b, d.name);
        b.field("color", &Track::color, str());
        dflt(b, d.color);
        b.field("notes", &Track::notes, str());
        dflt(b, d.notes);
        b.field("parent", &Track::parent, idSchema());
        b.field("children", &Track::children, ids());
        dflt(b, d.children);
        b.field("channels", &Track::channels, intS().range(1, kMaxTrackChannels));
        dflt(b, d.channels);
        b.field("volume_db", &Track::volumeDb, num().range(kSilenceDb, 12));
        dflt(b, d.volumeDb);
        b.field("pan", &Track::pan, num().range(-100, 100));
        dflt(b, d.pan);
        b.field("pan_mode", &Track::panMode, panModeSchema());
        dflt(b, d.panMode);
        b.field("width", &Track::width, num().range(-100, 100));
        dflt(b, d.width);
        b.field("pan_left", &Track::panLeft, num().range(-100, 100));
        dflt(b, d.panLeft);
        b.field("pan_right", &Track::panRight, num().range(-100, 100));
        dflt(b, d.panRight);
        b.field("pan_law", &Track::panLaw, panLawSchema());
        b.field("mute", &Track::mute, boolean());
        dflt(b, d.mute);
        b.field("phase_invert", &Track::phaseInvert, boolean());
        dflt(b, d.phaseInvert);
        b.field("mono", &Track::mono, boolean());
        dflt(b, d.mono);
        b.field("solo", &Track::solo,
                schema::enumeration<Solo>({{Solo::Off, "off"},
                                           {Solo::On, "on"},
                                           {Solo::InPlace, "in_place"},
                                           {Solo::Defeat, "defeat"}}));
        dflt(b, d.solo);
        b.field("parent_send", &Track::parentSend, parentSend);
        dflt(b, d.parentSend);
        b.field("hw_output", &Track::hwOutput, schema::arrayOf(intS().range(1, kMaxDeviceOutputs)));
        b.field("lane_mute", &Track::laneMute, boolean());
        dflt(b, d.laneMute);
        b.field("record", &Track::record, record);
        dflt(b, d.record);
        b.field("timebase", &Track::timebase, trackTimebaseSchema());
        dflt(b, d.timebase);
        b.field("chain", &Track::chain, ids());
        dflt(b, d.chain);
        b.field("chain_midi", &Track::chainMidi, chainMidiSchema());
        dflt(b, d.chainMidi);
        b.field("input_chain", &Track::inputChain, ids());
        dflt(b, d.inputChain);
        b.field("locked", &Track::locked, boolean());
        dflt(b, d.locked);
        b.field("hidden_tcp", &Track::hiddenTcp, boolean());
        dflt(b, d.hiddenTcp);
        b.field("hidden_mixer", &Track::hiddenMixer, boolean());
        dflt(b, d.hiddenMixer);
        b.field("freeze", &Track::freeze, trackFreezeSchema());
        b.field("folder_compact", &Track::folderCompact, intS().range(0, 2));
        dflt(b, d.folderCompact);
        b.field("learn", &Track::learn, schema::arrayOf(controlLearnSchema()));
        dflt(b, d.learn);
        return b.build();
    }();
    return s;
}

namespace {
Schema<Fade> fadeSchema() {
    return schema::object<Fade>("fade")
        .field("length", &Fade::length, num().min(0))
        .field("shape", &Fade::shape, schemaOf<FadeShape>())
        .defaultValue(FadeShape::Linear)
        .omitIfDefault()
        .field("curve", &Fade::curve, num().range(-100, 100))
        .defaultValue(0.0)
        .omitIfDefault()
        .build();
}
}  // namespace

template <>
const Schema<Item>& schemaOf<Item>() {
    static const Schema<Item> s = [] {
        const Item d;
        ObjectBuilder<Item> b = schema::object<Item>("item");
        b.field("track", &Item::track, idSchema());
        b.field("lane", &Item::lane, idSchema());
        b.field("position", &Item::position, num());
        b.field("length", &Item::length, num().min(0));
        b.field("timebase", &Item::timebase, itemTimebaseSchema());
        dflt(b, d.timebase);
        b.field("loop", &Item::loop, boolean());
        dflt(b, d.loop);
        b.field("mute", &Item::mute, boolean());
        dflt(b, d.mute);
        b.field("locked", &Item::locked, boolean());
        dflt(b, d.locked);
        b.field("gain_db", &Item::gainDb, num().range(kSilenceDb, 24));
        dflt(b, d.gainDb);
        b.field("fade_in", &Item::fadeIn, fadeSchema());
        dflt(b, d.fadeIn);
        b.field("fade_out", &Item::fadeOut, fadeSchema());
        dflt(b, d.fadeOut);
        b.field("takes", &Item::takes, ids());
        dflt(b, d.takes);
        b.field("active_take", &Item::activeTake, idSchema());
        b.field("snap_offset", &Item::snapOffset, num());
        dflt(b, d.snapOffset);
        b.field("group", &Item::group, idSchema());
        b.field("color", &Item::color, str());
        dflt(b, d.color);
        b.field("notes", &Item::notes, str());
        dflt(b, d.notes);
        return b.build();
    }();
    return s;
}

template <>
const Schema<ContextPoint>& schemaOf<ContextPoint>();

namespace {
// A `follow` member (a clip's, schema 2.20, or a take's, 2.21).
Schema<ClipFollow> followSchema(const char* resetCode, const char* what);
}  // namespace

template <>
const Schema<MusicRecipe>& schemaOf<MusicRecipe>() {
    static const Schema<MusicRecipe> s = [] {
        const MusicControl c;
        const MusicRecipe d;
        ObjectBuilder<MusicControl> control = schema::object<MusicControl>("music_control");
        control.field("name", &MusicControl::name,
                      str().minLength(1).maxLength(detail::kMaxMusicControlName));
        control.field("initial", &MusicControl::initial, num()).defaultValue(c.initial);
        control.field("minimum", &MusicControl::minimum, num()).defaultValue(c.minimum);
        control.field("maximum", &MusicControl::maximum, num()).defaultValue(c.maximum);
        control.field("value", &MusicControl::value, num()).defaultValue(c.value);
        control.field("signal", &MusicControl::signal, boolean());
        dflt(control, c.signal);
        control.field("retained", &MusicControl::retained, boolean());
        dflt(control, c.retained);
        // A record of what was rendered: its values are written even at their defaults, so
        // it reads the same should a default change.
        ObjectBuilder<MusicRecipe> b = schema::object<MusicRecipe>("music_recipe");
        b.field("language", &MusicRecipe::language,
                str().minLength(1).maxLength(detail::kMaxMusicLanguage))
            .defaultValue(d.language);
        b.field("source", &MusicRecipe::source,
                str().minLength(1).maxLength(detail::kMaxMusicSource));
        b.field("seed", &MusicRecipe::seed, intS().range(0, 2147483647)).defaultValue(d.seed);
        b.field("length", &MusicRecipe::length, num().exclusiveMin(0).max(detail::kMaxMusicLength))
            .defaultValue(d.length);
        b.field("controls", &MusicRecipe::controls,
                schema::arrayOf(control.build()).maxItems(detail::kMaxMusicControls));
        dflt(b, d.controls);
        b.field("origin", &MusicRecipe::origin, num().range(0, 1e9));
        dflt(b, d.origin);
        b.field("tempo", &MusicRecipe::tempo,
                schema::arrayOf(schemaOf<TempoPointObj>()).maxItems(detail::kMaxMusicTempoPoints));
        dflt(b, d.tempo);
        b.field(
            "input", &MusicRecipe::input,
            schema::object<MusicInput>("music_input")
                .field("hash", &MusicInput::hash,
                       str().pattern("^sha256:[0-9a-f]{64}$", "sha256:<64 lower-case hex digits>"))
                .field("first_frame", &MusicInput::firstFrame,
                       schema::integer().range(0, detail::kMaxMusicFirstFrame))
                .field("frames", &MusicInput::frames, intS().range(1, detail::kMaxMusicInputFrames))
                .field("item", &MusicInput::item, idSchema())
                .build());
        // `item` has the ID schema so that a branch replay remaps it, but nothing resolves it.
        ObjectBuilder<MusicPart> part = schema::object<MusicPart>("music_part");
        part.field("item", &MusicPart::item, idSchema());
        part.field("sequence", &MusicPart::sequence, sequenceSchema());
        part.field("ignored_sysex", &MusicPart::ignoredSysex, intS().min(0));
        dflt(part, 0);
        part.field("ignored_turns", &MusicPart::ignoredTurns, intS().min(0));
        dflt(part, 0);
        b.field("part", &MusicRecipe::part, part.build());
        b.retired("profile");  // 2.28: the limits that accepted the score
        b.field("output_hash", &MusicRecipe::outputHash,
                str().pattern("^sha256:[0-9a-f]{64}$", "sha256:<64 lower-case hex digits>"));
        // The rest: lengths in bytes, NUL, unique names, each control's range and a part's
        // events.
        b.check([](const MusicRecipe& recipe, schema::CheckCtx& ctx) {
            detail::checkMusicRecipe(
                recipe, [&](std::string path, std::string message, std::string hint) {
                    schema::CheckCtx at{ctx.errors, ctx.path + path, ctx.maxErrors};
                    at.error("take.music", std::move(message), std::move(hint));
                });
        });
        return b.build();
    }();
    return s;
}

// A take's rack capture link (2.29, ADR-0156). Written in full, like a music recipe: it records
// what was rendered, so it reads the same should a default change.
template <>
const Schema<RackCapture>& schemaOf<RackCapture>() {
    static const Schema<RackCapture> s = [] {
        const auto hash = [] {
            return str().pattern("^sha256:[0-9a-f]{64}$", "sha256:<64 lower-case hex digits>");
        };
        auto print = schema::object<RackCaptureFingerprint>("rack_capture_fingerprint")
                         .field("rack", &RackCaptureFingerprint::rack, hash())
                         .field("automation", &RackCaptureFingerprint::automation, hash())
                         .field("timing", &RackCaptureFingerprint::timing, hash())
                         .field("inputs", &RackCaptureFingerprint::inputs, hash())
                         .build();
        ObjectBuilder<RackCapture> b = schema::object<RackCapture>("rack_capture");
        b.field("kind", &RackCapture::kind,
                str().pattern("^[a-z][a-z0-9_]{0,31}$", "a capture kind such as midi"));
        b.field("rack", &RackCapture::rack, idSchema());
        b.field("ports", &RackCapture::ports,
                schema::mapOf(str().pattern("^mo_[0-9]+\\.[a-z][a-z0-9_]*$", "an output port")));
        b.field("from_beat", &RackCapture::fromBeat, num().min(0));
        b.field("beats", &RackCapture::beats, num().range(0.25, 1024));
        b.field("quantize", &RackCapture::quantize, num().range(1.0 / 64, 4));
        b.field("notes", &RackCapture::notes, str().minLength(1).maxLength(1 << 20));
        b.field("output_hash", &RackCapture::outputHash, hash());
        b.field("fingerprint", &RackCapture::fingerprint, print);
        b.check([](const RackCapture& link, schema::CheckCtx& ctx) {
            if (link.rack.kind != Kind::Rack)
                ctx.error("take.rack_capture", "rack is not a rk_ id", "use the rack's id");
            if (link.ports.size() > 8)
                ctx.error("take.rack_capture", "more than 8 ports",
                          "keep the ports the capture reads");
            for (const auto& [role, port] : link.ports)
                if (role.empty() || role.size() > 32 ||
                    role.find_first_not_of("abcdefghijklmnopqrstuvwxyz_") != std::string::npos)
                    ctx.error("take.rack_capture", "port role \"" + role + "\" is not a name",
                              "use lower-case roles such as pitch and gate");
            if (link.kind == "midi" &&
                (!link.ports.contains("pitch") || !link.ports.contains("gate")))
                ctx.error("take.rack_capture", "a midi capture reads a pitch and a gate port",
                          "set ports.pitch and ports.gate");
            // An audio capture (rack-capture.md) records one port's samples, of any signal kind.
            if (link.kind == "audio" && (link.ports.size() != 1 || !link.ports.contains("audio")))
                ctx.error("take.rack_capture", "an audio capture reads one port, ports.audio",
                          "set ports.audio alone");
            if (link.kind == "audio" && link.quantize)
                ctx.error("take.rack_capture", "an audio capture is not quantized",
                          "leave quantize out");
        });
        return b.build();
    }();
    return s;
}

template <>
const Schema<Take>& schemaOf<Take>() {
    static const Schema<Take> s = [] {
        const Take d;
        auto stretch = schema::object<StretchMarker>("stretch_marker")
                           .field("source_pos", &StretchMarker::sourcePos, num())
                           .field("item_pos", &StretchMarker::itemPos, num())
                           .field("slope", &StretchMarker::slope, num())
                           .defaultValue(0.0)
                           .omitIfDefault()
                           .build();
        auto marker = schema::object<TakeMarker>("take_marker")
                          .field("pos", &TakeMarker::pos, num())
                          .field("name", &TakeMarker::name, str())
                          .defaultValue(std::string())
                          .omitIfDefault()
                          .field("color", &TakeMarker::color, str())
                          .defaultValue(std::string())
                          .omitIfDefault()
                          .build();
        ObjectBuilder<Take> b = schema::object<Take>("take");
        b.field("name", &Take::name, str());
        dflt(b, d.name);
        b.field("source", &Take::source, idSchema());
        b.field("start_offset", &Take::startOffset, num());
        dflt(b, d.startOffset);
        b.field("playrate", &Take::playrate, num().range(0.01, 100));
        dflt(b, d.playrate);
        b.field("preserve_pitch", &Take::preservePitch, boolean());
        dflt(b, d.preservePitch);
        b.field("pitch", &Take::pitch, num().range(-48, 48));
        dflt(b, d.pitch);
        b.field("pitch_mode", &Take::pitchMode, str());
        dflt(b, d.pitchMode);
        b.field("gain_db", &Take::gainDb, num().range(kSilenceDb, 24));
        dflt(b, d.gainDb);
        b.field("pan", &Take::pan, num().range(-100, 100));
        dflt(b, d.pan);
        b.field("phase_invert", &Take::phaseInvert, boolean());
        dflt(b, d.phaseInvert);
        b.field("channel_mode", &Take::channelMode, schemaOf<ChannelMode>());
        dflt(b, d.channelMode);
        b.field("stretch_markers", &Take::stretchMarkers,
                schema::arrayOf(stretch).maxItems(kMaxAudioMarkers));
        dflt(b, d.stretchMarkers);
        const auto hits = schema::object<Transients>("transients")
                              .field("algorithm", &Transients::algorithm, str())
                              .defaultValue(std::string("flux-v1"))
                              .field("source_hash", &Transients::sourceHash, str())
                              .field("sensitivity", &Transients::sensitivity, num().range(0, 1))
                              .defaultValue(0.5)
                              .field("positions", &Transients::positions,
                                     schema::arrayOf(num().min(0)).maxItems(kMaxAudioMarkers))
                              .build();
        b.field("transients", &Take::transients, hits);
        b.field("warp_peers", &Take::warpPeers, ids().maxItems(128));
        dflt(b, d.warpPeers);
        b.field("take_markers", &Take::takeMarkers, schema::arrayOf(marker));
        dflt(b, d.takeMarkers);
        b.field("chain", &Take::chain, ids());
        dflt(b, d.chain);
        // Context and follow (2.21, ADR-0098 amended). The values are read as written and
        // made fit after the open (fitTakeContext), so a point or a period against the rules
        // opens with a warning and never fails the file.
        b.field("context", &Take::context, schema::arrayOf(schemaOf<ContextPoint>()));
        dflt(b, d.context);
        b.field("context_period", &Take::contextPeriod, num());
        b.field("context_phase", &Take::contextPhase, num());
        dflt(b, d.contextPhase);
        b.field("follow", &Take::follow, followSchema("take.follow_reset", "take"));
        dflt(b, d.follow);
        b.field("music", &Take::music, schemaOf<MusicRecipe>());               // 2.25
        b.field("rack_capture", &Take::rackCapture, schemaOf<RackCapture>());  // 2.29
        return b.build();
    }();
    return s;
}

template <>
const Schema<MediaSource>& schemaOf<MediaSource>() {
    static const Schema<MediaSource> s = [] {
        ObjectBuilder<MediaSource> b = schema::object<MediaSource>("media");
        b.field("path", &MediaSource::path, str());
        b.field("hash", &MediaSource::hash, str());
        b.field("format", &MediaSource::format, str());
        b.field("sample_rate", &MediaSource::sampleRate, num().min(0));
        b.field("channels", &MediaSource::channels, intS().min(0));
        b.field("frames", &MediaSource::frames, schema::integer().min(0));
        return b.build();
    }();
    return s;
}

template <>
const Schema<MidiSource>& schemaOf<MidiSource>() {
    static const Schema<MidiSource> s = [] {
        ObjectBuilder<MidiSource> b = schema::object<MidiSource>("midi");
        b.field("sequence", &MidiSource::sequence, sequenceSchema());
        b.field("pooled", &MidiSource::pooled, boolean());
        dflt(b, false);
        b.field("music_base", &MidiSource::musicBase, sequenceSchema());  // 2.25
        return b.build();
    }();
    return s;
}

Schema<PinMap> pinMapSchema() {
    const PinMap d;
    auto b = schema::object<PinMap>("pin_map");
    auto pins = schema::arrayOf(intS().range(1, kMaxTrackChannels));
    b.field("in", &PinMap::in, pins);
    dflt(b, d.in);
    // Past the main pair, 0 leaves an auxiliary output unconnected (ADR-0021).
    b.field("out", &PinMap::out, schema::arrayOf(intS().range(0, kMaxTrackChannels)));
    dflt(b, d.out);
    b.field("key", &PinMap::key, pins);
    dflt(b, d.key);
    return b.build();
}

Schema<MidiControl> midiControlSchema() {
    const MidiControl d;
    auto b = schema::object<MidiControl>("midi_control");
    b.field("kind", &MidiControl::kind,
            schema::enumeration<ControlKind>({{ControlKind::Cc, "cc"},
                                              {ControlKind::Note, "note"},
                                              {ControlKind::PitchBend, "pitch_bend"},
                                              {ControlKind::Program, "program"}}));
    b.field("channel", &MidiControl::channel, intS().range(1, 16));
    b.field("number", &MidiControl::number, intS().range(0, 127));
    dflt(b, d.number);
    b.field("device", &MidiControl::device, str());
    dflt(b, d.device);
    return b.build();
}

Schema<ControlMode> controlModeSchema() {
    return schema::enumeration<ControlMode>({{ControlMode::Absolute, "absolute"},
                                             {ControlMode::Relative1, "relative1"},
                                             {ControlMode::Relative2, "relative2"},
                                             {ControlMode::Relative3, "relative3"},
                                             {ControlMode::Toggle, "toggle"}});
}

Schema<ParamLearn> paramLearnSchema() {
    const ParamLearn d;
    auto b = schema::object<ParamLearn>("param_learn");
    b.field("param", &ParamLearn::param, str());
    controlBindingFields(b);
    b.field("when_selected", &ParamLearn::whenSelected, boolean());
    dflt(b, d.whenSelected);
    b.field("when_focused", &ParamLearn::whenFocused, boolean());
    dflt(b, d.whenFocused);
    b.field("when_visible", &ParamLearn::whenVisible, boolean());
    dflt(b, d.whenVisible);
    return b.build();
}

Schema<ControlLearn> controlLearnSchema() {
    auto b = schema::object<ControlLearn>("control_learn");
    b.field("param", &ControlLearn::param, str());
    controlBindingFields(b);
    return b.build();
}

template <>
const Schema<FxInstance>& schemaOf<FxInstance>() {
    static const Schema<FxInstance> s = [] {
        const FxInstance d;
        auto fields = schema::object<PluginRef>("plugin_ref")
                          .field("format", &PluginRef::format, str())
                          .field("id", &PluginRef::id, str())
                          .field("name", &PluginRef::name, str())
                          .defaultValue(std::string())
                          .omitIfDefault()
                          .field("vendor", &PluginRef::vendor, str())
                          .defaultValue(std::string())
                          .omitIfDefault()
                          .field("version", &PluginRef::version, str())
                          .defaultValue(std::string())
                          .omitIfDefault()
                          .build();
        // Rack modules up to schema 2.29 saved every plug-in as a CLAP one.
        const Schema<PluginRef> plugin(
            "plugin_ref",
            [fields](const json::Value& v, PluginRef& out, schema::DecodeCtx& ctx,
                     const std::string& path) {
                if (!fields.decodeInto(v, out, ctx, path)) return false;
                if (out.id.starts_with("vst3:")) out.format = "vst3";
                return true;
            },
            [fields](const PluginRef& ref) { return fields.encode(ref); }, fields.jsonSchema());
        ObjectBuilder<FxInstance> b = schema::object<FxInstance>("fx");
        b.field("plugin", &FxInstance::plugin, plugin);
        b.field("pins", &FxInstance::pins, pinMapSchema());
        dflt(b, d.pins);
        b.field("label", &FxInstance::label, str());
        dflt(b, d.label);
        b.field("bypass", &FxInstance::bypass, boolean());
        dflt(b, d.bypass);
        b.field("offline", &FxInstance::offline, boolean());
        dflt(b, d.offline);
        b.field("wet", &FxInstance::wet, num().range(0, 100));
        dflt(b, d.wet);
        b.field("isolation", &FxInstance::isolation, schemaOf<Isolation>());
        dflt(b, d.isolation);
        b.field("oversampling", &FxInstance::oversampling, oversamplingSchema());
        dflt(b, d.oversampling);
        b.field("parallel", &FxInstance::parallel, boolean());
        dflt(b, d.parallel);
        b.field("pdc", &FxInstance::pdc,
                schema::enumeration<PdcMode>(
                    {{PdcMode::Compensate, "compensate"}, {PdcMode::Ignore, "ignore"}}));
        dflt(b, d.pdc);
        b.field("auto_bypass_on_silence", &FxInstance::autoBypassOnSilence, boolean());
        dflt(b, d.autoBypassOnSilence);
        b.field("midi_output", &FxInstance::midiOutput, schemaOf<MidiOutputMode>());
        dflt(b, d.midiOutput);
        b.field("patch", &FxInstance::patch, jsonObject());
        b.field("state", &FxInstance::state, str());
        b.field("params", &FxInstance::params, paramValuesSchema());
        dflt(b, d.params);
        b.field("learn", &FxInstance::learn, schema::arrayOf(paramLearnSchema()));
        dflt(b, d.learn);
        return b.build();
    }();
    return s;
}

template <>
const Schema<Route>& schemaOf<Route>() {
    static const Schema<Route> s = [] {
        const Route d;
        auto end =
            schema::object<RouteEnd>("route_end")
                .field("track", &RouteEnd::track, idSchema())
                .field("fx", &RouteEnd::fx, idSchema())
                .field("hw_channels", &RouteEnd::hwChannels, schema::arrayOf(intS().range(1, 1024)))
                .field("midi_device", &RouteEnd::midiDevice, str())
                .field("module", &RouteEnd::module, idSchema())
                .build();
        auto channels =
            schema::object<ChannelMap>("channel_map")
                .field("from", &ChannelMap::from,
                       schema::arrayOf(intS().range(1, kMaxTrackChannels)))
                .field("to", &ChannelMap::to, schema::arrayOf(intS().range(1, kMaxTrackChannels)))
                .build();
        auto midiR = schema::object<MidiRouting>("midi_routing")
                         .field("from_channel", &MidiRouting::fromChannel, intS().range(0, 16))
                         .field("to_channel", &MidiRouting::toChannel, intS().range(0, 16))
                         .build();
        ObjectBuilder<Route> b = schema::object<Route>("route");
        b.field("from", &Route::from, end);
        b.field("to", &Route::to, end);
        b.field("tap", &Route::tap, schemaOf<Tap>());
        dflt(b, d.tap);
        b.field("volume_db", &Route::volumeDb, num().range(kSilenceDb, 12));
        dflt(b, d.volumeDb);
        b.field("pan", &Route::pan, routePanSchema());
        dflt(b, d.pan);
        b.field("mute", &Route::mute, boolean());
        dflt(b, d.mute);
        b.field("phase_invert", &Route::phaseInvert, boolean());
        dflt(b, d.phaseInvert);
        b.field("mono", &Route::mono, boolean());
        dflt(b, d.mono);
        b.field("channels", &Route::channels, channels);
        dflt(b, d.channels);
        b.field("midi", &Route::midi, midiR);
        b.field("learn", &Route::learn, schema::arrayOf(controlLearnSchema()));
        dflt(b, d.learn);
        return b.build();
    }();
    return s;
}

namespace {
Schema<EnvPoint> envPointSchema() {
    return schema::object<EnvPoint>("env_point")
        .field("pos", &EnvPoint::pos, num())
        .field("value", &EnvPoint::value, num())
        .field("shape", &EnvPoint::shape, schemaOf<PointShape>())
        .defaultValue(PointShape::Linear)
        .omitIfDefault()
        .field("tension", &EnvPoint::tension, num().range(-1, 1))
        .defaultValue(0.0)
        .omitIfDefault()
        .build();
}
}  // namespace

template <>
const Schema<Envelope>& schemaOf<Envelope>() {
    static const Schema<Envelope> s = [] {
        const Envelope d;
        auto target = schema::object<EnvTarget>("env_target")
                          .field("object", &EnvTarget::object, idSchema())
                          .field("param", &EnvTarget::param, str().minLength(1))
                          .build();
        auto point = envPointSchema();
        ObjectBuilder<Envelope> b = schema::object<Envelope>("envelope");
        b.field("target", &Envelope::target, target);
        b.field("mode", &Envelope::mode, schemaOf<EnvMode>());
        dflt(b, d.mode);
        b.field("active", &Envelope::active, boolean());
        dflt(b, d.active);
        b.field("armed", &Envelope::armed, boolean());
        dflt(b, d.armed);
        b.field("visible", &Envelope::visible, boolean());
        dflt(b, d.visible);
        b.field("timebase", &Envelope::timebase, timebaseS());
        dflt(b, d.timebase);
        b.field("points", &Envelope::points, schema::arrayOf(point));
        dflt(b, d.points);
        return b.build();
    }();
    return s;
}

template <>
const Schema<AutomationItem>& schemaOf<AutomationItem>() {
    static const Schema<AutomationItem> s = [] {
        const AutomationItem d;
        ObjectBuilder<AutomationItem> b = schema::object<AutomationItem>("automation_item");
        b.field("envelope", &AutomationItem::envelope, idSchema());
        b.field("position", &AutomationItem::position, num().min(0));
        b.field("length", &AutomationItem::length, num().exclusiveMin(0));
        b.field("source_length", &AutomationItem::sourceLength, num().exclusiveMin(0));
        b.field("loop", &AutomationItem::loop, boolean());
        dflt(b, d.loop);
        b.field("pool", &AutomationItem::pool, intS().min(0));
        dflt(b, d.pool);
        b.field("points", &AutomationItem::points, schema::arrayOf(envPointSchema()));
        dflt(b, d.points);
        b.field("baseline", &AutomationItem::baseline, num());
        dflt(b, d.baseline);
        b.field("amplitude", &AutomationItem::amplitude, num());
        dflt(b, d.amplitude);
        b.field("name", &AutomationItem::name, str());
        dflt(b, d.name);
        b.field("music", &AutomationItem::music, schemaOf<MusicRecipe>());  // 2.25
        return b.build();
    }();
    return s;
}

Schema<CableEnd> cableEndSchema() {
    auto ex = json::Value::object({{"type", "string"}, {"pattern", std::string(kCableEndPattern)}});
    return Schema<CableEnd>(
        "cable end",
        [](const json::Value& v, CableEnd& out, schema::DecodeCtx& c, const std::string& p) {
            auto end = v.isString() ? CableEnd::parse(v.asString()) : std::nullopt;
            if (!end) {
                c.error("schema.cable_end", "expected \"<module>.<key>\"", p,
                        "e.g. \"mo_3.out\", \"mo_4.cutoff\" or \"fx_9.12\"");
                return false;
            }
            out = std::move(*end);
            return true;
        },
        [](const CableEnd& end) { return json::Value(end.str()); }, ex);
}

namespace {
// A module's knobs by key: numbers, choices' keys and toggles' bools.
Schema<json::Value> moduleParamsSchema() {
    auto spec = json::Value::object({{"type", "object"}});
    json::Value values = json::Value::object();
    values["type"] =
        json::Array{json::Value("number"), json::Value("string"), json::Value("boolean")};
    spec["additionalProperties"] = std::move(values);
    return {"module params",
            [](const json::Value& v, json::Value& out, schema::DecodeCtx& c, const std::string& p) {
                if (!v.isObject()) {
                    c.error("schema.type", "expected an object of parameter values", p);
                    return false;
                }
                for (const auto& m : v.asObject())
                    if (!(m.value.isNumber() && std::isfinite(m.value.asDouble())) &&
                        !m.value.isString() && !m.value.isBool()) {
                        c.error("schema.type", "a parameter is a number, a choice's key or a bool",
                                json::pointerJoin(p, m.key), "e.g. {\"cutoff\": 800}");
                        return false;
                    }
                out = v;
                return true;
            },
            [](const json::Value& v) { return v; }, spec};
}
}  // namespace

template <>
const Schema<Rack>& schemaOf<Rack>() {
    static const Schema<Rack> s = [] {
        const Rack d;
        ObjectBuilder<Rack> b = schema::object<Rack>("rack");
        b.field("track", &Rack::track, idSchema());
        b.field("name", &Rack::name, str());
        dflt(b, d.name);
        return b.build();
    }();
    return s;
}

template <>
const Schema<RackModule>& schemaOf<RackModule>() {
    static const Schema<RackModule> s = [] {
        const RackModule d;
        ObjectBuilder<RackModule> b = schema::object<RackModule>("module");
        b.field("rack", &RackModule::rack, idSchema());
        b.field("type", &RackModule::type, str());
        b.field("version", &RackModule::version, str());
        dflt(b, d.version);
        b.field("label", &RackModule::label, str());
        dflt(b, d.label);
        b.field("x", &RackModule::x, num().range(-kMaxRackCoordinate, kMaxRackCoordinate));
        dflt(b, d.x);
        b.field("y", &RackModule::y, num().range(-kMaxRackCoordinate, kMaxRackCoordinate));
        dflt(b, d.y);
        b.field("params", &RackModule::params, moduleParamsSchema());
        dflt(b, d.params);
        b.field("bypass", &RackModule::bypass, boolean());
        dflt(b, d.bypass);
        b.field("source", &RackModule::source, idSchema());
        b.field("source_off", &RackModule::sourceOff, boolean());
        dflt(b, d.sourceOff);
        b.field("source_sends", &RackModule::sourceSends, boolean());
        dflt(b, d.sourceSends);
        b.field("device", &RackModule::device, str());
        b.field("fx", &RackModule::fx, idSchema());
        b.field("learn", &RackModule::learn, schema::arrayOf(paramLearnSchema()));
        dflt(b, d.learn);
        return b.build();
    }();
    return s;
}

template <>
const Schema<Cable>& schemaOf<Cable>() {
    static const Schema<Cable> s = [] {
        const Cable d;
        ObjectBuilder<Cable> b = schema::object<Cable>("cable");
        b.field("from", &Cable::from, cableEndSchema());
        b.field("to", &Cable::to, cableEndSchema());
        b.field("amount", &Cable::amount, num());
        b.field("color", &Cable::color, str());
        dflt(b, d.color);
        return b.build();
    }();
    return s;
}

template <>
const Schema<Scene>& schemaOf<Scene>() {
    static const Schema<Scene> s = [] {
        const Scene d;
        ObjectBuilder<Scene> b = schema::object<Scene>("scene");
        b.field("name", &Scene::name, str());
        dflt(b, d.name);
        b.field("color", &Scene::color, str());
        dflt(b, d.color);
        b.field("order", &Scene::order, intS().min(0));
        return b.build();
    }();
    return s;
}

template <>
const Schema<ContextPoint>& schemaOf<ContextPoint>();

namespace {

// A `follow` (a clip's, schema 2.20; a take's, 2.21). A name this build does not know reads
// as none with a follow_reset warning, so a file from a later build opens (the open never
// fails for a context, ADR-0098).
Schema<ClipFollow> followSchema(const char* resetCode, const char* what) {
    return {std::string(what) + " follow",
            [resetCode](const json::Value& v, ClipFollow& out, schema::DecodeCtx& ctx,
                        const std::string& path) {
                if (!v.isString()) {
                    ctx.error("schema.type", "expected a string", path);
                    return false;
                }
                for (const auto& [value, name] : kFollowChoices)
                    if (name == v.asString()) {
                        out = value;
                        return true;
                    }
                out = ClipFollow::None;
                if (ctx.warnings)
                    ctx.warnings->push_back(
                        {resetCode,
                         "follow \"" + v.asString() + "\" is not none, key or chords: read as none",
                         path});
                return true;
            },
            [](ClipFollow v) {
                for (const auto& [value, name] : kFollowChoices)
                    if (value == v) return json::Value(std::string(name));
                return json::Value("none");
            },
            schemaOf<ClipFollow>().jsonSchema()};
}

}  // namespace

template <>
const Schema<Clip>& schemaOf<Clip>() {
    static const Schema<Clip> s = [] {
        const Clip d;
        auto loop = schema::object<ClipLoop>("clip_loop")
                        .field("on", &ClipLoop::on, boolean())
                        .field("start", &ClipLoop::start, num())
                        .defaultValue(0.0)
                        .omitIfDefault()
                        .field("length", &ClipLoop::length, num())
                        .defaultValue(0.0)
                        .omitIfDefault()
                        .build();
        ObjectBuilder<Clip> b = schema::object<Clip>("clip");
        b.field("track", &Clip::track, idSchema());
        b.field("scene", &Clip::scene, idSchema());
        b.field(
            "kind", &Clip::kind,
            schema::enumeration<ClipKind>({{ClipKind::Midi, "midi"}, {ClipKind::Audio, "audio"}}));
        b.field("takes", &Clip::takes, ids());
        dflt(b, d.takes);
        b.field("active_take", &Clip::activeTake, idSchema());
        b.field("length", &Clip::length, num());
        b.field("loop", &Clip::loop, loop);
        dflt(b, d.loop);
        b.field("mode", &Clip::mode, schemaOf<ClipMode>());
        dflt(b, d.mode);
        b.field("quantize", &Clip::quantize, launchQuantizeSchema());
        b.field("name", &Clip::name, str());
        dflt(b, d.name);
        b.field("color", &Clip::color, str());
        dflt(b, d.color);
        b.field("mute", &Clip::mute, boolean());
        dflt(b, d.mute);
        b.field("gain_db", &Clip::gainDb, num().range(kSilenceDb, 24));
        dflt(b, d.gainDb);
        b.field("fade_in", &Clip::fadeIn, fadeSchema());
        dflt(b, d.fadeIn);
        b.field("fade_out", &Clip::fadeOut, fadeSchema());
        dflt(b, d.fadeOut);
        b.field("context", &Clip::context, schema::arrayOf(schemaOf<ContextPoint>()));
        dflt(b, d.context);
        b.field("follow", &Clip::follow, followSchema("clip.follow_reset", "clip"));
        dflt(b, d.follow);
        return b.build();
    }();
    return s;
}

template <>
const Schema<Modulation>& schemaOf<Modulation>() {
    static const Schema<Modulation> s = [] {
        const Modulation d;
        auto source = schema::object<ModSource>("mod_source")
                          .field("module", &ModSource::module, idSchema())
                          .field("input", &ModSource::input, str().minLength(1))
                          .build();
        auto target = schema::object<EnvTarget>("env_target")
                          .field("object", &EnvTarget::object, idSchema())
                          .field("param", &EnvTarget::param, str().minLength(1))
                          .build();
        ObjectBuilder<Modulation> b = schema::object<Modulation>("modulation");
        b.field("source", &Modulation::source, source);
        b.field("target", &Modulation::target, target);
        b.field("depth", &Modulation::depth, num());
        b.field("enabled", &Modulation::enabled, boolean());
        dflt(b, d.enabled);
        b.field("lane", &Modulation::lane, boolean());
        dflt(b, d.lane);
        return b.build();
    }();
    return s;
}

template <>
const Schema<Marker>& schemaOf<Marker>() {
    static const Schema<Marker> s = [] {
        const Marker d;
        ObjectBuilder<Marker> b = schema::object<Marker>("marker");
        b.field("pos", &Marker::pos, num());
        b.field("timebase", &Marker::timebase, timebaseS());
        dflt(b, d.timebase);
        b.field("name", &Marker::name, str());
        dflt(b, d.name);
        b.field("color", &Marker::color, str());
        dflt(b, d.color);
        return b.build();
    }();
    return s;
}

template <>
const Schema<Region>& schemaOf<Region>() {
    static const Schema<Region> s = [] {
        const Region d;
        ObjectBuilder<Region> b = schema::object<Region>("region");
        b.field("start", &Region::start, num());
        b.field("end", &Region::end, num());
        b.field("timebase", &Region::timebase, timebaseS());
        dflt(b, d.timebase);
        b.field("name", &Region::name, str());
        dflt(b, d.name);
        b.field("color", &Region::color, str());
        dflt(b, d.color);
        b.field("section", &Region::section, boolean());
        dflt(b, d.section);
        return b.build();
    }();
    return s;
}

template <>
const Schema<ContextPoint>& schemaOf<ContextPoint>() {
    static const Schema<ContextPoint> s = [] {
        const ContextPoint d;
        ObjectBuilder<ContextPoint> b = schema::object<ContextPoint>("context_point");
        b.field("beat", &ContextPoint::beat, num());
        b.field("type", &ContextPoint::type,
                schema::enumeration<ContextType>(
                    {{ContextType::Key, "key"}, {ContextType::Chord, "chord"}}));
        b.field("tonic", &ContextPoint::tonic, str());
        dflt(b, d.tonic);
        b.field("scale", &ContextPoint::scale, str());
        dflt(b, d.scale);
        b.field("symbol", &ContextPoint::symbol, str());
        dflt(b, d.symbol);
        return b.build();
    }();
    return s;
}

}  // namespace supple::model
