// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What the routing matrix shows: its rows, its columns and the sends between
// them, read from route.matrix (docs/specs/gui-arrange.md#routing-matrix).
#pragma once

#include <cstddef>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "supple/json/value.h"
#include "supple/model/session.h"

namespace supple::engine {
class Backend;
}

namespace supple::gui {

enum class RoutingMode { Audio, Midi, HardwareMidi, HardwareAudio };
// A mode's name in the saved window layout ("hardware_midi"), and in
// route.matrix, which knows all but the hardware audio view.
const char* routingModeName(RoutingMode mode);
std::optional<RoutingMode> routingModeOf(std::string_view name);

struct MatrixModel {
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
        const std::string& label() const { return name.empty() ? id : name; }
        bool splits() const { return width == 2; }  // into L and R
        bool joined() const { return splits() && side == 0; }
    };
    struct Destination {
        // kind: track | key | module (a rack's In); track: a key's strip, an
        // In module's home channel.
        std::string id, name, kind, type, track;
        std::string signal;
        int side = 0, width = 2;
        std::vector<int> deviceChannels;
        bool clock = false;  // a MIDI output that sends clock
        std::string rule;    // why no strip can feed it (channels)
        const std::string& label() const { return name.empty() ? id : name; }
        bool splits() const { return width == 2; }
        bool joined() const { return splits() && side == 0; }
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
        // The source pair it leaves from: 1 (the main pair), 3, 5...
        int sourcePair() const;
        bool ofRack() const { return from.starts_with("mo_"); }
    };
    struct Cycle {
        std::string from, to, path;  // the path by name: "Synth -> FX"
    };
    struct At {
        std::size_t row = 0, col = 0;
        bool operator==(const At&) const = default;
    };

    RoutingMode mode = RoutingMode::Audio;
    std::vector<Source> sources;
    std::vector<Destination> destinations;
    std::vector<Send> sends;
    std::vector<Cycle> cycles;
    // Why one cell of the hardware audio view is refused, by its ids.
    std::map<std::pair<std::string, std::string>, std::string> cellRules;

    bool midi() const { return mode == RoutingMode::Midi || mode == RoutingMode::HardwareMidi; }
    bool hardwareAudio() const { return mode == RoutingMode::HardwareAudio; }
    bool hasStereoSignals() const;
    // Finds every cell's sends and rule. Once, when all of the above is in.
    void index();
    std::optional<At> find(const std::string& source, int pair,
                           const std::string& destination) const;
    // Why from -> to is refused (empty: allowed).
    const std::string& blocked(std::size_t row, std::size_t col) const;
    std::vector<const Send*> sendsAt(std::size_t row, std::size_t col) const;
    // The cell of a strip and its folder: the implicit parent send.
    bool parentAt(std::size_t row, std::size_t col) const;
    static std::string pairText(int pair, int width);  // "3/4", "5"

  private:
    struct Cell {
        std::vector<std::size_t> sends;
        std::string blocked;
    };
    std::string ruleFor(const Source& s, const Destination& d) const;
    const Cell& cell(std::size_t row, std::size_t col) const;
    std::vector<Cell> cells_;  // row by row
    std::map<std::pair<std::string, int>, std::size_t> rows_;
    std::map<std::string, std::size_t> columns_;
};

// The three views of sends, from what route.matrix (in that mode) and
// route.list say.
MatrixModel readSends(RoutingMode mode, const json::Value& matrix, const json::Value& list);

// The audio device as the hardware view shows it.
struct AudioDeviceView {
    const engine::Backend* backend = nullptr;  // null: the engine is stopped
    int inputs = 0, outputs = 0;
    int ltc = 0;  // the output timecode plays on (0: none)
    bool operator==(const AudioDeviceView&) const = default;
};
// Device inputs to channels' record inputs and masters to device outputs: a
// view of tracks, not of routes. `matrix` is route.matrix's (audio), `device`
// engine.inputs'; `splits` names the signals shown as an L and an R.
MatrixModel readHardwareAudio(const model::Session& session, const json::Value& matrix,
                              const json::Value& device, const AudioDeviceView& view,
                              const std::set<std::string>& splits);
// The device channels `track` records from (empty: none).
std::vector<int> recordChannels(const model::Session& session, const model::Track& track);

}  // namespace supple::gui
