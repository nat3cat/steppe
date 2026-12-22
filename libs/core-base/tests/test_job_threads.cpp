// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>
#include <atomic>
#include <latch>
#include <thread>
#include "supple/base/job_threads.h"

using namespace supple;

TEST_CASE("job threads: a job runs, says when it is done, and its thread is let go of") {
    std::latch told(1);
    JobThreads jobs([&] { told.count_down(); });
    std::atomic<bool> ran{false};
    jobs.start([&](StopToken) { ran = true; });
    told.wait();
    CHECK(ran);
    CHECK(jobs.running() == 0);
    CHECK(jobs.size() == 1);
    jobs.reap();
    CHECK(jobs.size() == 0);
}

TEST_CASE("job threads: starting another lets go of the ones that are done") {
    std::latch told(1), open(1);
    JobThreads jobs([&] {
        if (!told.try_wait()) told.count_down();
    });
    jobs.start([](StopToken) {});
    told.wait();
    jobs.start([&](StopToken) { open.wait(); });
    CHECK(jobs.size() == 1);
    CHECK(jobs.running() == 1);
    open.count_down();
    jobs.stop();
    CHECK(jobs.size() == 0);
}

TEST_CASE("job threads: stop asks every job before it waits for the first") {
    // Each job ends only when both were asked.
    std::atomic<int> asked{0};
    const auto untilBoth = [&](StopToken stop) {
        while (!stop.stop_requested()) std::this_thread::yield();
        ++asked;
        while (asked < 2) std::this_thread::yield();
    };
    JobThreads jobs;
    jobs.start(untilBoth);
    jobs.start(untilBoth);
    jobs.stop();
    CHECK(asked == 2);
    CHECK(jobs.size() == 0);
}
