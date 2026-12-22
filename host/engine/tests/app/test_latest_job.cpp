// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include "app/latest_job.h"

using namespace supple;
using namespace supple::engine;

namespace {
// Answers its request with itself. 1 and 2 run until they are overtaken.
struct Echo {
    std::mutex mutex;
    std::vector<int> served;
    std::atomic<int> entered{0}, woken{0};
    LatestJob<int, int> job{[this] {
                                woken.fetch_add(1);
                                woken.notify_all();
                            },
                            [this](const int& request, const std::function<bool()>& cancelled) {
                                {
                                    std::lock_guard lock(mutex);
                                    served.push_back(request);
                                }
                                entered.fetch_add(1);
                                entered.notify_all();
                                if (request <= 2)
                                    while (!cancelled()) std::this_thread::yield();
                                return request;
                            }};
    static void reach(std::atomic<int>& counter, int count) {
        for (int value = counter.load(); value < count; value = counter.load()) counter.wait(value);
    }
};
}  // namespace

TEST_CASE("LatestJob: a newer request overtakes the one the worker is on") {
    Echo echo;
    REQUIRE(echo.job.request(1) == 1);
    Echo::reach(echo.entered, 1);
    REQUIRE(echo.job.request(3) == 2);
    Echo::reach(echo.woken, 1);
    const auto done = echo.job.take();
    REQUIRE(done);
    CHECK(done->generation == 2);
    CHECK(done->result == 3);
    CHECK(echo.job.discarded() == 1);
    CHECK_FALSE(echo.job.take());  // once
}

TEST_CASE("LatestJob: pause returns once the work has stopped, and nothing starts before resume") {
    Echo echo;
    SUBCASE("the running request is cancelled and its result dropped") {
        echo.job.request(1);
        Echo::reach(echo.entered, 1);
        echo.job.pause();
        CHECK_FALSE(echo.job.take());
        echo.job.resume();
        echo.job.request(3);
        Echo::reach(echo.woken, 1);
        CHECK(echo.job.take());
        CHECK(echo.served == std::vector{1, 3});
    }
    SUBCASE("a request pending at pause never runs") {
        echo.job.request(2);
        Echo::reach(echo.entered, 1);
        echo.job.request(4);
        // Drops 4 and overtakes 2 under one lock, so 4 is gone when 2 stops.
        echo.job.pause();
        echo.job.resume();
        echo.job.request(3);
        Echo::reach(echo.woken, 1);
        CHECK(echo.job.take());
        CHECK(echo.served == std::vector{2, 3});
    }
    SUBCASE("destroyed while paused") { echo.job.pause(); }
}
