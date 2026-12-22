// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Hardware Audio is a view of record_input and masters' hw_output, not routes.
#include "routing_matrix.h"

#include <algorithm>
#include <array>
#include <map>
#include <unordered_map>
#include <unordered_set>

#include "supple/engine/realtime.h"
#include "supple/json/get.h"
#include "supple/ui/widgets.h"

namespace supple::gui {
namespace {
const cmd::Origin kOrigin{cmd::Origin::Type::Ui, "gui", {}};

json::Value channelsJson(const std::vector<int>& channels) {
    auto value = json::Value::array();
    for (int channel : channels) value.push_back(channel);
    return value;
}

std::string sideId(const std::string& signal, int side) {
    return signal + (side == 1 ? ":L" : side == 2 ? ":R" : "");
}

bool contains(const std::vector<int>& channels, int channel) {
    return std::ranges::find(channels, channel) != channels.end();
}

// A device's channels one way: how many there are to show, and their names.
struct Ports {
    static constexpr int kMax = 64;
    int count = 0, available = 0;
    std::array<std::string, kMax> names{};
    void read(const json::Array& rows) {
        for (const auto& row : rows) {
            const int channel = static_cast<int>(json::integer(row, "channel"));
            if (channel < 1 || channel > kMax) continue;
            names[static_cast<std::size_t>(channel - 1)] = json::text(row, "port");
            count = std::max(count, channel);
        }
    }
};

// The sides a signal shows as: itself, or its left and right.
std::vector<int> sidesOf(const std::string& signal, int width,
                         const std::set<std::string>& splits) {
    return width == 2 && splits.contains(signal) ? std::vector{1, 2} : std::vector{0};
}

// A row or column of device channels. Physical pairs are views over
// consecutively numbered channels.
struct Endpoint {
    std::string signal, name;
    int side = 0, width = 2;
    std::vector<int> channels;
};
std::vector<Endpoint> endpoints(const Ports& ports, bool output, const AudioDeviceView& view,
                                const std::set<std::string>& splits) {
    std::vector<Endpoint> out;
    const int count = std::min(ports.count, Ports::kMax);
    for (int first = 1; first <= count; first += 2) {
        const int width = first < count ? 2 : 1;
        const std::string signal = (output ? "audio_out:" : "audio_in:") + std::to_string(first);
        for (int side : sidesOf(signal, width, splits)) {
            Endpoint e{signal, output ? "Output " : "Input ", side, width, {}};
            if (side)
                e.channels = {first + side - 1};
            else if (width == 2)
                e.channels = {first, first + 1};
            else
                e.channels = {first};
            e.name +=
                MatrixModel::pairText(e.channels.front(), static_cast<int>(e.channels.size()));
            if (side) e.name += side == 1 ? " L" : " R";
            for (int c : e.channels)
                if (const auto& port = ports.names[static_cast<std::size_t>(c - 1)]; !port.empty())
                    e.name += " · " + port;
            if (!view.backend)
                e.name += " (engine stopped)";
            else if (e.channels.back() > ports.available)
                e.name += " (unavailable)";
            if (output && contains(e.channels, view.ltc)) e.name = "[LTC] " + e.name;
            out.push_back(std::move(e));
        }
    }
    return out;
}

// What a cell of the hardware view says of a track's assignment: `channels` is
// all of it, `side` the side of the track the cell is about (0: both), and
// `device` the device channels of its row or column.
struct Assignment {
    bool input = false;
    int side = 0;
    const std::vector<int>& channels;
    const std::vector<int>& device;

    // Whether the cell's side plays from or to `channel`; a mono assignment
    // reaches both sides.
    bool reaches(int channel) const {
        for (int lane = 1; lane <= 2 && !channels.empty(); ++lane)
            if ((!side || side == lane) && contains(device, channel) &&
                channels[std::min(static_cast<std::size_t>(lane - 1), channels.size() - 1)] ==
                    channel)
                return true;
        return false;
    }
    bool connected() const {
        return std::ranges::any_of(device, [this](int channel) { return reaches(channel); });
    }
    std::string rule() const {
        if (!side) return {};
        if (device.size() != 1)
            return input ? "split the device input pair to choose one channel"
                         : "split the hardware output pair to choose one channel";
        if (input && channels.empty())
            return "assign an input first; a side cannot leave an unassigned gap";
        if (!input && channels.size() != 2)
            return "assign a stereo output first; hw_output cannot silence just one side of a "
                   "master";
        return {};
    }
    std::string description() const {
        if (channels.size() == 1)
            return input ? "mono: input " + std::to_string(channels.front()) + " to both sides"
                         : "mono: (L+R)/2 to output " + std::to_string(channels.front());
        if (!input || channels.size() <= 2) return {};
        std::string out = std::to_string(channels.size()) + "-channel input ";
        for (std::size_t lane = 0; lane < channels.size(); ++lane)
            out += (lane ? ", " : "") + std::to_string(channels[lane]);
        return out;
    }
    // False when the assignment is another than the pair the cell stands for.
    bool matchesCell() const {
        const bool wide = input && channels.size() > 2;  // a multi-channel recording map
        return side || device.size() != 2 || wide || channels == device;
    }
};
}  // namespace

std::vector<int> recordChannels(const model::Session& session, const model::Track& track) {
    if (track.record.input)
        if (const auto* route = session.routes.find(*track.record.input);
            route && route->from.hwChannels)
            return *route->from.hwChannels;
    return {};
}

MatrixModel readHardwareAudio(const model::Session& session, const json::Value& matrix,
                              const json::Value& device, const AudioDeviceView& view,
                              const std::set<std::string>& splits) {
    MatrixModel next;
    next.mode = RoutingMode::HardwareAudio;
    const auto& strips = json::items(matrix, "sources");
    std::map<std::string, std::vector<int>> inputs, outputs;
    Ports in, out;
    in.available = view.inputs;
    out.available = view.outputs;
    out.count = view.ltc;
    for (const auto& strip : strips) {
        const auto id = model::Id::parse(json::text(strip, "id"));
        const auto* track = id ? session.tracks.find(*id) : nullptr;
        if (!track) continue;
        auto& recorded = inputs[id->str()] = recordChannels(session, *track);
        for (int c : recorded) in.count = std::max(in.count, c);
        if (track->type != model::StripType::Master) continue;
        auto& played = outputs[id->str()] = model::hardwareOutputs(*track, *id);
        for (int c : played) out.count = std::max(out.count, c);
    }
    in.read(json::items(device, "audio"));
    out.read(json::items(device, "outputs"));
    for (Endpoint& e : endpoints(in, false, view, splits)) {
        MatrixModel::Source s;
        s.id = sideId(e.signal, e.side);
        s.signal = std::move(e.signal);
        s.side = e.side;
        s.width = e.width;
        s.name = std::move(e.name);
        s.type = "audio_input";
        s.deviceChannels = std::move(e.channels);
        next.sources.push_back(std::move(s));
    }
    for (const auto& strip : strips) {
        const std::string signal = json::text(strip, "id"), type = json::text(strip, "type");
        const auto id = model::Id::parse(signal);
        const auto* track = id ? session.tracks.find(*id) : nullptr;
        if (!track || (type != "master" && type != "channel")) continue;
        const int width = std::min(2, track->channels);
        for (int side : sidesOf(signal, width, splits)) {
            const std::string name = json::text(strip, "name") + (side == 1   ? " L"
                                                                  : side == 2 ? " R"
                                                                              : "");
            if (type == "master") {
                MatrixModel::Source s;
                s.id = sideId(signal, side);
                s.signal = signal;
                s.side = side;
                s.width = width;
                s.name = name;
                s.type = type;
                s.depth = static_cast<int>(json::integer(strip, "depth"));
                next.sources.push_back(std::move(s));
            } else {
                MatrixModel::Destination d;
                d.id = sideId(signal, side);
                d.signal = signal;
                d.side = side;
                d.width = width;
                d.name = name;
                d.kind = "track";
                d.type = type;
                next.destinations.push_back(std::move(d));
            }
        }
    }
    for (Endpoint& e : endpoints(out, true, view, splits)) {
        MatrixModel::Destination d;
        d.id = sideId(e.signal, e.side);
        d.signal = std::move(e.signal);
        d.side = e.side;
        d.width = e.width;
        d.name = std::move(e.name);
        d.kind = "audio_output";
        d.deviceChannels = std::move(e.channels);
        next.destinations.push_back(std::move(d));
    }
    for (const auto& s : next.sources)
        for (const auto& d : next.destinations) {
            const bool input = s.type == "audio_input" && d.kind == "track";
            if (!input && (s.type != "master" || d.kind != "audio_output")) continue;
            const Assignment a{input, input ? d.side : s.side,
                               input ? inputs[d.signal] : outputs[s.signal],
                               input ? s.deviceChannels : d.deviceChannels};
            if (std::string rule = a.rule(); !rule.empty())
                next.cellRules[{s.id, d.id}] = std::move(rule);
            if (!a.connected()) continue;
            MatrixModel::Send send;
            send.id = (input ? "audio.input:" + d.signal : "audio.output:" + s.signal);
            send.from = s.id;
            send.to = d.id;
            send.mono = a.channels.size() == 1;
            send.audioDescription = a.description();
            send.matchesCell = a.matchesCell();
            if (!input && a.reaches(view.ltc))
                send.warning = "LTC replaces " +
                               model::trackLabel(session, *model::Id::parse(s.signal)) +
                               "'s audio on output " + std::to_string(view.ltc);
            next.sends.push_back(std::move(send));
        }
    next.index();
    return next;
}

json::Value RoutingMatrix::saveAudioSplits() const {
    auto value = json::Value::array();
    for (const auto& signal : audioSplits_) {
        if (signal.starts_with("tr_")) {
            const auto id = model::Id::parse(signal);
            if (!id || !app_.head().tracks.find(*id)) continue;
        }
        value.push_back(signal);
    }
    return value;
}

void RoutingMatrix::loadAudioSplits(const json::Value& value) {
    audioSplits_.clear();
    if (value.isArray())
        for (const auto& signal : value.asArray())
            if (signal.isString() && signal.asString().size() < 128)
                audioSplits_.insert(signal.asString());
    if (mode_ == RoutingMode::HardwareAudio && isOpen()) (void)reload();
}

void RoutingMatrix::splitAudio(const std::string& signal, bool split) {
    if (split)
        audioSplits_.insert(signal);
    else
        audioSplits_.erase(signal);
}

std::vector<ui::MenuItem> RoutingMatrix::audioSignalMenu(bool row, std::size_t index) {
    if (mode_ != RoutingMode::HardwareAudio ||
        index >= (row ? model_.sources.size() : model_.destinations.size()))
        return {};
    const auto signal = row ? model_.sources[index].signal : model_.destinations[index].signal;
    const bool splits = row ? model_.sources[index].splits() : model_.destinations[index].splits();
    const bool split = audioSplits_.contains(signal);
    return {{.label = split ? "Join" : "Split into L/R",
             .run =
                 [this, signal, split] {
                     splitAudio(signal, !split);
                     clearSelection();
                     (void)reload();
                 },
             .enabled = splits}};
}

void RoutingMatrix::splitAllAudio(bool split) {
    if (mode_ != RoutingMode::HardwareAudio) return;
    for (const auto& s : model_.sources)
        if (s.splits()) splitAudio(s.signal, split);
    for (const auto& d : model_.destinations)
        if (d.splits()) splitAudio(d.signal, split);
    clearSelection();
    (void)reload();
}

AudioDeviceView RoutingMatrix::audioDevice() const {
    const auto* backend = app_.backend();
    return {backend, backend ? static_cast<int>(backend->config().inputs) : 0,
            backend ? static_cast<int>(backend->config().outputs) : 0,
            app_.sync().ltcOutputChannel()};
}

Status RoutingMatrix::editHardwareAudio(bool remove, bool replace) {
    auto refuse = [&](const std::string& why, const std::string& hint) -> Status {
        say(why + "; " + hint);
        return Error("gui.routing_audio", why, "/selection", hint);
    };
    // One assignment may occupy several split cells. Partial removal would
    // silently remove another side or change stereo into an L+R mono sum.
    if (remove) {
        std::unordered_set<std::string> chosen;
        for (const auto& cell : selection_) chosen.insert(cell.source + "\n" + cell.destination);
        std::unordered_map<std::string, std::pair<std::size_t, std::size_t>> counts;
        for (const auto& send : model_.sends) {
            auto& [total, selected] = counts[send.id];
            ++total;
            if (chosen.contains(send.from + "\n" + send.to)) ++selected;
        }
        for (const auto& [id, count] : counts)
            if (count.second && count.second != count.first)
                return refuse(
                    "one input/output assignment spans these cells",
                    "select all its connected cells, or join the signal before removing it");
    }
    const auto session = app_.view();
    struct Change {
        bool input = false;
        std::vector<int> channels;
        std::map<int, int> claims;
    };
    std::map<std::string, Change> edits;
    std::string replacements;
    for (const auto& cell : selection_) {
        const auto at = locate(cell);
        if (!at)
            return refuse("a selected signal is no longer available",
                          "refresh the view and select its current cells");
        const auto& s = model_.sources[at->row];
        const auto& d = model_.destinations[at->col];
        const auto sends = model_.sendsAt(at->row, at->col);
        if (remove ? sends.empty() : !sends.empty() && (!replace || sends.front()->matchesCell))
            continue;
        const auto rule = model_.blocked(at->row, at->col);
        if (!remove && !rule.empty()) {
            return refuse(s.name + " → " + d.name + ": " + rule,
                          "select compatible cells only; no assignments were changed");
        }
        const bool input = s.type == "audio_input";
        const auto signal = input ? d.signal : s.signal;
        const auto id = model::Id::parse(signal);
        const auto* track = id ? session.tracks.find(*id) : nullptr;
        if (!track)
            return refuse(
                (input ? d.name : s.name) + ": the selected track no longer exists",
                "refresh the view and select existing tracks; no assignments were changed");
        auto [found, inserted] = edits.try_emplace(signal);
        auto& edit = found->second;
        if (inserted) {
            edit.input = input;
            edit.channels =
                input ? recordChannels(session, *track) : model::hardwareOutputs(*track, *id);
        }
        if (remove) {
            edit.channels.clear();
            continue;
        }
        const int side = input ? d.side : s.side;
        const auto& requested = input ? s.deviceChannels : d.deviceChannels;
        if (!side) {
            if (input && replace && !sends.empty() && edit.channels.size() > 2)
                return refuse("the record input changed to a multi-channel map",
                              "refresh the view; its complete recording map was preserved");
            if (!edit.claims.empty() && edit.channels != requested)
                return refuse("a signal has one input/output assignment",
                              "select one pair, one mono channel, or matching split L/R cells");
            edit.channels = requested;
            edit.claims[0] = 1;
        } else {
            // A command can clear/retype this signal between view refreshes.
            // Cached cell rules must never authorize indexing a changed map.
            if (input && edit.channels.size() == 1) edit.channels.push_back(edit.channels.front());
            if (edit.channels.size() < 2)
                return refuse("the stereo assignment changed",
                              "assign a stereo pair before editing one side");
            const int lane = side - 1;
            if (edit.claims.contains(0) ||
                (edit.claims.contains(side) && edit.claims[side] != requested.front()))
                return refuse("two selected cells assign the same side",
                              "select one hardware channel for each side");
            edit.channels[static_cast<std::size_t>(lane)] = requested.front();
            edit.claims[side] = requested.front();
        }
        if (const auto replacement = inputReplacement(s, d); !replacement.empty())
            replacements += (replacements.empty() ? "" : "; ") + replacement;
    }
    for (const auto& [signal, edit] : edits)
        if (!edit.input && edit.channels.size() == 2 && edit.channels[0] == edit.channels[1])
            return refuse("a stereo master needs two different hardware outputs",
                          "choose a different output for L and R");
    if (edits.empty()) return {};
    auto result = dispatcher_.transact(
        remove ? "Remove hardware audio assignments" : "Assign hardware audio", kOrigin,
        [&]() -> Result<json::Value> {
            for (const auto& [signal, edit] : edits) {
                auto args = json::Value::object({{"track", signal}});
                args[edit.input ? "record_input" : "hw_output"] =
                    remove && edit.input ? json::Value() : channelsJson(edit.channels);
                SUPPLE_TRY(exec("track.set", std::move(args)));
            }
            return json::Value::object();
        });
    if (!result) return std::move(result).error();
    SUPPLE_TRY(reload());
    say(std::move(replacements));
    return {};
}
}  // namespace supple::gui
