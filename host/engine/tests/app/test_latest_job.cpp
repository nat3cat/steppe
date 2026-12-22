// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

#include "app/latest_job.h"

using namespace supple;
using namespace supple::engine;

namespace {
using Request = std::shared_ptr<const int>;
Request ask(int number) { return std::make_shared<const int>(number); }

// Answers its request with its number. 1 runs until it is overtaken, 2 until `behind` is gone.
struct Echo {
    std::weak_ptr<const int> behind;
    std::mutex mutex;
    std::vector<int> served;
    std::atomic<int> entered{0}, woken{0};
    LatestJob<Request, int> job{
        [this] {
            woken.fetch_add(1);
            woken.notify_all();
        },
        [this](const Request& request, const std::function<bool()>& cancelled) {
            {
                std::lock_guard lock(mutex);
                served.push_back(*request);
            }
            entered.fetch_add(1);
            entered.notify_all();
            if (*request == 1)
                while (!cancelled()) std::this_thread::yield();
            if (*request == 2)
                while (!behind.expired()) std::this_thread::yield();
            return *request;
        }};
    static void reach(std::atomic<int>& counter, int count) {
        for (int value = counter.load(); value < count; value = counter.load()) counter.wait(value);
    }
};
}  // namespace

TEST_CASE("LatestJob: a newer request overtakes the one the worker is on") {
    Echo echo;
    REQUIRE(echo.job.request(ask(1)) == 1);
    Echo::reach(echo.entered, 1);
    REQUIRE(echo.job.request(ask(3)) == 2);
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
        echo.job.request(ask(1));
        Echo::reach(echo.entered, 1);
        echo.job.pause();
        CHECK_FALSE(echo.job.take());
        echo.job.resume();
        echo.job.request(ask(3));
        Echo::reach(echo.woken, 1);
        CHECK(echo.job.take());
        CHECK(echo.served == std::vector{1, 3});
    }
    SUBCASE("a request pending at pause never runs") {
        auto four = ask(4);
        echo.behind = four;
        echo.job.request(ask(2));
        Echo::reach(echo.entered, 1);
        // 2 holds the worker until pause() has dropped 4.
        echo.job.request(std::move(four));
        echo.job.pause();
        echo.job.resume();
        echo.job.request(ask(3));
        Echo::reach(echo.woken, 1);
        CHECK(echo.job.take());
        CHECK(echo.served == std::vector{2, 3});
    }
    SUBCASE("destroyed while paused") { echo.job.pause(); }
}
