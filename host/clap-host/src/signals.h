// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Internal: how an instance's backend, and through it the plug-in, gets the host's attention.
#pragma once

#include <atomic>
#include <cstdint>
#include <thread>

#include "supple/base/main_thread_wake.h"
#include "supple/base/rt.h"

namespace supple::host {

// Two bells, each rung from any thread and wired to nothing until the host asks. The instance
// owns them and they outlive its backend, so a plug-in may ring until its last call returns.
class Signals {
  public:
    // Main thread. The wake must outlive every callback thread of the plug-in.
    void setMain(MainThreadWake* wake) { main_.store(wake, std::memory_order_release); }
    void notifyMain() noexcept SUPPLE_RT {
        if (auto* wake = main_.load(std::memory_order_acquire)) wake->notify();
    }

    // Main thread: the executor's futex word, or null. Returns once no ringer still holds the
    // previous word, which may then be destroyed.
    void setAudio(std::atomic<std::uint32_t>* word) {
        if (audio_.load() == word) return;
        audio_.store(nullptr);
        // Seq-cst store and load here and in notifyAudio(): either we see its claim, or it sees
        // null. A ringer never waits.
        while (ringing_.load() != 0) std::this_thread::yield();
        audio_.store(word);
    }
    void notifyAudio() SUPPLE_RT {
        ringing_.fetch_add(1);
        if (auto* word = audio_.load()) {
            word->fetch_add(1, std::memory_order_release);
            rt::wake(*word);
        }
        ringing_.fetch_sub(1, std::memory_order_release);
    }

  private:
    std::atomic<MainThreadWake*> main_{nullptr};
    std::atomic<std::atomic<std::uint32_t>*> audio_{nullptr};
    std::atomic<std::uint32_t> ringing_{0};
};

}  // namespace supple::host
