// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "music/music_rack_destination.h"

#include <vector>

namespace supple::engine::music_code {
namespace {
Error rackError(std::string message, std::string hint) {
    return Error("music.rack", std::move(message), "/rack", std::move(hint));
}

const char* wiringName(RackFeed::Wiring wiring) {
    switch (wiring) {
        case RackFeed::Wiring::Source:
            return "source";
        case RackFeed::Wiring::Home:
            return "home";
        case RackFeed::Wiring::Route:
            return "route";
    }
    return "";
}

bool channel(const model::Session& s, Id track) {
    const auto* found = s.tracks.find(track);
    return found && found->type == model::StripType::Channel;
}

// What decides where the notes go. Knobs, layout and labels may change
// while a score renders; these may not.
bool sameFeed(const model::RackModule& a, const model::RackModule& b) {
    return a.rack == b.rack && a.type == b.type && a.source == b.source &&
           a.sourceOff == b.sourceOff;
}
}  // namespace

Status bindRack(Request& work, const std::string& selector, bool newTrack) {
    const auto& s = work.snapshot;
    std::optional<Id> module;
    if (selector.starts_with("mo_")) {
        auto id = existing<model::RackModule>(s, selector, "/rack");
        if (!id) return id.error();
        if (s.modules.find(*id)->type != model::kNotesModule)
            return rackError(selector + " is not a Notes module",
                             "name the rack's Notes module from rack.get, or the rack itself");
        module = *id;
    } else {
        auto rack = existing<model::Rack>(s, selector, "/rack");
        if (!rack) return rack.error();
        std::vector<Id> notes;
        for (const auto& entry : s.modules)
            if (entry.value->rack == *rack && entry.value->type == model::kNotesModule)
                notes.push_back(entry.id);
        if (notes.empty())
            return rackError("the rack has no Notes module",
                             "add one with module.add {rack, type: \"notes\"}, or load an "
                             "instrument patch with rack.preset.load");
        if (notes.size() > 1) {
            std::string names;
            for (const auto& id : notes) names += (names.empty() ? "" : ", ") + id.str();
            return rackError("the rack has " + std::to_string(notes.size()) + " Notes modules",
                             "name the one to play as rack: " + names);
        }
        module = notes.front();
    }
    const auto& found = *s.modules.find(*module);
    RackFeed feed{.rack = found.rack, .module = *module, .seen = found};
    const Id home = s.racks.find(found.rack)->track;
    // A Notes module that plays no channel's items (source "none", or a
    // rack at home on a buss or master) hears a new one through a route.
    if (newTrack || found.sourceOff)
        feed.wiring = RackFeed::Wiring::Route;
    else if (found.source)
        feed.wiring =
            channel(s, *found.source) ? RackFeed::Wiring::Source : RackFeed::Wiring::Route;
    else
        feed.wiring = channel(s, home) ? RackFeed::Wiring::Home : RackFeed::Wiring::Route;
    switch (feed.wiring) {
        case RackFeed::Wiring::Source:
            work.track = *found.source;
            break;
        case RackFeed::Wiring::Home:
            work.track = home;
            break;
        case RackFeed::Wiring::Route:
            work.track.reset();
            work.newTrack = true;
            break;
    }
    work.rack = std::move(feed);
    return {};
}

Status rackPlaysNotes(const Request& work, const music::Score& score) {
    if (!work.rack || score.midi) return {};
    return rackError("a rack plays notes, and this score renders audio",
                     "write notes with note() or play a MIDI part, or give track for an audio "
                     "take");
}

Status rackCurrent(const model::Session& now, const Request& work) {
    if (!work.rack) return {};
    const auto& feed = *work.rack;
    const auto changed = [] {
        return Error("music.stale", "the rack's Notes module changed during generation", "/rack",
                     "read the rack with rack.get and write again");
    };
    const auto* module = now.modules.find(feed.module);
    if (!module || !sameFeed(*module, feed.seen)) return changed();
    const auto* rack = now.racks.find(feed.rack);
    const auto* before = work.snapshot.racks.find(feed.rack);
    if (!rack || !before || rack->track != before->track) return changed();
    if (feed.wiring == RackFeed::Wiring::Source && !channel(now, *module->source)) return changed();
    return {};
}

Result<Id> wireRack(cmd::Dispatcher& bus, const cmd::Origin& origin, const RackFeed& feed,
                    Id track) {
    auto args = json::Value::object({{"from", track.str()},
                                     {"to", json::Value::object({{"module", feed.module.str()}})},
                                     {"midi", json::Value::object()}});
    auto made = bus.execute({"route.add", std::move(args), origin});
    if (!made) return made.error();
    auto id = Id::parse((*made)["id"].asString());
    if (!id) return Error("music.rack", "the route has no id", "/rack", {});
    return *id;
}

json::Value describeRack(const RackFeed& feed, std::optional<Id> route) {
    auto out = json::Value::object({{"rack", feed.rack.str()},
                                    {"module", feed.module.str()},
                                    {"wiring", wiringName(feed.wiring)}});
    if (route) out["route"] = route->str();
    return out;
}
}  // namespace supple::engine::music_code
