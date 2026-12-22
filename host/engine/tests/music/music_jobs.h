// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio

#pragma once

#include <atomic>
#include <latch>
#include "engine_fixture.h"

namespace music_fixture {
// execute() drains posted publications on its way out. Keep workers
// outside that window, then wait for their posts without pumping the bus.
// A test can now edit or cancel with the publication definitely queued.
struct PendingJobs {
    explicit PendingJobs(std::ptrdiff_t count = 1) : posted(count) {}
    std::atomic<bool> open{false};
    std::latch posted;
    supple::engine::AppOptions options() {
        supple::engine::AppOptions result;
        result.jobStartedHook = [this] { open.wait(false); };
        result.jobFinishedHook = [this] { posted.count_down(); };
        return result;
    }
    // Declare after the app so even a failed assertion releases workers
    // before ~Dispatcher joins them.
    struct Hold {
        PendingJobs& jobs;
        ~Hold() { release(); }
        void release() {
            jobs.open.store(true);
            jobs.open.notify_all();
        }
        void finish() {
            release();
            jobs.posted.wait();
        }
    };
};
}  // namespace music_fixture
