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
// channel, and 16 more for the controllers of takes with instruments of their own (noteId -2),
// which the track's sends hear and its instrument doesn't.
enum class Code : std::uint32_t { Control, Program, Bend, Pressure, Data };
constexpr std::uint32_t kKeyPressure = 1u << 31;

constexpr std::uint32_t codeOf(std::uint32_t where, Code kind, std::uint32_t number = 0) {
    return where << 24 | static_cast<std::uint32_t>(kind) << 20 | number;
}
constexpr std::uint32_t keyPressureCode(std::uint32_t where, std::uint32_t key) {
    return kKeyPressure | where << 24 | key;
}
std::uint32_t whereOf(const host::Event& e) SUPPLE_RT {
    return static_cast<std::uint32_t>(e.midi[0] & 15) + (e.noteId == -2 ? 16u : 0u);
}

constexpr std::uint32_t kSostenuto = 66, kResetControllers = 121;

// Resting's kinds, in its places' order.
struct Rest {
    Code code;
    std::uint8_t status, number, value, high;
};
constexpr std::array<Rest, Resting::kKinds> kRests{{
    {Code::Bend, 0xe0, 0, 0, 64},
    {Code::Pressure, 0xd0, 0, 0, 0},
    {Code::Control, 0xb0, 1, 0, 0},
    {Code::Control, 0xb0, 11, 127, 0},
    {Code::Control, 0xb0, 64, 0, 0},
    {Code::Control, 0xb0, 65, 0, 0},
    {Code::Control, 0xb0, 66, 0, 0},
    {Code::Control, 0xb0, 67, 0, 0},
}};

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
        for (const std::uint32_t where : {address >> 7, (address >> 7) + 16}) {
            const std::uint32_t at =
                touch(where, keyPressureCode(where, address & 127), cursor, looked);
            add(at != kNone && at > onset ? at : kNone);
        }
    }
    for (std::uint32_t where = 0; where < 32; ++where)
        add(touch(where, codeOf(where, Code::Control, kSostenuto), cursor, looked));
    std::sort(found.begin(), found.end());
    found.erase(std::unique(found.begin(), found.end()), found.end());
    return looked;
}

void ChaseIndex::sostenutoLeft(std::size_t cursor,
                               std::vector<std::uint32_t>& found) const SUPPLE_RT {
    found.clear();
    std::size_t looked = 0;
    for (std::uint32_t where = 0; where < 32; ++where) {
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
    const Rest& rest = kRests[place % Resting::kKinds];
    const auto where = static_cast<std::uint32_t>(place / Resting::kKinds);
    const Key* key = find(codeOf(where, rest.code, rest.code == Code::Control ? rest.number : 0u));
    return key && last(*key, cursor) != kNone;
}

std::size_t Resting::place(const host::Event& e, bool& atRest) SUPPLE_RT {
    if (e.kind != host::Event::Kind::Midi) return kPlaces;
    for (std::size_t k = 0; k < kKinds; ++k) {
        const Rest& rest = kRests[k];
        if ((e.midi[0] & 0xf0) != rest.status) continue;
        if (rest.code == Code::Control && e.midi[1] != rest.number) continue;
        atRest = rest.code == Code::Bend       ? e.midi[1] == 0 && e.midi[2] == rest.high
                 : rest.code == Code::Pressure ? e.midi[1] == 0
                                               : e.midi[2] == rest.value;
        return whereOf(e) * kKinds + k;
    }
    return kPlaces;
}

host::Event Resting::event(std::size_t place) SUPPLE_RT {
    const Rest& rest = kRests[place % kKinds];
    const std::size_t where = place / kKinds;
    host::Event e;
    e.kind = host::Event::Kind::Midi;
    e.noteId = where >= 16 ? -2 : -1;
    e.midi[0] = static_cast<std::uint8_t>(rest.status | (where & 15));
    e.midi[1] = rest.number;
    e.midi[2] = rest.code == Code::Bend ? rest.high : rest.value;
    return e;
}

void ChaseState::hear(const host::Event& e) SUPPLE_RT {
    bool atRest = false;
    const std::size_t place = Resting::place(e, atRest);
    if (place == Resting::kPlaces) return;
    auto& bits = moved[place / Resting::kKinds];
    const auto bit = static_cast<std::uint8_t>(1u << (place % Resting::kKinds));
    bits = static_cast<std::uint8_t>(atRest ? bits & ~bit : bits | bit);
}

}  // namespace supple::engine::detail
