// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <utility>
#include "supple/base/stop.h"

namespace supple::engine {
// One worker thread with one replaceable request and one finished result: a newer request or
// cancel() overtakes the one it works on, whose result is then dropped. For work the model thread
// asks for and picks up later, where only the latest answer matters.
template <class Request, class Result>
class LatestJob {
  public:
    // Runs on the worker. `cancelled` says that the request was overtaken; work that polls it can
    // stop early, with any result.
    using Work = std::function<Result(const Request&, const std::function<bool()>& cancelled)>;
    struct Done {
        std::uint64_t generation = 0;
        Result result;
    };
    // `wake` is called on the worker after each result that take() can return.
    LatestJob(std::function<void()> wake, Work work)
        : wake_(std::move(wake)), work_(std::move(work)), worker_([this](StopToken) { run(); }) {}
    ~LatestJob() {
        {
            std::lock_guard lock(mutex_);
            stopping_ = true;
            ++generation_;
        }
        changed_.notify_one();
        worker_.join();
    }
    LatestJob(const LatestJob&) = delete;
    LatestJob& operator=(const LatestJob&) = delete;

    // Returns the request's generation, which its Done carries.
    std::uint64_t request(Request r) {
        std::lock_guard lock(mutex_);
        const auto generation = ++generation_;
        request_.emplace(std::move(r), generation);
        done_.reset();
        changed_.notify_one();
        return generation;
    }
    void cancel() {
        std::lock_guard lock(mutex_);
        overtake();
    }
    // Before files the work may be reading are moved or removed: cancels, and returns when the
    // worker is not working. It starts nothing until resume(); the caller requests again.
    void pause() {
        std::unique_lock lock(mutex_);
        paused_ = true;
        overtake();
        idle_.wait(lock, [&] { return !busy_; });
    }
    void resume() {
        {
            std::lock_guard lock(mutex_);
            paused_ = false;
        }
        changed_.notify_one();
    }
    std::optional<Done> take() {
        std::lock_guard lock(mutex_);
        return std::exchange(done_, std::nullopt);
    }
    // Waits for the answer to the request made last: `mostMs` at the longest, or, when that is
    // negative, as long as it takes. Whether take() has it.
    bool wait(double mostMs) {
        std::unique_lock lock(mutex_);
        const auto there = [&] { return done_.has_value(); };
        if (mostMs < 0)
            idle_.wait(lock, there);
        else
            idle_.wait_for(lock, std::chrono::duration<double, std::milli>(mostMs), there);
        return there();
    }
    // Requests that were overtaken while the worker was on them.
    std::uint64_t discarded() const { return discarded_.load(std::memory_order_acquire); }

  private:
    void overtake() {
        ++generation_;
        request_.reset();
        done_.reset();
    }
    void run() {
        for (;;) {
            std::optional<std::pair<Request, std::uint64_t>> request;
            {
                std::unique_lock lock(mutex_);
                changed_.wait(lock, [&] { return stopping_ || (request_ && !paused_); });
                if (stopping_) return;
                request = std::exchange(request_, std::nullopt);
                busy_ = true;
            }
            const auto generation = request->second;
            Result result = work_(request->first, [&] { return generation_.load() != generation; });
            {
                std::lock_guard lock(mutex_);
                busy_ = false;
                const bool overtaken = generation_.load() != generation;
                if (!overtaken) done_.emplace(Done{generation, std::move(result)});
                idle_.notify_all();
                if (stopping_) return;
                if (overtaken) {
                    discarded_.fetch_add(1, std::memory_order_release);
                    continue;
                }
            }
            wake_();
        }
    }
    std::function<void()> wake_;
    Work work_;
    std::mutex mutex_;
    std::condition_variable changed_, idle_;
    bool stopping_ = false, paused_ = false, busy_ = false;
    std::atomic<std::uint64_t> generation_{0}, discarded_{0};
    std::optional<std::pair<Request, std::uint64_t>> request_;
    std::optional<Done> done_;
    JoiningThread worker_;
};
}  // namespace supple::engine
