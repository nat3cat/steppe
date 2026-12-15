// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include <pthread.h>
#include <sched.h>

#include <functional>
#include <string>

#include "supple/engine/realtime.h"

namespace supple::engine::detail {

// All of these operations run on the control thread. Tests supply a small
// synthetic sysfs and simulate refusals, including a restricted readback.
struct CpuAccess {
    std::function<std::string(const std::string&)> read;
    std::function<bool(pthread_t, cpu_set_t&)> get;
    std::function<bool(pthread_t, const cpu_set_t&)> set;
    static const CpuAccess& system();
};

class JackPlacement {
  public:
    Result<CpuPlacement> apply(const LiveThreads&, const CpuAccess& = CpuAccess::system());
    void restore(pthread_t current, const CpuAccess& = CpuAccess::system());

  private:
    // Helpers exit when the engine stops. JACK owns the callback thread.
    pthread_t callback_{};
    cpu_set_t before_{}, applied_{};
};

}  // namespace supple::engine::detail
