// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
// Background jobs, each on a thread of its own that can be asked to stop.
#pragma once

#include <atomic>
#include <cstddef>
#include <functional>
#include <memory>
#include <vector>

#include "supple/base/stop.h"

namespace supple {

// Called from the thread that owns it. Destroying it is stop().
class JobThreads {
  public:
    // `finished` runs on a job's thread once running() no longer counts the job: the moment to have
    // the owner call reap().
    explicit JobThreads(std::function<void()> finished = {}) : finished_(std::move(finished)) {}

    void start(std::function<void(StopToken)> work);
    // Lets go of the threads whose work is done. start() does too.
    void reap();
    // Asks every job to stop, then waits for them.
    void stop();
    // Jobs whose work is not done; threads not let go of yet.
    std::size_t running() const;
    std::size_t size() const { return threads_.size(); }

  private:
    struct Thread {
        JoiningThread thread;
        std::shared_ptr<std::atomic<bool>> done;
    };
    std::function<void()> finished_;
    std::vector<Thread> threads_;
};

}  // namespace supple
