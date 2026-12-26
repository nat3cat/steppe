// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <supple/midi/midi.h>
#include <supple/midi/parameter_order.h>

#include <algorithm>
#include <array>
#include <limits>
#include <optional>
#include <tuple>

namespace supple::midi {

std::partial_ordering Turn::operator<=>(const Turn& other) const {
    if (knob != other.knob) {
        if (!knob || !other.knob) return static_cast<bool>(knob) <=> static_cast<bool>(other.knob);
        if (auto order = *knob <=> *other.knob; order != 0) return order;
    }
    return amount <=> other.amount;
}

bool NoteLess::operator()(const Note& a, const Note& b) const {
    return std::tie(a.start, a.pitch, a.channel, a.length, a.velocity, a.offVelocity, a.turns) <
           std::tie(b.start, b.pitch, b.channel, b.length, b.velocity, b.offVelocity, b.turns);
}

std::size_t Sequence::turnedNotes() const {
    return static_cast<std::size_t>(std::count_if(
        notes.begin(), notes.end(), [](const Note& note) { return !note.turns.empty(); }));
}

std::size_t Sequence::clearTurns() {
    std::size_t count = 0;
    for (auto& n : notes)
        if (!n.turns.empty()) {
            ++count;
            n.turns.clear();
        }
    return count;
}

void Sequence::canonicalize() {
    for (auto& n : notes)
        if (n.turns.size() > 1) std::sort(n.turns.begin(), n.turns.end());
    std::stable_sort(notes.begin(), notes.end(), NoteLess{});
    notes.erase(std::unique(notes.begin(), notes.end()), notes.end());
    std::stable_sort(controls.begin(), controls.end(), [](const Control& a, const Control& b) {
        return std::tie(a.tick, a.kind, a.channel, a.number) <
               std::tie(b.tick, b.kind, b.channel, b.number);
    });
    // Events at the same time and address retain their order: last wins.
    controls.erase(std::unique(controls.begin(), controls.end()), controls.end());
    std::stable_sort(sysex.begin(), sysex.end(),
                     [](const Sysex& a, const Sysex& b) { return a.tick < b.tick; });
    sysex.erase(std::unique(sysex.begin(), sysex.end()), sysex.end());
}

void spreadParameters(std::vector<Control>& controls) {
    std::stable_sort(controls.begin(), controls.end(),
                     [](const Control& a, const Control& b) { return a.tick < b.tick; });
    // As canonicalize puts them: values, then the numbers of the two kinds of parameters.
    const auto rankOf = [](const Control& c) -> std::optional<int> {
        if (c.kind != ControlKind::CC) return std::nullopt;
        if (c.number == 6 || c.number == 38 || c.number == 96 || c.number == 97) return 0;
        if (c.number == 98 || c.number == 99) return 1;
        if (c.number == 100 || c.number == 101) return 2;
        return std::nullopt;
    };
    struct Last {
        std::int64_t tick = std::numeric_limits<std::int64_t>::min();
        int rank = 0;
    };
    std::array<Last, 16> last;
    for (Control& c : controls) {
        const auto rank = rankOf(c);
        if (!rank) continue;
        Last& before = last[c.channel & 15u];
        c.tick = std::max(c.tick, before.tick);
        if (c.tick == before.tick && *rank < before.rank) ++c.tick;
        before = {c.tick, *rank};
    }
}

}  // namespace supple::midi
