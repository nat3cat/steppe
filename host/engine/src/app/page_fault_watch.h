// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <cstdint>
#include <optional>
#include <vector>
#include "supple/base/thread.h"
#include "supple/engine/engine_status.h"

namespace supple::engine::detail {
// Page faults since an engine started: of its deadline threads on Linux, each from when it was
// first seen, and of the whole process elsewhere. Main thread.
class PageFaultWatch {
  public:
    void start(Engine& engine);
    void stop();
    void note(Engine& engine);  // threads that appeared since
    // "none" before start().
    EngineStatus::AudioPageFaults read();

  private:
    struct Thread {
        std::int64_t id = 0;
        PageFaults base, last;
    };
    std::vector<Thread> threads_;
    std::optional<PageFaults> processBase_;
};
}  // namespace supple::engine::detail
