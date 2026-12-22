// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What the routing matrix shows: its rows, its columns and the sends between
// them, read from route.matrix (docs/specs/gui.md §4.6).
#pragma once

#include <cstddef>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace supple::gui {

struct MatrixModel {
    bool midi = false;
    bool hardwareAudio = false;
    struct Source {
        std::string id, name, type, parent;
        int depth = 0;
        bool parentSend = true;
        std::string rule;  // why it cannot feed strips (masters)
        // The channels the row sends (ADR-0021): 1 is the strip's main pair;
        // 3, 5... its auxiliary pairs (width 1: a last odd channel), whose
        // rows follow the strip's with the outputs' names.
        int pair = 1, width = 2;
        std::string signal;  // joined identity, independent of the L/R view
        int side = 0;        // 0: joined, 1: left, 2: right
        std::vector<int> deviceChannels;
        std::string strip;  // the strip's name, for an auxiliary row
        std::string track;  // a rack Out's home channel (ADR-0075)
    };
    struct Destination {
        // kind: track | key | module (a rack's In); track: a key's strip, an
        // In module's home channel.
        std::string id, name, kind, type, track;
        std::string signal;
        int side = 0, width = 2;
        std::vector<int> deviceChannels;
        bool clock = false;  // Phase 3 sets this in route.matrix
        std::string rule;    // why no strip can feed it (channels)
    };
    struct Send {
        std::string id, from, to, tap;
        double volumeDb = 0, pan = 0;
        bool mute = false, mono = false, phaseInvert = false;
        int midiFrom = 0, midiTo = 0;
        std::vector<int> mapFrom, mapTo;  // the channel map (empty: identity)
        std::string warning, audioDescription;
        bool matchesCell = true;
        bool allInputs = false;  // one wildcard input assignment expanded over rows
    };
    std::vector<Source> sources;
    std::vector<Destination> destinations;
    std::vector<Send> sends;
    std::vector<std::pair<std::string, std::string>> cyclePairs;  // (from, to)
    std::vector<std::string> cyclePaths;                          // by name: "Synth -> FX"
    std::map<std::pair<std::string, std::string>, std::string> cellRules;
    std::map<std::pair<std::string, int>, std::size_t> sourceIndex;
    std::map<std::string, std::size_t> destinationIndex;
    bool hasStereoSignals() const;
    void index();
    std::map<std::pair<std::string, std::string>, std::string> cycleIndex;
    std::map<std::pair<std::string, std::string>, std::vector<std::size_t>> sendIndex;
    // Why from -> to is refused (empty: allowed).
    std::string blocked(std::size_t row, std::size_t col) const;
    std::vector<const Send*> sendsAt(std::size_t row, std::size_t col) const;
    // The source pair a send leaves from: 1 (the main pair), 3, 5...
    static int sourcePair(const Send& x);
    static std::string pairText(int pair, int width);  // "3/4", "5"
};

}  // namespace supple::gui
