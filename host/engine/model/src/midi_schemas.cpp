// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "note_turns.h"
#include "schema_parts.h"
#include "supple/model/schemas.h"

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <map>
#include <set>

namespace supple::model {
namespace {
std::string hex2(unsigned v) {
    char b[3];
    std::snprintf(b, sizeof b, "%02X", v & 0xff);
    return b;
}
}  // namespace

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
}  // namespace supple::model
