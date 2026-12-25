// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Holds an app's workers before they begin, so that a test can act while one runs.
#pragma once

#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>

namespace engine_fixture {

class JobGate {
  public:
    ~JobGate() { open(); }
    // AppOptions::jobStartedHook. A held worker counts as running.
    std::function<void()> hook() const {
        return [state = state_] {
            std::unique_lock lock(state->mutex);
            if (!state->closed) return;
            ++state->held;
            state->changed.notify_all();
            state->changed.wait(lock, [&] { return !state->closed; });
        };
    }
    void close() const { set(true); }
    void open() const { set(false); }
    void awaitHeld(int workers = 1) const {
        std::unique_lock lock(state_->mutex);
        state_->changed.wait(lock, [&] { return state_->held >= workers; });
    }
    // Runs `act` while the worker starts to go on: for what has to wait for it.
    void openDuring(const std::function<void()>& act) const {
        std::thread opener([this] { open(); });
        act();
        opener.join();
    }

  private:
    struct State {
        std::mutex mutex;
        std::condition_variable changed;
        bool closed = false;
        int held = 0;  // since it was closed
    };
    void set(bool closed) const {
        std::lock_guard lock(state_->mutex);
        state_->closed = closed;
        if (closed) state_->held = 0;
        state_->changed.notify_all();
    }
    std::shared_ptr<State> state_ = std::make_shared<State>();
};

}  // namespace engine_fixture
