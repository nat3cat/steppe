// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Which set a heavy test runs (round 227). By default a short one, sized so
// the entry fits a native CI runner (ctest runs 6 entries on 4 cores there);
// SUPPLE_TESTS_FULL=1 runs the full set (tools/ci/run-all.sh sets it for the
// release preset).
// Under ThreadSanitizer and AddressSanitizer a reduced set runs whatever the
// variable says, unless it is SUPPLE_TESTS_FULL=sanitizer, which runs the
// full set there too (and in plain builds).
#pragma once

#include <cstdlib>
#include <initializer_list>
#include <string>
#include <tuple>
#include <vector>

namespace supple::engine::test {

enum class TestSet { Short, Reduced, Full };

#if defined(__SANITIZE_THREAD__) || defined(__SANITIZE_ADDRESS__)
inline constexpr bool kSanitized = true;
#elif defined(__has_feature)
#if __has_feature(thread_sanitizer) || __has_feature(address_sanitizer)
inline constexpr bool kSanitized = true;
#else
inline constexpr bool kSanitized = false;
#endif
#else
inline constexpr bool kSanitized = false;
#endif

inline TestSet testSet() {
    const char* value = std::getenv("SUPPLE_TESTS_FULL");
    const std::string full = value ? value : "";
    if (full == "sanitizer") return TestSet::Full;
    if (kSanitized) return TestSet::Reduced;
    return full == "1" ? TestSet::Full : TestSet::Short;
}

inline bool fullSet() { return testSet() == TestSet::Full; }

// For two dimensions of at least two values each, alternating the last
// choice covers every pair. The full set keeps the entire cross product.
template <class A, class B, class C>
auto pairwise(std::initializer_list<A> rows, std::initializer_list<B> cols, C first, C second) {
    std::vector<std::tuple<A, B, C>> runs;
    const bool full = fullSet() || rows.size() < 2 || cols.size() < 2;
    bool alternate = false;
    for (const auto& row : rows) {
        bool other = alternate;
        for (const auto& col : cols) {
            if (full || !other) runs.emplace_back(row, col, first);
            if (full || other) runs.emplace_back(row, col, second);
            other = !other;
        }
        alternate = !alternate;
    }
    return runs;
}

}  // namespace supple::engine::test
