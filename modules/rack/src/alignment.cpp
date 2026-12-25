// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include "supple/rack/alignment.h"

#include <algorithm>
#include <cstddef>

#include "supple/rack/components.h"

namespace supple::rack {

Alignment align(const std::vector<Link>& cables, const std::vector<std::int64_t>& latencies,
                const std::vector<bool>& prompt) {
    const std::size_t count = latencies.size();
    const auto at = [](int index) { return static_cast<std::size_t>(index); };
    std::vector<std::vector<int>> next(count);
    std::vector<std::vector<Link>> into(count);
    for (const Link& cable : cables) {
        next[at(cable.from)].push_back(cable.to);
        into[at(cable.to)].push_back(cable);
    }
    const std::vector<int> group = components(next);
    std::vector<std::vector<std::size_t>> groups;
    for (std::size_t m = 0; m < count; ++m) {
        if (at(group[m]) >= groups.size()) groups.resize(at(group[m]) + 1);
        groups[at(group[m])].push_back(m);
    }

    Alignment out;
    out.input.assign(count, 0);
    out.output.assign(count, 0);
    // components() numbers a group after every group it leads to: from the last
    // one down, what feeds a group is known before it.
    for (std::size_t g = groups.size(); g-- > 0;) {
        // How far behind the group's own start each member is, along the
        // group's forward cables; then the start, at which nothing from
        // outside comes too late.
        std::int64_t start = 0;
        bool waits = true;
        for (const std::size_t m : groups[g]) {
            std::int64_t behind = 0;
            for (const Link& cable : into[m])
                if (group[at(cable.from)] == group[m] && at(cable.from) < m)
                    behind = std::max(behind, out.output[at(cable.from)]);
            if (prompt[m]) {
                behind = 0;
                waits = false;
            }
            out.input[m] = behind;
            out.output[m] = behind + latencies[m];
            for (const Link& cable : into[m])
                if (group[at(cable.from)] != group[m])
                    start = std::max(start, out.output[at(cable.from)] - behind);
        }
        if (!waits) continue;
        for (const std::size_t m : groups[g]) {
            out.input[m] += start;
            out.output[m] += start;
        }
    }
    out.delay.reserve(cables.size());
    for (const Link& cable : cables)
        out.delay.push_back(
            group[at(cable.from)] == group[at(cable.to)]
                ? 0
                : std::max<std::int64_t>(0, out.input[at(cable.to)] - out.output[at(cable.from)]));
    return out;
}

}  // namespace supple::rack
