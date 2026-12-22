// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <array>
#include <bit>
#include <cstdint>
#include <map>

#include "devices/jack_placement.h"

using namespace supple::engine;
using Method = CpuPlacement::Method;

namespace {
// None of these stand-in handles reaches libc.
pthread_t handle(std::uintptr_t n) { return std::bit_cast<pthread_t>(n); }

struct Machine {
    static constexpr auto online = "devices/system/cpu/online";
    static constexpr auto fast = "bus/event_source/devices/cpu_core/cpus";
    static constexpr auto efficient = "bus/event_source/devices/cpu_atom/cpus";
    static std::string file(int i, const char* name) {
        return "devices/system/cpu/cpu" + std::to_string(i) + "/" + name;
    }
    std::map<std::string, std::string> files{
        {online, "0-9"}, {fast, "0,2,4-7"}, {efficient, "1,3,8-9"}};
    std::map<pthread_t, cpu_set_t> masks;
    std::array<pthread_t, 9> live{};
    LiveThreads threads{.callback = handle(10), .helpers = live};
    cpu_set_t all{}, p{};
    int writes = 0;
    int refuse = 0, truncate = 0;
    bool refuseRestore = false, failCallbackReadback = false;
    detail::JackPlacement placement;
    detail::CpuAccess access{[&](const auto& path) { return files[path]; },
                             [&](pthread_t id, cpu_set_t& mask) {
                                 if (failCallbackReadback && id == threads.callback && writes)
                                     return false;
                                 mask = masks.at(id);
                                 return true;
                             },
                             [&](pthread_t id, const cpu_set_t& mask) {
                                 ++writes;
                                 if (writes == refuse || (refuseRestore && CPU_EQUAL(&all, &mask)))
                                     return false;
                                 masks.at(id) = mask;
                                 if (writes == truncate) CPU_ZERO(&masks.at(id));
                                 return true;
                             }};

    Machine() {
        for (int i : {0, 2, 4, 5, 6, 7}) CPU_SET(i, &p);
        for (int i = 0; i < 10; ++i) {
            CPU_SET(i, &all);
            files[file(i, "topology/core_cpus_list")] = std::to_string(i);
            files[file(i, "cpu_capacity")] = CPU_ISSET(i, &p) ? "1024" : "803";
        }
        for (std::size_t i = 0; i < live.size(); ++i) live[i] = handle(i + 1);
        for (auto id : live) masks[id] = all;
        masks[threads.callback] = masks[::pthread_self()] = all;
    }
    auto apply() { return placement.apply(threads, access); }
    void fallback() {
        auto result = apply();
        REQUIRE(result);
        CHECK(result->method == Method::System);
        CHECK(writes == 0);
    }
};
}  // namespace

TEST_CASE("JACK places the callback and first live helpers on fast cores in wake order") {
    Machine m;
    SUBCASE("Intel hybrid PMUs") {}
    SUBCASE("two Linux capacity levels without PMUs") {
        m.files.erase(m.fast);
        m.files.erase(m.efficient);
    }
    auto result = m.apply();
    REQUIRE(result);
    CHECK(result->method == Method::Hybrid);
    CHECK(result->preferredLiveHelpers == 5);
    CHECK(CPU_EQUAL(&m.masks.at(::pthread_self()), &m.all));
    cpu_set_t extra{};
    CPU_XOR(&extra, &m.all, &m.p);
    for (std::size_t i = 0; i < m.live.size(); ++i)
        CHECK(CPU_EQUAL(&m.masks.at(m.live[i]), i < 5 ? &m.p : &extra));
    CHECK(CPU_EQUAL(&m.masks.at(m.threads.callback), &m.p));
    m.placement.restore(m.threads.callback, m.access);
    CHECK(CPU_EQUAL(&m.masks.at(m.threads.callback), &m.all));
}

TEST_CASE("JACK gives a serial or limited live graph the full choice of fast cores") {
    for (unsigned count : {0u, 1u, 3u}) {
        Machine m;
        m.threads.helpers = m.threads.helpers.first(count);
        m.threads.automatic = false;
        const auto placed = m.apply();
        REQUIRE(placed);
        CHECK(placed->method == Method::Hybrid);
        CHECK(placed->preferredLiveHelpers == count);
        CHECK(m.writes == static_cast<int>(count) + 1);
        CHECK(CPU_EQUAL(&m.masks.at(m.threads.callback), &m.p));
        for (auto id : m.threads.helpers) CHECK(CPU_EQUAL(&m.masks.at(id), &m.p));
    }
}

TEST_CASE("JACK counts physical fast cores and never overwrites a newer callback mask") {
    Machine m;
    for (auto i : {0, 2}) m.files[m.file(i, "topology/core_cpus_list")] = "0,2";
    for (auto i : {4, 6}) m.files[m.file(i, "topology/core_cpus_list")] = "4,6";
    auto result = m.apply();
    REQUIRE(result);
    CHECK(result->preferredLiveHelpers == 3);
    auto& callback = m.masks.at(m.threads.callback);
    CHECK(CPU_COUNT(&callback) == 4);
    CHECK_FALSE(CPU_ISSET(2, &callback));
    CHECK_FALSE(CPU_ISSET(6, &callback));
    SUBCASE("the client thread changed") {
        m.placement.restore(handle(123), m.access);
        CHECK(CPU_COUNT(&callback) == 4);
    }
    SUBCASE("another policy took over") {
        CPU_ZERO(&callback);
        CPU_SET(7, &callback);
        m.placement.restore(m.threads.callback, m.access);
        CHECK(CPU_COUNT(&callback) == 1);
    }
}

TEST_CASE("JACK keeps the system policy on incomplete or restricted topologies") {
    Machine m;
    SUBCASE("taskset") { CPU_CLR(3, &m.masks[::pthread_self()]); }
    SUBCASE("callback affinity") { CPU_CLR(0, &m.masks[m.threads.callback]); }
    SUBCASE("helper affinity") { CPU_CLR(8, &m.masks[m.live.back()]); }
    SUBCASE("unobserved callback") { m.threads.callback = {}; }
    SUBCASE("control thread") { m.threads.callback = ::pthread_self(); }
    SUBCASE("mixed classes on a single core") {
        for (int i : {7, 8}) m.files[m.file(i, "topology/core_cpus_list")] = "7-8";
    }
    SUBCASE("inconsistent siblings") { m.files[m.file(2, "topology/core_cpus_list")] = "2,4"; }
    SUBCASE("overlapping PMUs") { m.files[m.fast] = "0,2,4-8"; }
    SUBCASE("only one PMU") { m.files.erase(m.fast); }
    SUBCASE("missing processors") { m.files[m.efficient] = "1,3,8"; }
    SUBCASE("invalid cpulist") {
        for (auto value : {"", "0-2,", "3-0", "0-9,5", "0-99999", "0-9x", "0--2", "-1"}) {
            m.files[m.online] = value;
            m.fallback();
        }
    }
    SUBCASE("no clear capacity split") {
        m.files.erase(m.fast);
        m.files.erase(m.efficient);
        for (auto value : {"", "0", "not a number", "1024", "1000"}) {
            for (int i : {1, 3, 8, 9}) m.files[m.file(i, "cpu_capacity")] = value;
            m.fallback();
        }
    }
    m.fallback();
}

TEST_CASE("JACK verifies affinity changes and rolls back the whole group on failure") {
    Machine m;
    SUBCASE("set refused by the kernel") { m.refuse = 4; }
    SUBCASE("cpuset intersection at the last write") { m.truncate = 10; }
    SUBCASE("rollback refused") {
        m.refuse = 3;
        m.refuseRestore = true;
        const auto result = m.apply();
        REQUIRE_FALSE(result);
        CHECK(result.error().code == "engine.cpu_placement");
        return;
    }
    const auto result = m.apply();
    REQUIRE(result);
    CHECK(result->method == Method::System);
    CHECK(m.writes > 4);
    for (const auto& entry : m.masks) CHECK(CPU_EQUAL(&entry.second, &m.all));
}

TEST_CASE("JACK retries a failed rollback on the borrowed callback at shutdown") {
    Machine m;
    m.failCallbackReadback = m.refuseRestore = true;
    CHECK_FALSE(m.apply());
    auto& current = m.masks.at(m.threads.callback);
    CHECK_FALSE(CPU_EQUAL(&current, &m.all));
    m.failCallbackReadback = m.refuseRestore = false;
    m.placement.restore(m.threads.callback, m.access);
    CHECK(CPU_EQUAL(&current, &m.all));
}
