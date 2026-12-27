// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "midi/item_edges.h"

#include <algorithm>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <tuple>

#include "midi/heard_midi.h"
#include "midi/item_controls.h"
#include "midi/resting_controllers.h"
#include "playback/plan_notes.h"

namespace supple::engine::detail {
using model::Id;
using model::Kind;

namespace {

constexpr int kMinor = 33;            // whose items have the edges that they have now
constexpr std::int64_t kPpq = 15360;  // to tell places apart

// What moved the controllers of a stream so far, for a build that played only what lies in items.
class OwnControls {
  public:
    void hear(const midi::Control& c) {
        if (resetsControllers(c))
            std::erase_if(values_, [&](const auto& v) {
                return std::get<1>(v.first) == c.channel && hasRest(v.first, v.second);
            });
        else
            values_[keyOf(c)] = c.value;
    }
    // Whether `c`, sent now, moves anything.
    bool moves(const midi::Control& c) const {
        // (It is for a note that is struck there, which has no pressure yet.)
        if (c.kind == midi::ControlKind::PolyPressure) return c.value != 0;
        if (resetsControllers(c))
            return std::ranges::any_of(values_, [&](const auto& v) {
                return std::get<1>(v.first) == c.channel && hasRest(v.first, v.second) &&
                       !atRest(controlOf(v.first, v.second));
            });
        const auto was = values_.find(keyOf(c));
        return was == values_.end() ? !atRest(c) : was->second != c.value;
    }

  private:
    using Key = std::tuple<midi::ControlKind, int, int>;
    static Key keyOf(const midi::Control& c) {
        return {c.kind, c.channel, c.kind == midi::ControlKind::CC ? c.number : 0};
    }
    static midi::Control controlOf(const Key& key, std::int32_t value) {
        midi::Control c;
        std::tie(c.kind, c.channel, c.number) = key;
        c.value = value;
        return c;
    }
    static bool hasRest(const Key& key, std::int32_t value) {
        return RestingControllers::hasRest(controlEvent(controlOf(key, value)).midi);
    }
    static bool atRest(const midi::Control& c) {
        return RestingControllers::atRest(controlEvent(c).midi);
    }
    std::map<Key, std::int32_t> values_;
};

struct Found {
    std::set<Id> begin, end;
};

// Adds the items of the events at `edge` that would have moved something for that build.
enum class Edge { Begin, End };
void addMoving(const std::vector<PlayedControl>& played, Edge edge, std::set<Id>& out) {
    const auto there = [&](Moves m) {
        return edge == Edge::End ? m == Moves::End : m == Moves::Held || m == Moves::OnNotes;
    };
    OwnControls own;
    for (std::size_t i = 0; i < played.size(); ++i) {
        const PlayedControl& p = played[i];
        if (p.moves == Moves::Own) own.hear(p.control);
        if (!there(p.moves)) continue;
        bool again = false;  // an item itself moves it at the same place
        for (std::size_t k = i + 1; k < played.size() && played[k].at == p.at && !again; ++k)
            again = played[k].moves == Moves::Own && sameController(played[k].control, p.control);
        if (!again && own.moves(p.control)) out.insert({Kind::Item, static_cast<unsigned>(p.item)});
    }
}

// Adds the items whose edges say something new to who hears `items` together.
void compare(const model::Session& s, const std::vector<Id>& items, Found& out) {
    std::vector<PlayedControl> played;
    for (const Id id : items) {
        const model::Item& item = *s.items.find(id);
        const model::Take& take = *s.takes.find(*item.activeTake);
        const model::MidiSource* source = s.midi.find(*take.source);
        if (!source || source->sequence.controls.empty()) continue;
        midi::Sequence none;
        none.ppq = kPpq;
        HeardControlsOnly controls{std::numeric_limits<std::size_t>::max()};
        const std::size_t first = played.size();
        heardMidi(s, item, take, source->sequence, model::itemSpan(s, item).startBeat, none,
                  &controls, &played);
        for (std::size_t i = first; i < played.size(); ++i) played[i].item = id.n;
    }
    // What an item begins with counts whether or not an item before it has set it already, which
    // that build may not have played either. What it lets go of counts where nothing else does.
    std::ranges::stable_sort(played, {},
                             [](const PlayedControl& p) { return std::tuple(p.at, p.moves); });
    addMoving(played, Edge::Begin, out.begin);
    joinEdges(played);
    addMoving(played, Edge::End, out.end);
}

std::string listOf(const model::Session& s, const std::vector<Id>& items) {
    constexpr std::size_t kMost = 8;
    std::string out;
    for (std::size_t i = 0; i < std::min(items.size(), kMost); ++i) {
        const model::Take& take = *s.takes.find(*s.items.find(items[i])->activeTake);
        out += (i ? ", " : "") + items[i].str() + (take.name.empty() ? "" : " (" + take.name + ")");
    }
    if (items.size() > kMost) out += " and " + std::to_string(items.size() - kMost) + " more";
    return out;
}

}  // namespace

OtherEdges otherEdges(const model::Session& s) {
    std::map<Id, std::vector<Id>> tracks;
    Found out;
    for (const auto& e : s.items) {
        const model::Item& item = *e.value;
        const model::Take* take =
            item.mute || !item.activeTake ? nullptr : s.takes.find(*item.activeTake);
        if (!take || !take->source || take->source->kind != Kind::Midi) continue;
        tracks[item.track].push_back(e.id);
        // An instrument of its own would hear this item alone.
        if (std::ranges::any_of(take->chain, [&](Id fx) { return !s.fx.find(fx)->offline; }))
            compare(s, {e.id}, out);
    }
    for (const auto& [track, items] : tracks) compare(s, items, out);
    return {{out.begin.begin(), out.begin.end()}, {out.end.begin(), out.end.end()}};
}

void warnItemEdges(const model::OpenedProject& opened, std::vector<schema::Warning>& warnings) {
    if (!opened.minor || *opened.minor >= kMinor) return;
    const auto main = otherEdges(*opened.store.head("main"));
    const auto warn = [&](const model::Session& s, const OtherEdges& edges,
                          const std::string& where, std::string path) {
        std::string text;
        if (const auto& items = edges.begin; !items.empty())
            text = listOf(s, items) + (items.size() == 1 ? " begins" : " begin") +
                   " with the controllers that the source has moved before that place";
        if (const auto& items = edges.end; !items.empty())
            text += (text.empty() ? "" : ", and ") + listOf(s, items) +
                    (items.size() == 1 ? " lets" : " let") +
                    " go at the end of a pedal, a bend or a pressure that the source holds longer";
        if (!text.empty())
            warnings.push_back({"project.item_controllers",
                                where + text +
                                    ". The version that saved this did not do that, so it can "
                                    "sound different from before",
                                std::move(path)});
    };
    warn(*opened.store.head("main"), main, "", "/items");
    for (const std::string& branch : opened.store.branches()) {
        if (branch == "main") continue;
        const auto head = opened.store.head(branch);
        if (const auto edges = otherEdges(*head); edges != main)
            warn(*head, edges, "on the branch \"" + branch + "\": ",
                 "/branches/versions/" + std::to_string(head->version) + "/state");
    }
}

}  // namespace supple::engine::detail
