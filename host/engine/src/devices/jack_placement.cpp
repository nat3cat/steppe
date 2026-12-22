// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "devices/jack_placement.h"

#include <algorithm>
#include <charconv>
#include <fstream>
#include <string_view>
#include <vector>

#include "realtime/hybrid_cpus.h"

namespace supple::engine::detail {

const CpuAccess& CpuAccess::system() {
    static const CpuAccess access{
        [](const std::string& path) {
            std::ifstream file("/sys/" + path);
            std::string value;
            std::getline(file, value);
            return value;
        },
        [](pthread_t thread, cpu_set_t& mask) {
            return ::pthread_getaffinity_np(thread, sizeof(mask), &mask) == 0;
        },
        [](pthread_t thread, const cpu_set_t& mask) {
            return ::pthread_setaffinity_np(thread, sizeof(mask), &mask) == 0;
        }};
    return access;
}

namespace {
bool number(std::string_view& text, unsigned& value) {
    auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc{}) return false;
    text.remove_prefix(static_cast<std::size_t>(end - text.data()));
    return true;
}

// Kernel cpulist, such as 0-3,8,10-11. Never take just the representable
// part of a mask, or a partial set of siblings.
bool parseList(std::string_view text, cpu_set_t& set) {
    CPU_ZERO(&set);
    for (;;) {
        unsigned first = 0;
        if (!number(text, first)) return false;
        unsigned last = first;
        if (text.starts_with('-')) {
            text.remove_prefix(1);
            if (!number(text, last) || last < first) return false;
        }
        if (last >= CPU_SETSIZE) return false;
        for (unsigned i = first; i <= last; ++i) {
            if (CPU_ISSET(i, &set)) return false;
            CPU_SET(i, &set);
        }
        if (text.empty()) return true;
        if (!text.starts_with(',')) return false;
        text.remove_prefix(1);
    }
}

std::string fileOf(unsigned cpu, const char* attribute) {
    return "devices/system/cpu/cpu" + std::to_string(cpu) + "/" + attribute;
}

std::vector<unsigned> discover(const CpuAccess& access, const cpu_set_t& online) {
    const auto core = access.read("bus/event_source/devices/cpu_core/cpus");
    const auto atom = access.read("bus/event_source/devices/cpu_atom/cpus");
    const bool named = !core.empty() || !atom.empty();
    cpu_set_t performance{}, efficient{};
    if (named) {
        cpu_set_t both{}, either{};
        if (!parseList(core, performance) || !parseList(atom, efficient)) return {};
        CPU_OR(&either, &performance, &efficient);
        CPU_AND(&both, &performance, &efficient);
        if (CPU_COUNT(&both) || !CPU_EQUAL(&either, &online)) return {};
    }

    std::vector<HybridCpu> processors;
    cpu_set_t visited{};
    for (unsigned i = 0; i < CPU_SETSIZE; ++i) {
        if (!CPU_ISSET(i, &online) || CPU_ISSET(i, &visited)) continue;
        constexpr auto siblings = "topology/core_cpus_list";
        const auto list = access.read(fileOf(i, siblings));
        cpu_set_t group{};
        if (!parseList(list, group) || !CPU_ISSET(i, &group)) return {};
        for (unsigned j = 0; j < CPU_SETSIZE; ++j) {
            if (!CPU_ISSET(j, &group)) continue;
            if (!CPU_ISSET(j, &online) || CPU_ISSET(j, &visited) ||
                (i != j && access.read(fileOf(j, siblings)) != list))
                return {};
            CPU_SET(j, &visited);
            unsigned rank = CPU_ISSET(j, &performance) ? 1 : 0;
            if (!named) {
                const auto raw = access.read(fileOf(j, "cpu_capacity"));
                std::string_view value(raw);
                if (!number(value, rank) || !value.empty() || !rank) return {};
            }
            processors.push_back({j, i, rank});
        }
    }
    if (!named) {
        // Without named PMUs accept only two distinct, well-separated
        // capacity levels. Small variations between cores are inconclusive.
        const auto [low, high] = std::ranges::minmax(processors, {}, &HybridCpu::efficiency);
        if (low.efficiency * 8ULL > high.efficiency * 7ULL) return {};
        for (const auto& cpu : processors)
            if (cpu.efficiency != low.efficiency && cpu.efficiency != high.efficiency) return {};
    }
    return performanceCpus(std::move(processors));
}
}  // namespace

Result<CpuPlacement> JackPlacement::apply(const LiveThreads& threads, const CpuAccess& access) {
    if (!threads.callback || threads.callback == ::pthread_self() || callback_)
        return CpuPlacement{};
    cpu_set_t online{};
    if (!parseList(access.read("devices/system/cpu/online"), online)) return CpuPlacement{};
    auto matches = [&](pthread_t id, const cpu_set_t& wanted) {
        cpu_set_t actual{};
        return access.get(id, actual) && CPU_EQUAL(&actual, &wanted);
    };
    // An existing taskset, cpuset or per-thread policy wins. Never widen it.
    if (!matches(::pthread_self(), online) || !matches(threads.callback, online))
        return CpuPlacement{};
    const auto cores = discover(access, online);
    if (cores.empty() || threads.helpers.size() >= static_cast<std::size_t>(CPU_COUNT(&online)))
        return CpuPlacement{};
    cpu_set_t first{}, extra{};
    for (unsigned cpu : cores) CPU_SET(cpu, &first);
    CPU_XOR(&extra, &online, &first);
    // Slots wake in order. Each group of equal-priority spinners has at
    // least one logical processor per participant, including the callback.
    const auto preferred = std::min(threads.helpers.size(), cores.size() - 1);
    struct Change {
        pthread_t thread;
        cpu_set_t mask;
    };
    std::vector<Change> changes;
    for (std::size_t i = 0; i < threads.helpers.size(); ++i)
        changes.push_back({threads.helpers[i], i < preferred ? first : extra});
    changes.push_back({threads.callback, first});
    for (const auto& change : changes)
        if (!change.thread || !matches(change.thread, online)) return CpuPlacement{};
    // The kernel can silently intersect a requested set with a new cpuset.
    // Verify every write. Install the borrowed callback's mask last.
    std::size_t done = 0;
    for (const auto& change : changes) {
        if (!access.set(change.thread, change.mask)) break;
        ++done;
        if (done == changes.size()) {
            // If both readback and rollback fail, stop() still gets a chance
            // to restore this borrowed thread if it retains our exact mask.
            callback_ = threads.callback;
            before_ = online;
            applied_ = change.mask;
        }
        if (!matches(change.thread, change.mask)) break;
        if (done == changes.size())
            return CpuPlacement{CpuPlacement::Method::Hybrid, static_cast<std::int64_t>(preferred)};
    }
    bool restored = true;
    while (done) {
        const auto thread = changes[--done].thread;
        if (!access.set(thread, online) || !matches(thread, online))
            restored = false;
        else if (thread == callback_)
            callback_ = {};
    }
    if (!restored)
        return Error("engine.cpu_placement",
                     "could not restore audio CPU affinity, using a serial callback", {},
                     "check CPU restrictions and restart the engine");
    return CpuPlacement{};
}

void JackPlacement::restore(pthread_t current, const CpuAccess& access) {
    cpu_set_t mask{};
    if (callback_ && callback_ == current && access.get(current, mask) &&
        CPU_EQUAL(&mask, &applied_))
        (void)access.set(current, before_);
    callback_ = {};
}
}  // namespace supple::engine::detail
