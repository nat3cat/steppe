// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The audio thread of one activation, and the shared memory it takes the host's commands and
// blocks from.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <thread>

#include "../src/bridge_memory.h"
#include "../src/bridge_messages.h"
#include "../src/bridge_signals.h"
#include "supple/base/main_thread_wake.h"
#include "supple/host/instance.h"

namespace supple::host::bridge {

class AudioThread {
  public:
    // Maps `memory`, which the caller keeps, and checks that it is what the request says. On
    // Windows the request's events are owned by the result, or closed.
    static Result<std::unique_ptr<AudioThread>> open(const msg::Activate& how, Resource memory);
    ~AudioThread();
    AudioThread(const AudioThread&) = delete;
    AudioThread& operator=(const AudioThread&) = delete;

    bool keyActive() const { return header_->keyActive != 0; }
    // `lifecycle` keeps commands other than a block apart from the main thread's servicing,
    // which may restart the plug-in; a block runs only between start and stop, when nothing
    // restarts, and takes no lock. `wake` is notified after a command that may leave the main
    // thread something to do.
    void start(Instance& instance, std::mutex& lifecycle, MainThreadWake& wake);
    void stop();

  private:
    AudioThread() = default;
    // Serves the commands after request number `last`, which the host had reached when it was
    // still waiting for the activation's answer: one it sends right after that is never taken
    // for one already served, however late the thread starts.
    void serve(std::uint32_t last, Instance& instance, std::mutex& lifecycle, MainThreadWake& wake);
    bool process(Instance& instance);

    void* map_ = nullptr;
    std::size_t size_ = 0;
    Header* header_ = nullptr;
    SharedSignals signals_;
    Layout layout_{0, 0, 0};
    double rate_ = 0;
    std::atomic<bool> quit_{false};
    std::thread thread_;
};

}  // namespace supple::host::bridge
