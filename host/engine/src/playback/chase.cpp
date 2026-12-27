// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "playback/chase.h"

#include <algorithm>
#include <bit>
#include <tuple>
#include <utility>

namespace supple::engine::detail {

namespace {

// A controller's code: a key's pressure sorts after every channel's own controllers. `where`: the
// channel, and 16 more for each kind of listener.
enum class Code : std::uint32_t { Control, Program, Bend, Pressure, Data };
constexpr std::uint32_t kKeyPressure = 1u << 31;

constexpr std::uint32_t codeOf(std::uint32_t where, Code kind, std::uint32_t number = 0) {
    return where << 24 | static_cast<std::uint32_t>(kind) << 20 | number;
}
constexpr std::uint32_t keyPressureCode(std::uint32_t where, std::uint32_t key) {
    return kKeyPressure | where << 24 | key;
}
std::uint32_t whereOf(const host::Event& e) SUPPLE_RT {
    return static_cast<std::uint32_t>(e.midi[0] & 15) + (e.noteId == kSendsController    ? 16u
                                                         : e.noteId == kChainsController ? 32u
                                                                                         : 0u);
}

constexpr std::uint32_t kSostenuto = 66, kResetControllers = 121;

}  // namespace

void ChaseIndexBuilder::add(const host::Event& e) {
    using Kind = host::Event::Kind;
    const std::uint32_t at = count_++;
    if (e.kind == Kind::NoteOn && e.noteId >= 0) {
        open_.push_back({e.noteId, static_cast<std::uint32_t>(index_.onsets_.size()), e.channel});
        mostHeld_ = std::max(mostHeld_, open_.size());
        index_.onsets_.push_back(at);
        index_.ends_.push_back(kNone);
        index_.address_.push_back(
            static_cast<std::uint16_t>((e.channel & 15) * 128 + (e.key & 127)));
    } else if (e.kind == Kind::NoteOff || e.kind == Kind::NoteChoke) {
        std::erase_if(open_, [&](const Open& o) {
            if (o.id != e.noteId) return false;
            index_.ends_[o.note] = at;
            return true;
        });
    } else if (e.kind == Kind::Midi) {
        const std::uint32_t where = whereOf(e);
        const auto value = [&](std::uint32_t code, std::uint32_t need = kNone,
                               std::uint32_t alsoNeed = kNone) {
            values_.push_back({code, at, need, alsoNeed});
        };
        switch (e.midi[0] & 0xf0) {
            case 0xa0:
                return value(keyPressureCode(where, e.midi[1] & 127u));
            case 0xb0:
                return addControl(at, where, e.midi);
            case 0xc0: {
                const auto& bank = channels_[where].bank;
                return value(codeOf(where, Code::Program), bank[0], bank[1]);
            }
            case 0xd0:
                return value(codeOf(where, Code::Pressure));
            case 0xe0:
                return value(codeOf(where, Code::Bend));
            default:
                return;
        }
    }
}

void ChaseIndexBuilder::addControl(std::uint32_t at, std::uint32_t where,
                                   const std::uint8_t* midi) {
    using Kind = Selection::Kind;
    Channel& channel = channels_[where];
    Selection& selected = channel.selected;
    std::uint32_t number = midi[1] & 127u;
    const auto value = [&](std::uint32_t code, std::uint32_t need = kNone,
                           std::uint32_t alsoNeed = kNone) {
        values_.push_back({code, at, need, alsoNeed});
    };
    switch (number) {
        case 0:
        case 32:
            channel.bank[number ? 1 : 0] = at;
            break;
        case 6:
        case 38: {
            // Of the parameter selected, not of a controller: each keeps a value of its own.
            if (selected.kind == Kind::None) break;
            if (selected.kind == Kind::Null) return;
            const std::size_t low = selected.kind == Kind::NonRegistered ? 0 : 2;
            const std::uint32_t parameter = selected.number[low + 1] * 128u + selected.number[low];
            return value(codeOf(where, Code::Data,
                                (low ? 1u << 15 : 0u) | parameter << 1 | (number == 38 ? 1u : 0u)),
                         selected.at[low], selected.at[low + 1]);
        }
        case 98:
        case 99:
        case 100:
        case 101: {
            const std::size_t k = number - 98;
            selected.at[k] = at;
            selected.number[k] = midi[2] & 127u;
            const std::size_t low = k & 2;
            selected.kind = selected.number[low] == 127 && selected.number[low + 1] == 127
                                ? Kind::Null
                            : low ? Kind::Registered
                                  : Kind::NonRegistered;
            break;
        }
        // One note's, or a step from a value: neither is a state to come back to.
        case 84:
        case 96:
        case 97:
            return;
        case 120:
        case 123:  // the notes of its channel end here, as in the stream (StreamWriter)
            std::erase_if(open_, [&](const Open& o) {
                if ((o.channel & 15) != static_cast<int>(where & 15)) return false;
                index_.ends_[o.note] = at;
                return true;
            });
            return;
        case kResetControllers:  // half a number selected after it stands on it
            selected = {Kind::Null, {at, at, at, at}};
            channel.sostenuto = false;
            break;
        case kSostenuto:  // held on, it catches no more notes
            if (std::exchange(channel.sostenuto, midi[2] >= 64) && midi[2] >= 64) return;
            break;
        case 125:
            number = 124;
            break;  // omni off and on: one mode
        case 127:
            number = 126;
            break;  // mono and poly
        default:
            break;
    }
    value(codeOf(where, Code::Control, number));
}

ChaseIndex ChaseIndexBuilder::finish() {
    ChaseIndex& x = index_;
    std::sort(values_.begin(), values_.end(), [](const Value& a, const Value& b) {
        return std::tie(a.code, a.at) < std::tie(b.code, b.at);
    });
    x.steps_.reserve(values_.size());
    for (const Value& v : values_) {
        if (x.keys_.empty() || x.keys_.back().code != v.code) {
            const auto kind = static_cast<Code>(v.code >> 20 & 15);
            const bool needs =
                !(v.code & kKeyPressure) && (kind == Code::Program || kind == Code::Data);
            x.keys_.push_back({v.code, static_cast<std::uint32_t>(x.steps_.size()), 0,
                               needs ? static_cast<std::uint32_t>(x.needs_.size()) : kNone});
            if (!(v.code & kKeyPressure)) x.pressures_ = x.keys_.size();
            x.most_ += needs ? 3 : 1;
        }
        auto& key = x.keys_.back();
        ++key.count;
        x.steps_.push_back(v.at);
        if (key.needs != kNone) x.needs_.insert(x.needs_.end(), {v.need, v.alsoNeed});
    }
    x.most_ += mostHeld_;
    const std::size_t leaves = std::bit_ceil(x.onsets_.size());
    if (!x.onsets_.empty()) {
        x.latest_.assign(2 * leaves, 0);
        std::copy(x.ends_.begin(), x.ends_.end(),
                  x.latest_.begin() + static_cast<std::ptrdiff_t>(leaves));
        for (std::size_t k = leaves; k-- > 1;)
            x.latest_[k] = std::max(x.latest_[2 * k], x.latest_[2 * k + 1]);
    }
    return std::move(x);
}

void ControllersInForce::add(const host::Event& e) {
    events_.add(e);
    for (const auto& value : events_.values_)
        if (!(value.code & kKeyPressure)) last_[value.code] = value;
    events_.values_.clear();
}

std::vector<std::uint32_t> ControllersInForce::list() const {
    std::vector<std::uint32_t> out;
    for (const auto& [code, value] : last_)
        for (const std::uint32_t at : {value.at, value.need, value.alsoNeed})
            if (at != ChaseIndexBuilder::kNone) out.push_back(at);
    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

const ChaseIndex::Key* ChaseIndex::find(std::uint32_t code) const SUPPLE_RT {
    const auto it = std::lower_bound(keys_.begin(), keys_.end(), code,
                                     [](const Key& k, std::uint32_t c) { return k.code < c; });
    return it != keys_.end() && it->code == code ? &*it : nullptr;
}

std::uint32_t ChaseIndex::last(const Key& key, std::size_t cursor) const SUPPLE_RT {
    const auto first = steps_.begin() + key.first;
    const auto it = std::lower_bound(first, first + key.count, cursor,
                                     [](std::uint32_t at, std::size_t c) { return at < c; });
    return it == first ? kNone : static_cast<std::uint32_t>(it - steps_.begin()) - 1;
}

std::size_t ChaseIndex::controllers(std::size_t cursor,
                                    std::vector<std::uint32_t>& found) const SUPPLE_RT {
    found.clear();
    std::size_t looked = 0;
    for (std::size_t k = 0; k < pressures_; ++k) {
        const Key& key = keys_[k];
        looked += std::bit_width(key.count);
        const std::uint32_t step = last(key, cursor);
        if (step == kNone) continue;
        if ((key.code & 0xffffffu) == (codeOf(0, Code::Control, kSostenuto) & 0xffffffu)) continue;
        found.push_back(steps_[step]);
        if (key.needs == kNone) continue;
        const std::size_t need = key.needs + 2 * std::size_t{step - key.first};
        for (const std::uint32_t at : {needs_[need], needs_[need + 1]})
            if (at != kNone) found.push_back(at);
    }
    std::sort(found.begin(), found.end());
    found.erase(std::unique(found.begin(), found.end()), found.end());
    return looked;
}

std::size_t ChaseIndex::held(std::size_t cursor,
                             std::vector<std::uint32_t>& found) const SUPPLE_RT {
    found.clear();
    const auto before = static_cast<std::size_t>(
        std::lower_bound(onsets_.begin(), onsets_.end(), cursor,
                         [](std::uint32_t at, std::size_t c) { return at < c; }) -
        onsets_.begin());
    std::size_t looked = std::bit_width(onsets_.size());
    if (before == 0) return looked;
    const std::size_t leaves = latest_.size() / 2;
    // From the root down, into the halves that begin before the cursor and hold a note ending at or
    // after it: a path of the heap's height for each note found.
    struct Part {
        std::size_t node, first, size;
    };
    std::array<Part, 64> parts;
    std::size_t depth = 0;
    parts[depth++] = {1, 0, leaves};
    while (depth) {
        const Part part = parts[--depth];
        ++looked;
        if (part.first >= before || latest_[part.node] < cursor) continue;
        if (part.size == 1) {
            if (found.size() < found.capacity())
                found.push_back(static_cast<std::uint32_t>(part.first));
            continue;
        }
        const std::size_t half = part.size / 2;
        parts[depth++] = {2 * part.node + 1, part.first + half, half};
        parts[depth++] = {2 * part.node, part.first, half};
    }
    return looked;
}

std::uint32_t ChaseIndex::touch(std::uint32_t where, std::uint32_t code, std::size_t cursor,
                                std::size_t& looked) const SUPPLE_RT {
    const auto lastOf = [&](std::uint32_t of) SUPPLE_RT {
        const Key* key = find(of);
        if (!key) return kNone;
        looked += std::bit_width(key->count);
        const std::uint32_t step = last(*key, cursor);
        return step == kNone ? kNone : steps_[step];
    };
    const std::uint32_t at = lastOf(code);
    if (at == kNone) return kNone;
    // A reset (CC 121) has put back what was before it.
    const std::uint32_t reset = lastOf(codeOf(where, Code::Control, kResetControllers));
    return reset == kNone || at > reset ? at : kNone;
}

std::size_t ChaseIndex::withTouch(std::size_t cursor,
                                  std::vector<std::uint32_t>& found) const SUPPLE_RT {
    std::size_t looked = 0;
    const std::size_t notes = found.size();
    const auto add = [&](std::uint32_t at) SUPPLE_RT {
        if (at != kNone && found.size() < found.capacity()) found.push_back(at);
    };
    for (std::size_t i = 0; i < notes; ++i) {
        const std::uint32_t onset = onsets_[found[i]], address = address_[found[i]];
        found[i] = onset;
        if (pressures_ == keys_.size()) continue;
        for (std::uint32_t where = address >> 7; where < kControllerPlaces; where += 16) {
            const std::uint32_t at =
                touch(where, keyPressureCode(where, address & 127), cursor, looked);
            add(at != kNone && at > onset ? at : kNone);
        }
    }
    for (std::uint32_t where = 0; where < kControllerPlaces; ++where)
        add(touch(where, codeOf(where, Code::Control, kSostenuto), cursor, looked));
    std::sort(found.begin(), found.end());
    found.erase(std::unique(found.begin(), found.end()), found.end());
    return looked;
}

void ChaseIndex::sostenutoLeft(std::size_t cursor,
                               std::vector<std::uint32_t>& found) const SUPPLE_RT {
    found.clear();
    std::size_t looked = 0;
    for (std::uint32_t where = 0; where < kControllerPlaces; ++where) {
        const std::uint32_t code = codeOf(where, Code::Control, kSostenuto);
        const Key* key = find(code);
        if (!key) continue;
        // Its first event here may repeat what the pass before left: only one
        // after that has moved it (ChaseIndexBuilder leaves repeats out).
        const std::uint32_t step = last(*key, cursor);
        const std::uint32_t at = touch(where, code, SIZE_MAX, looked);
        if (at != kNone && (step == kNone || step == key->first) && found.size() < found.capacity())
            found.push_back(at);
    }
}

bool ChaseIndex::sets(std::size_t place, std::size_t cursor) const SUPPLE_RT {
    using Kinds = RestingControllers;
    const auto where = static_cast<std::uint32_t>(place / Resting::kKinds);
    const std::size_t kind = place % Resting::kKinds;
    const Key* key =
        find(kind == Kinds::kBend       ? codeOf(where, Code::Bend)
             : kind == Kinds::kPressure ? codeOf(where, Code::Pressure)
                                        : codeOf(where, Code::Control, Kinds::kRest[kind][0]));
    return key && last(*key, cursor) != kNone;
}

std::size_t Resting::place(const host::Event& e) SUPPLE_RT {
    const int kind = e.kind == host::Event::Kind::Midi ? RestingControllers::place(e.midi) : -1;
    return kind < 0 ? kPlaces : whereOf(e) * kKinds + static_cast<std::size_t>(kind);
}

host::Event Resting::event(std::size_t place) SUPPLE_RT {
    const std::size_t where = place / kKinds, kind = place % kKinds;
    host::Event e;
    e.kind = host::Event::Kind::Midi;
    e.noteId = where >= 32   ? kChainsController
               : where >= 16 ? kSendsController
                             : kPlayersController;
    e.midi[0] = RestingControllers::status(where & 15, kind);
    e.midi[1] = RestingControllers::kRest[kind][0];
    e.midi[2] = RestingControllers::kRest[kind][1];
    return e;
}

namespace {

// Controllers by channel and by what is told together: a program with its bank, a parameter's
// number with its value and the reset that leaves none selected, any other for itself.
constexpr std::uint32_t kSound = 0, kParameter = 1, kAlone = 2;
std::uint32_t groupOf(const host::Event& e) SUPPLE_RT {
    const auto kind = [&]() SUPPLE_RT -> std::uint32_t {
        switch (e.midi[0] & 0xf0) {
            case 0xc0:
                return kSound;
            case 0xd0:
                return kAlone + 128;
            case 0xe0:
                return kAlone + 129;
            default:
                break;
        }
        switch (e.midi[1]) {
            case 0:
            case 32:
                return kSound;
            case 6:
            case 38:
            case 98:
            case 99:
            case 100:
            case 101:
            case kResetControllers:
                return kParameter;
            default:
                return kAlone + e.midi[1];
        }
    };
    return whereOf(e) << 8 | kind();
}
// Of a sound's events in `list`, up to `end`, whether the one at `i` counts: the last program, and
// of each half of its bank the last before that and the last after it.
bool soundCounts(const std::vector<StreamPast::Held>& list, std::size_t i,
                 std::size_t end) SUPPLE_RT {
    const auto number = [&](std::size_t k) SUPPLE_RT {
        const std::uint8_t* const midi = list[k].event.midi;
        return (midi[0] & 0xf0) == 0xc0 ? -1 : int{midi[1]};
    };
    for (std::size_t k = i + 1; k < end; ++k) {
        if (number(k) == number(i)) return false;
        if (number(k) >= 0) continue;
        while (++k < end)
            if (number(k) < 0) return false;
    }
    return true;
}
bool selectsParameter(const StreamPast::Held& h) SUPPLE_RT {
    return h.event.midi[1] >= 98 && h.event.midi[1] <= 101;
}
bool entersData(const StreamPast::Held& h) SUPPLE_RT {
    return h.event.midi[1] == 6 || h.event.midi[1] == 38;
}
// The end of the group that begins at `from`.
std::size_t groupEnd(const std::vector<StreamPast::Held>& list, std::size_t from) SUPPLE_RT {
    std::size_t end = from + 1;
    while (end < list.size() && groupOf(list[end].event) == groupOf(list[from].event)) ++end;
    return end;
}

}  // namespace

bool StreamPast::isApart(const std::vector<Held>& list) SUPPLE_RT {
    return std::any_of(list.begin(), list.end(), [](const Held& h) SUPPLE_RT {
        return h.event.kind == host::Event::Kind::Midi && whereOf(h.event) >= 16;
    });
}

void StreamPast::tellApart(std::vector<Held>& list) SUPPLE_RT {
    const auto both = [](const Held& h) SUPPLE_RT {
        return h.event.kind == host::Event::Kind::Midi && whereOf(h.event) < 16;
    };
    std::size_t from = list.size();
    std::size_t to = from + static_cast<std::size_t>(std::count_if(list.begin(), list.end(), both));
    if (to > list.capacity()) return;
    list.resize(to);
    while (from-- > 0) {
        const Held h = list[from];
        list[--to] = h;
        if (!both(h)) continue;
        list[to].event.noteId = kSendsController;
        list[--to] = h;
        list[to].event.noteId = kChainsController;
    }
}

void StreamPast::keepControllers(std::vector<Held>& list) SUPPLE_RT {
    // From the last one back: a reset of all controllers takes with it what it puts to rest.
    std::uint64_t reset = 0;
    std::size_t first = list.size();
    for (std::size_t i = list.size(); i-- > 0;) {
        const host::Event& e = list[i].event;
        if (e.kind != host::Event::Kind::Midi || (e.midi[0] & 0xf0) == 0xa0) continue;
        const std::uint64_t where = std::uint64_t{1} << whereOf(e);
        if (RestingControllers::resetsAll(e.midi)) reset |= where;
        if (!(reset & where) || !RestingControllers::hasRest(e.midi)) list[--first] = list[i];
    }
    list.erase(list.begin(), list.begin() + static_cast<std::ptrdiff_t>(first));
    std::sort(list.begin(), list.end(), [](const Held& a, const Held& b) {
        return std::tuple{groupOf(a.event), a.order} < std::tuple{groupOf(b.event), b.order};
    });
    std::size_t kept = 0;
    for (std::size_t from = 0; from < list.size();) {
        const std::size_t end = groupEnd(list, from);
        const std::uint32_t kind = groupOf(list[from].event) & 0xff;
        const auto at = [&](std::size_t k)
                            SUPPLE_RT { return list.begin() + static_cast<std::ptrdiff_t>(k); };
        // A data entry before the channel's first selection has set no parameter, and would now set
        // the one that is selected.
        bool selected = kind != kParameter || std::none_of(at(from), at(end), selectsParameter);
        const auto counts = [&](std::size_t k) SUPPLE_RT {
            if (kind == kSound) return soundCounts(list, k, end);
            if (kind != kParameter) return k + 1 == end;
            selected = selected || selectsParameter(list[k]);
            return selected || !entersData(list[k]);
        };
        for (; from < end; ++from)
            if (counts(from)) list[kept++] = list[from];
    }
    list.resize(kept);
}

void StreamPast::keepChanges() SUPPLE_RT {
    std::size_t kept = 0, was = 0;
    for (std::size_t from = 0; from < held.size();) {
        const std::size_t end = groupEnd(held, from);
        const std::uint32_t group = groupOf(held[from].event);
        while (was < told.size() && groupOf(told[was].event) < group) ++was;
        const std::size_t before = was;
        while (was < told.size() && groupOf(told[was].event) == group) ++was;
        const bool same = std::equal(
            held.begin() + static_cast<std::ptrdiff_t>(from),
            held.begin() + static_cast<std::ptrdiff_t>(end),
            told.begin() + static_cast<std::ptrdiff_t>(before),
            told.begin() + static_cast<std::ptrdiff_t>(was), [](const Held& a, const Held& b) {
                return std::equal(std::begin(a.event.midi), std::end(a.event.midi),
                                  std::begin(b.event.midi));
            });
        for (; from < end; ++from)
            if (!same) held[kept++] = held[from];
    }
    held.resize(kept);
}

bool StreamPast::sets(const std::vector<Held>& list, std::size_t place) SUPPLE_RT {
    return std::any_of(list.begin(), list.end(),
                       [&](const Held& h) { return Resting::place(h.event) == place; });
}

void ChaseState::hear(Moved& moved, const host::Event& e) SUPPLE_RT {
    const std::size_t place = Resting::place(e);
    if (place == Resting::kPlaces) return;
    auto& bits = moved[place / Resting::kKinds];
    const auto bit = static_cast<std::uint16_t>(1u << (place % Resting::kKinds));
    const bool rests = putsBack(e) || RestingControllers::atRest(e.midi);
    bits = static_cast<std::uint16_t>(rests ? bits & ~bit : bits | bit);
}

}  // namespace supple::engine::detail
