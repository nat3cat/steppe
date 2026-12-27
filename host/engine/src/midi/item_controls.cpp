// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "midi/item_controls.h"

#include <map>
#include <tuple>
#include <utility>

#include "midi/resting_controllers.h"
#include "playback/plan_notes.h"
#include "supple/midi/parameter_order.h"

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

using Groups = std::map<std::pair<int, int>, std::vector<midi::Control>>;

// What is in force by what stands or falls together, without what is at rest. A reset of all of a
// channel's controllers is what it does: they are at rest, and no parameter is selected.
Groups groupsOf(const std::vector<midi::Control>& held) {
    // The two halves of a bank or of a parameter's number, which say the same in either order.
    const auto halves = [](const midi::Control& a, const midi::Control& b) {
        const auto pair = [&](int low, int high) { return a.number == low && b.number == high; };
        return a.kind == midi::ControlKind::CC && b.kind == a.kind &&
               (pair(0, 32) || pair(98, 99) || pair(100, 101));
    };
    Groups out;
    for (midi::Control c : held) {
        c.tick = 0;
        const host::Event e = controlEvent(c);
        if (resetsControllers(c)) {
            std::erase_if(out, [&](const auto& group) {
                return group.first.first == c.channel &&
                       RestingControllers::hasRest(controlEvent(group.second.front()).midi);
            });
            for (const std::uint8_t number : {100, 101})
                if (const auto it = out.find(groupOf({0, c.kind, c.channel, number, 0}, false));
                    it != out.end())
                    it->second.push_back({0, c.kind, c.channel, number, 127});
            continue;
        }
        const auto key = groupOf(c, false);
        if (RestingControllers::atRest(e.midi)) {
            out.erase(key);
            continue;
        }
        auto& group = out[key];
        if (key.second >= 0) group.clear();
        group.insert(group.end() - (!group.empty() && halves(c, group.back())), c);
    }
    return out;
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
    Groups was, is;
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

LoopEnds loopEnds(const midi::Sequence& seq) {
    LoopEnds out;
    HeardControls played;
    MovedControls atStart, atEnd;
    for (const midi::Control& c : seq.controls) {
        const bool rests = resetsControllers(c) || RestingControllers::atRest(controlEvent(c).midi);
        const bool end = c.tick >= seq.length;
        if (rests && (end || c.tick <= 0)) out.ofItem.add(c);
        if (end) {
            if (rests) atEnd.add(c);
            continue;
        }
        if (c.tick <= 0) atStart.add(c);
        played.hear(c);
    }
    if (!atEnd.any()) return out;
    for (const midi::Control& c : letGo(played.held()))
        if (atEnd.moves(c) && !atStart.moves(c)) out.ofPass.push_back(c);
    return out;
}

std::vector<midi::Control> changed(const std::vector<midi::Control>& from,
                                   const std::vector<midi::Control>& to) {
    const Groups was = groupsOf(from), is = groupsOf(to);
    std::vector<midi::Control> out;
    for (const auto& [key, group] : was)
        if (!is.contains(key))
            for (const midi::Control& c : letGo(group)) out.push_back(c);
    for (const auto& [key, group] : is) {
        if (const auto it = was.find(key); it != was.end() && it->second == group) continue;
        std::int64_t tick = 0;
        bool program = false;
        for (midi::Control c : group) {
            // A bank behind a program is for the next one.
            if (program && c.kind == midi::ControlKind::CC) ++tick;
            program = c.kind == midi::ControlKind::ProgramChange;
            c.tick = tick;
            out.push_back(c);
        }
    }
    midi::spreadParameters(out);
    return out;
}

std::vector<midi::Control> onHeldNotes(const midi::Sequence& seq,
                                       const model::SourceBeatMapping& mapping, bool looping) {
    using midi::ControlKind;
    constexpr int kSostenuto = 66;
    constexpr double kHere = 1e-9;
    const auto isPedal = [](const midi::Control& c) {
        return c.kind == ControlKind::CC && c.number == kSostenuto;
    };
    if (std::none_of(seq.controls.begin(), seq.controls.end(), [&](const midi::Control& c) {
            return c.kind == ControlKind::PolyPressure || (isPedal(c) && c.value >= 64);
        }))
        return {};
    // By channel and key the last note begun by the item's start: that is held there, if it began
    // before it and ends after it. A source that repeats lets a pass's notes ring into the next.
    struct Note {
        double on, off;
        bool held() const { return on < -kHere && off > kHere; }
    };
    const auto of = [&](int pass, auto&& events, auto&& tickOf, auto&& f) {
        for (const auto& e : events)
            if (!looping || tickOf(e) < seq.length)
                f(mapping.itemBeat(static_cast<double>(tickOf(e)) / seq.ppq, pass, looping), e);
    };
    std::map<std::pair<int, int>, Note> notes;
    const int first = looping ? -1 : 0;
    for (int pass = first; pass <= 0; ++pass)
        of(
            pass, seq.notes, [](const midi::Note& n) { return n.start; },
            [&](double on, const midi::Note& n) {
                if (on > kHere) return;
                const double off = on + static_cast<double>(n.length) / seq.ppq / mapping.rate;
                auto& last = notes.try_emplace({n.channel, n.pitch}, Note{on, off}).first->second;
                if (on >= last.on) last = {on, off};
            });
    std::map<std::pair<int, int>, midi::Control> pressures;
    struct Pedal {
        midi::Control press;
        double at;
    };
    std::map<int, Pedal> pedals;
    const int heard = beginsInLaterPass(mapping, looping) ? -1 : 0;
    for (int pass = first; pass <= 0; ++pass)
        of(
            pass, seq.controls, [](const midi::Control& c) { return c.tick; },
            [&](double at, const midi::Control& c) {
                if (at > kHere) return;
                const bool here = at >= -kHere;  // the item plays it itself
                if (c.kind == ControlKind::PolyPressure) {
                    const auto note = notes.find({c.channel, c.number});
                    if (note == notes.end() || !note->second.held() || at < note->second.on - kHere)
                        return;
                    if (here)
                        pressures.erase(note->first);
                    else
                        pressures[note->first] = c;
                } else if (resetsControllers(c)) {
                    std::erase_if(pressures,
                                  [&](const auto& p) { return p.first.first == c.channel; });
                    pedals.erase(c.channel);
                } else if (isPedal(c) && pass >= heard) {
                    // Held on, it catches no more notes.
                    if (here || c.value < 64)
                        pedals.erase(c.channel);
                    else
                        pedals.try_emplace(c.channel, Pedal{c, at});
                }
            });
    std::vector<midi::Control> out;
    for (const auto& [channel, pedal] : pedals)
        if (std::any_of(notes.begin(), notes.end(), [&](const auto& n) {
                return n.first.first == channel && n.second.held() && n.second.on <= pedal.at;
            }))
            out.push_back(pedal.press);
    for (const auto& [key, pressure] : pressures) out.push_back(pressure);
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
