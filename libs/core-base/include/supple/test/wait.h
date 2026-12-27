// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// For a test that has to wait for another thread or process to get somewhere. It waits for that,
// and not for a time: how long it takes is up to the machine, which may be busy with a dozen
// other things.
#pragma once

#include <doctest/doctest.h>

#include <chrono>
#include <source_location>
#include <string>
#include <thread>

namespace supple::test {

// Far past anything that a busy machine takes. It ends a wait for what will never come, so that
// the run says what that was.
inline constexpr std::chrono::seconds kPatience{120};
inline constexpr int kPatienceMs = 120'000;
inline std::chrono::steady_clock::time_point patientDeadline() {
    return std::chrono::steady_clock::now() + kPatience;
}

struct Yield {
    void operator()() const { std::this_thread::yield(); }
};
// For a wait that asks something of the machine each time, or a longer one.
struct Nap {
    void operator()() const { std::this_thread::sleep_for(std::chrono::milliseconds(1)); }
};

// Until `there()`. Between two looks it does `meanwhile()`, which may be what drives the thing. It
// fails the test where it is called if that never comes, naming `what`.
template <class There, class Meanwhile = Yield>
void waitFor(const std::string& what, There&& there, Meanwhile&& meanwhile = {},
             std::source_location at = std::source_location::current()) {
    for (const auto deadline = patientDeadline(); !there(); meanwhile())
        if (std::chrono::steady_clock::now() > deadline)
            DOCTEST_ADD_FAIL_AT(
                at.file_name(), static_cast<int>(at.line()),
                "gave up after " << kPatience.count() << " s of waiting for " << what);
}

}  // namespace supple::test
