// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The class an instance's audio thread runs a command in (ADR-0026, ADR-0081).
#pragma once

#include <cstdint>

#include "supple/base/thread.h"

namespace supple::host::bridge {

// What the host asked for, as the header carries it.
struct AudioClass {
    std::uint32_t kind = 0;  // 0: none yet, 1: background, 2: live
    ThreadPolicy background, live;
    std::uint32_t periodNs = 0;  // live: the device period (0: unknown)
    bool operator==(const AudioClass&) const = default;
};

ThreadPolicy policyFrom(std::uint32_t kind, std::uint32_t priority);

// The calling thread (an instance's audio thread) takes `want`; false when it
// was refused, the thread then keeping what it could. The live class is the
// callback's: on Linux its policy and priority; on macOS a time-constraint
// policy for the device period, or without one a block of `frames` at the
// activation's `rate` (the device helpers' rule, ADR-0038); on Windows MMCSS
// Pro Audio at critical priority. Setup calls, made only when the class
// changes.
bool takeAudioClass(const AudioClass& want, double rate, std::uint32_t frames);

// The CPU the calling thread runs on, -1 where the platform does not say.
std::int32_t currentCpu();

// The calling thread's class as the platform reports it after taking one.
ThreadPolicy appliedClass();

}  // namespace supple::host::bridge
