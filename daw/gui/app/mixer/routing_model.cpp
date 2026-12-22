// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "mixer/routing_model.h"

#include <algorithm>
#include <cassert>

#include "supple/base/ascii.h"
#include "supple/json/get.h"

namespace supple::gui {
namespace {

constexpr std::pair<RoutingMode, const char*> kModes[] = {
    {RoutingMode::Audio, "audio"},
    {RoutingMode::Midi, "midi"},
    {RoutingMode::HardwareMidi, "hardware_midi"},
    {RoutingMode::HardwareAudio, "hardware_audio"}};

int number(const json::Value& v, const char* key, int fallback) {
    return static_cast<int>(json::integer(v, key, fallback));
}

std::string ruleIn(const json::Value& v) {
    const json::Value* rule = v.find("rule");
    return rule ? json::text(*rule, "message") : std::string();
}

std::vector<int> numbers(const json::Value& v, const char* key) {
    std::vector<int> out;
    for (const auto& n : json::items(v, key))
        if (n.isNumber()) out.push_back(static_cast<int>(n.asDouble()));
    return out;
}

// A row per strip, and one per auxiliary pair under it (ADR-0021).
void readSource(const json::Value& s, std::vector<MatrixModel::Source>& out) {
    MatrixModel::Source src;
    src.id = json::text(s, "id");
    src.name = json::text(s, "name");
    src.type = json::text(s, "type");
    src.parent = json::text(s, "parent");
    src.depth = number(s, "depth", 0);
    src.parentSend = json::flag(s, "parent_send", true);
    src.rule = ruleIn(s);
    if (src.type == "rack_out") src.track = json::text(s, "track");
    out.push_back(src);
    const int channels = number(s, "channels", 2);
    const json::Value* names = s.find("channel_names");
    for (int c = 3; c <= channels; c += 2) {
        MatrixModel::Source aux = src;
        aux.pair = c;
        aux.width = c + 1 <= channels ? 2 : 1;
        aux.strip = src.label();
        aux.name = MatrixModel::pairText(c, aux.width);
        if (const auto name = names ? json::text(*names, std::to_string(c)) : ""; !name.empty())
            aux.name += "  " + name;
        aux.depth = src.depth + 1;
        out.push_back(std::move(aux));
    }
}

MatrixModel::Destination readDestination(const json::Value& d) {
    MatrixModel::Destination dst;
    dst.id = json::text(d, "id");
    dst.name = json::text(d, "name");
    dst.kind = json::text(d, "kind");
    dst.type = json::text(d, "type");
    dst.track = json::text(d, "track");
    dst.clock = json::flag(d, "clock");
    dst.rule = ruleIn(d);
    return dst;
}

MatrixModel::Send readSend(const json::Value& r) {
    MatrixModel::Send x;
    x.id = json::text(r, "id");
    x.from = json::text(r, "from");
    x.to = json::text(r, "to");
    x.tap = json::text(r, "tap");
    x.volumeDb = json::number(r, "volume_db");
    x.pan = json::number(r, "pan");
    x.mute = json::flag(r, "mute");
    x.mono = json::flag(r, "mono");
    x.phaseInvert = json::flag(r, "phase_invert");
    if (const json::Value* midi = r.find("midi")) {
        x.midiFrom = number(*midi, "from_channel", 0);
        x.midiTo = number(*midi, "to_channel", 0);
    }
    if (const json::Value* map = r.find("channels")) {
        x.mapFrom = numbers(*map, "from");
        x.mapTo = numbers(*map, "to");
    }
    return x;
}

}  // namespace

const char* routingModeName(RoutingMode mode) {
    for (const auto& [m, name] : kModes)
        if (m == mode) return name;
    return "audio";
}

std::optional<RoutingMode> routingModeOf(std::string_view name) {
    for (const auto& [mode, text] : kModes)
        if (name == text) return mode;
    return std::nullopt;
}

int MatrixModel::Send::sourcePair() const {
    if (mapFrom.empty()) return 1;
    const int first = *std::ranges::min_element(mapFrom);
    return first <= 2 ? 1 : first % 2 == 1 ? first : first - 1;
}

std::string MatrixModel::pairText(int pair, int width) {
    return width < 2 ? std::to_string(pair) : std::to_string(pair) + "/" + std::to_string(pair + 1);
}

bool MatrixModel::hasStereoSignals() const {
    return std::ranges::any_of(sources, &Source::splits) ||
           std::ranges::any_of(destinations, &Destination::splits);
}

void MatrixModel::index() {
    rows_.clear();
    columns_.clear();
    for (std::size_t row = 0; row < sources.size(); ++row)
        rows_[{sources[row].id, sources[row].pair}] = row;
    for (std::size_t col = 0; col < destinations.size(); ++col)
        columns_[destinations[col].id] = col;
    cells_.assign(sources.size() * destinations.size(), {});
    for (std::size_t row = 0; row < sources.size(); ++row)
        for (std::size_t col = 0; col < destinations.size(); ++col)
            cells_[row * destinations.size() + col].blocked =
                ruleFor(sources[row], destinations[col]);
    for (std::size_t i = 0; i < sends.size(); ++i)
        if (const auto at = find(sends[i].from, sends[i].sourcePair(), sends[i].to))
            cells_[at->row * destinations.size() + at->col].sends.push_back(i);
    for (const Cycle& cycle : cycles)
        for (int pair = 1; const auto at = find(cycle.from, pair, cycle.to); pair += 2) {
            auto& blocked = cells_[at->row * destinations.size() + at->col].blocked;
            if (blocked.empty()) blocked = "it would feed back: " + cycle.path;
        }
}

std::optional<MatrixModel::At> MatrixModel::find(const std::string& source, int pair,
                                                 const std::string& destination) const {
    const auto row = rows_.find({source, pair});
    const auto col = columns_.find(destination);
    if (row == rows_.end() || col == columns_.end()) return std::nullopt;
    return At{row->second, col->second};
}

const MatrixModel::Cell& MatrixModel::cell(std::size_t row, std::size_t col) const {
    assert(row < sources.size() && col < destinations.size());
    return cells_[row * destinations.size() + col];
}

const std::string& MatrixModel::blocked(std::size_t row, std::size_t col) const {
    return cell(row, col).blocked;
}

std::vector<const MatrixModel::Send*> MatrixModel::sendsAt(std::size_t row, std::size_t col) const {
    std::vector<const Send*> out;
    for (std::size_t i : cell(row, col).sends) out.push_back(&sends[i]);
    return out;
}

bool MatrixModel::parentAt(std::size_t row, std::size_t col) const {
    return mode == RoutingMode::Audio && destinations[col].kind == "track" &&
           sources[row].pair == 1 && sources[row].parent == destinations[col].id;
}

std::string MatrixModel::ruleFor(const Source& s, const Destination& d) const {
    if (hardwareAudio()) {
        const bool input = s.type == "audio_input" && d.kind == "track" && d.type == "channel";
        const bool output = s.type == "master" && d.kind == "audio_output";
        if (!input && !output)
            return "assign hardware inputs to channels; only masters play to hardware outputs";
        const auto rule = cellRules.find({s.id, d.id});
        return rule == cellRules.end() ? std::string() : rule->second;
    }
    if (s.type == "midi_input" && d.kind != "track")
        return "connect a hardware input through a channel";
    if (s.type == "rack_out") {  // to busses and masters (ADR-0075)
        if (d.kind == "track" && d.type != "channel") return {};
        return s.rule.empty() ? "a rack's Out sends to busses and masters" : s.rule;
    }
    if (d.kind == "key") {
        if (s.pair != 1)
            return "a key takes a track's main pair; the plug-in's pins can read others";
        return s.id == d.track ? "a track cannot key a plug-in in its own chain" : "";
    }
    if (d.kind == "track" && s.id == d.id) return "a track cannot send to itself";
    if (!s.rule.empty()) return s.rule;
    return d.kind == "track" ? d.rule : std::string();
}

MatrixModel readSends(RoutingMode mode, const json::Value& matrix, const json::Value& list) {
    const bool hardware = mode == RoutingMode::HardwareMidi;
    MatrixModel m;
    m.mode = mode;
    for (const auto& s : json::items(matrix, "sources")) readSource(s, m.sources);
    for (const auto& d : json::items(matrix, "destinations"))
        m.destinations.push_back(readDestination(d));
    for (const auto& c : json::items(matrix, "cycles"))
        m.cycles.push_back({json::text(c, "from"), json::text(c, "to"), json::text(c, "names")});
    // A rack's Out appears only as a rack send, to a buss or master (ADR-0075);
    // as a channel's input it is not a send.
    auto takesRacks = [&](const std::string& id) {
        return std::ranges::any_of(m.destinations, [&](const auto& d) {
            return d.id == id && d.kind == "track" && d.type != "channel";
        });
    };
    for (const auto& r : json::items(list, "routes")) {
        MatrixModel::Send x = readSend(r);
        const json::Value* midi = r.find("midi");
        if (bool(midi && !midi->isNull()) != m.midi()) continue;
        if (hardware) {
            // route.matrix says which cells a route is at: an "all inputs"
            // assignment has one in every input's row.
            const json::Value* port = r.find("from_midi");
            x.allInputs =
                port && port->isString() && (port->asString().empty() || port->asString() == "*");
            for (const auto& at : json::items(matrix, "sends"))
                if (json::text(at, "id") == x.id) {
                    x.from = json::text(at, "from");
                    x.to = json::text(at, "to");
                    m.sends.push_back(x);
                }
            continue;
        }
        // A channel's hardware or MIDI input has no source strip.
        if (x.from.empty() || x.to.empty()) continue;
        if (!m.midi() && x.ofRack() && !takesRacks(x.to)) continue;
        if (const std::string key = json::text(r, "fx"); !key.empty()) x.to = key;
        m.sends.push_back(std::move(x));
    }
    m.index();
    return m;
}

}  // namespace supple::gui
