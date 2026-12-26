// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "midi/item_controls.h"

#include <map>
#include <tuple>
#include <utility>

#include "midi/resting_controllers.h"
#include "playback/plan_notes.h"

namespace supple::engine::detail {

namespace {

// What of the controllers in force stands or falls together: a program and its banks, parameters
// and their numbers, all of a channel that was reset, or one controller.
std::pair<int, int> groupOf(const midi::Control& c, bool reset) {
    enum { Channel = -1, Program = -2, Parameters = -3 };
    int group = static_cast<int>(c.kind) * 128 + c.number;
    if (reset) {
        group = Channel;
    } else if (c.kind == midi::ControlKind::ProgramChange) {
        group = Program;
    } else if (c.kind == midi::ControlKind::CC) {
        if (c.number == 0 || c.number == 32) group = Program;
        if (c.number == 6 || c.number == 38 || (c.number >= 98 && c.number <= 101))
            group = Parameters;
    }
    return {c.channel, group};
}

// Whether the end of an item still concerns the controller it lets go of.
bool concerns(const std::vector<PlayedControl>& played, const PlayedControl& end) {
    auto k = std::upper_bound(  // two places that are one can round to two
        played.begin(), played.end(), end.at + 1,
        [](std::int64_t at, const PlayedControl& p) { return at < p.at; });
    while (k != played.begin())
        if ((--k)->moves != Moves::End && sameController(k->control, end.control))
            return k->item == end.item;
    return false;
}

// Marks those of played[from, to), what an item begins with, that `held` has already.
void markSet(const std::vector<PlayedControl>& played, std::size_t from, std::size_t to,
             const std::vector<midi::Control>& held, std::vector<bool>& drop) {
    std::bitset<16> reset;
    for (std::size_t i = from; i < to; ++i)
        if (const midi::Control& c = played[i].control; resetsControllers(c))
            reset.set(c.channel & 15u);
    const auto groupAt = [&](const midi::Control& c) {
        return groupOf(c, reset.test(c.channel & 15u));
    };
    std::map<std::pair<int, int>, std::vector<midi::Control>> was, is;
    const auto add = [&](auto& groups, midi::Control c) {
        c.tick = 0;
        groups[groupAt(c)].push_back(c);
    };
    for (const midi::Control& c : held) add(was, c);
    for (std::size_t i = from; i < to; ++i) add(is, played[i].control);
    for (std::size_t i = from; i < to; ++i) {
        const auto group = groupAt(played[i].control);
        drop[i] = was[group] == is[group];
    }
}

void dropMarked(std::vector<PlayedControl>& played, const std::vector<bool>& drop) {
    std::size_t kept = 0;
    for (std::size_t i = 0; i < played.size(); ++i)
        if (!drop[i]) played[kept++] = played[i];
    played.resize(kept);
}

}  // namespace

std::vector<midi::Control> HeardControls::held() {
    // Each piece of a long recording that was cut up asks what all before it left. Most of that has
    // been moved again since, and isn't looked at closer.
    MovedControls later;
    std::vector<midi::Control> count;
    for (auto c = heard_.rbegin(); c != heard_.rend(); ++c) {
        const bool alone = groupOf(*c, false).second >= 0 && !resetsControllers(*c);
        if (c->kind == midi::ControlKind::PolyPressure || (alone && later.has(*c))) continue;
        later.add(*c);
        count.push_back(*c);
    }
    heard_.clear();
    for (auto c = count.rbegin(); c != count.rend(); ++c) {
        inForce_.add(controlEvent(*c));
        counted_.push_back(*c);
    }
    std::vector<midi::Control> out;
    for (const std::uint32_t at : inForce_.list()) out.push_back(counted_[at]);
    return out;
}

std::vector<midi::Control> letGo(const std::vector<midi::Control>& held) {
    std::vector<midi::Control> out;
    for (midi::Control c : held) {
        if (resetsControllers(c))  // those before it are at rest
            std::erase_if(out, [&](const midi::Control& was) { return was.channel == c.channel; });
        host::Event e = controlEvent(c);
        if (!RestingControllers::hasRest(e.midi) || RestingControllers::atRest(e.midi)) continue;
        RestingControllers::toRest(e.midi);
        c.value = c.kind == midi::ControlKind::PitchBend ? e.midi[2] * 128 + e.midi[1] - 8192
                  : c.kind == midi::ControlKind::CC      ? e.midi[2]
                                                         : e.midi[1];
        out.push_back(c);
    }
    return out;
}

void joinEdges(std::vector<PlayedControl>& played) {
    std::stable_sort(played.begin(), played.end(),
                     [](const PlayedControl& a, const PlayedControl& b) {
                         return std::tie(a.at, a.moves) < std::tie(b.at, b.moves);
                     });
    std::vector<bool> drop(played.size());
    for (std::size_t i = 0; i < played.size(); ++i)
        drop[i] = played[i].moves == Moves::End && !concerns(played, played[i]);
    dropMarked(played, drop);
    if (std::none_of(played.begin(), played.end(),
                     [](const PlayedControl& p) { return p.moves == Moves::Held; }))
        return;
    drop.assign(played.size(), false);
    HeardControls stream;
    for (std::size_t from = 0, to = 0; from < played.size(); from = to) {
        const PlayedControl& first = played[from];
        to = from + 1;
        if (first.moves == Moves::Held) {
            while (to < played.size() && played[to].moves == Moves::Held &&
                   played[to].at == first.at && played[to].item == first.item)
                ++to;
            markSet(played, from, to, stream.held(), drop);
        }
        for (std::size_t i = from; i < to; ++i)
            if (!drop[i]) stream.hear(played[i].control);
    }
    dropMarked(played, drop);
}

}  // namespace supple::engine::detail
