// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Which processors live helpers should prefer on a CPU with fast and efficient
// cores. Plain data, so every platform's tests cover the choice. Main thread.
#pragma once

#include <algorithm>
#include <cstddef>
#include <utility>
#include <vector>

namespace supple::engine::detail {

struct HybridCpu {
    unsigned cpu = 0;         // logical processor
    unsigned core = 0;        // the physical core it belongs to
    unsigned efficiency = 0;  // a higher class is faster
};

// One logical processor per fast physical core, including the callback's.
// Empty unless the layout is clearly hybrid, with one class per core and
// at least two cores in the fastest class.
inline std::vector<unsigned> performanceCpus(std::vector<HybridCpu> cpus) {
    std::ranges::sort(cpus, {}, &HybridCpu::cpu);
    if (std::ranges::adjacent_find(cpus, {}, &HybridCpu::cpu) != cpus.end()) return {};
    std::vector<HybridCpu> cores;  // by the first logical processor of each
    for (const auto& cpu : cpus) {
        const auto known = std::ranges::find(cores, cpu.core, &HybridCpu::core);
        if (known == cores.end())
            cores.push_back(cpu);
        else if (known->efficiency != cpu.efficiency)
            return {};
    }
    if (cores.empty()) return {};
    const unsigned fastest = std::ranges::max(cores, {}, &HybridCpu::efficiency).efficiency;
    if (std::erase_if(cores, [&](const auto& c) { return c.efficiency != fastest; }) == 0)
        return {};  // one class
    if (cores.size() < 2) return {};
    std::vector<unsigned> chosen;
    for (const auto& core : cores) chosen.push_back(core.cpu);
    return chosen;
}

// Leave the first fast core unhinted for the driver's callback.
inline std::vector<unsigned> preferredHelperCpus(std::vector<HybridCpu> cpus, std::size_t helpers) {
    auto chosen = performanceCpus(std::move(cpus));
    if (!chosen.empty()) chosen.erase(chosen.begin());
    if (chosen.size() > helpers) chosen.resize(helpers);
    return chosen;
}

// Hints helper i towards cpus[i], or none of them: after a refusal the earlier
// ones get their previous hint back. `hint(helper, cpu, previous)` returns
// whether it applied and stores what it replaced. Returns the helpers hinted.
template <class Hint>
std::size_t hintAllOrNone(const std::vector<unsigned>& cpus, Hint&& hint) {
    std::vector<unsigned> previous(cpus.size());
    for (std::size_t i = 0; i < cpus.size(); ++i) {
        if (hint(i, cpus[i], previous[i])) continue;
        for (unsigned ignored = 0; i-- > 0;) (void)hint(i, previous[i], ignored);
        return 0;
    }
    return cpus.size();
}

}  // namespace supple::engine::detail
