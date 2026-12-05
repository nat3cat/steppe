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
#include <string>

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

}  // namespace supple::engine::test
