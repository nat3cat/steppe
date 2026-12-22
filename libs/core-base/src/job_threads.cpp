// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
#include "supple/base/job_threads.h"

#include <algorithm>
#include <utility>

namespace supple {

void JobThreads::start(std::function<void(StopToken)> work) {
    reap();
    auto done = std::make_shared<std::atomic<bool>>(false);
    threads_.push_back(
        {JoiningThread([work = std::move(work), finished = finished_, done](StopToken stop) {
             work(std::move(stop));
             done->store(true, std::memory_order_release);
             if (finished) finished();
         }),
         done});
}

void JobThreads::reap() {
    std::erase_if(threads_,
                  [](const Thread& t) { return t.done->load(std::memory_order_acquire); });
}

void JobThreads::stop() {
    for (auto& t : threads_) t.thread.request_stop();
    threads_.clear();
}

std::size_t JobThreads::running() const {
    return static_cast<std::size_t>(
        std::count_if(threads_.begin(), threads_.end(),
                      [](const Thread& t) { return !t.done->load(std::memory_order_acquire); }));
}

}  // namespace supple
