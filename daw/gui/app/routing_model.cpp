// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "routing_model.h"

#include <algorithm>

namespace supple::gui {

bool MatrixModel::hasStereoSignals() const {
    return std::any_of(sources.begin(), sources.end(),
                       [](const auto& s) { return s.width == 2; }) ||
           std::any_of(destinations.begin(), destinations.end(),
                       [](const auto& d) { return d.width == 2; });
}

void MatrixModel::index() {
    sourceIndex.clear();
    destinationIndex.clear();
    for (std::size_t row = 0; row < sources.size(); ++row)
        sourceIndex[{sources[row].id, sources[row].pair}] = row;
    for (std::size_t col = 0; col < destinations.size(); ++col)
        destinationIndex[destinations[col].id] = col;
    cycleIndex.clear();
    sendIndex.clear();
    for (std::size_t i = 0; i < cyclePairs.size(); ++i) cycleIndex[cyclePairs[i]] = cyclePaths[i];
    for (std::size_t i = 0; i < sends.size(); ++i)
        sendIndex[{sends[i].from, sends[i].to}].push_back(i);
}

int MatrixModel::sourcePair(const Send& x) {
    if (x.mapFrom.empty()) return 1;
    const int first = *std::min_element(x.mapFrom.begin(), x.mapFrom.end());
    return first <= 2 ? 1 : first % 2 == 1 ? first : first - 1;
}

std::string MatrixModel::pairText(int pair, int width) {
    return width < 2 ? std::to_string(pair) : std::to_string(pair) + "/" + std::to_string(pair + 1);
}

std::string MatrixModel::blocked(std::size_t row, std::size_t col) const {
    const Source& s = sources[row];
    const Destination& d = destinations[col];
    if (hardwareAudio) {
        if (!((s.type == "audio_input" && d.kind == "track" && d.type == "channel") ||
              (s.type == "master" && d.kind == "audio_output")))
            return "assign hardware inputs to channels; only masters play to hardware outputs";
        if (const auto rule = cellRules.find({s.id, d.id}); rule != cellRules.end())
            return rule->second;
        return {};
    }
    if (s.type == "midi_input" && d.kind != "track")
        return "connect a hardware input through a channel";
    // A rack's Out sends only to busses and masters (ADR-0075).
    if (s.type == "rack_out" && (d.kind != "track" || d.type == "channel"))
        return s.rule.empty() ? "a rack's Out sends to busses and masters" : s.rule;
    if (s.pair != 1 && d.kind == "key")
        return "a key takes a track's main pair; the plug-in's pins can read others";
    if (s.type == "rack_out") {
        // a buss or master: open unless it feeds back (below)
    } else if (d.kind == "track") {
        if (s.id == d.id) return "a track cannot send to itself";
        if (!s.rule.empty()) return s.rule;
        if (!d.rule.empty()) return d.rule;
    } else if (d.kind == "key") {
        if (s.id == d.track) return "a track cannot key a plug-in in its own chain";
    } else if (!s.rule.empty()) {  // an In module: masters are terminal
        return s.rule;
    }
    if (const auto found = cycleIndex.find({s.id, d.id}); found != cycleIndex.end())
        return "it would feed back: " + found->second;
    return {};
}

std::vector<const MatrixModel::Send*> MatrixModel::sendsAt(std::size_t row, std::size_t col) const {
    std::vector<const Send*> out;
    if (const auto found = sendIndex.find({sources[row].id, destinations[col].id});
        found != sendIndex.end())
        for (auto index : found->second)
            if (sourcePair(sends[index]) == sources[row].pair) out.push_back(&sends[index]);
    return out;
}

}  // namespace supple::gui
