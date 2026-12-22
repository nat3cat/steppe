// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Internal: the control plane's frames between a host and its bridge.
//
// POSIX: a socketpair, [u32 size][u32 op/status][u32 instance][payload] with SCM_RIGHTS
// resources. Windows: an overlapped pipe; an additional u64 recipient-owned handle follows the
// prefix.
#pragma once

#include <chrono>
#include <cstdint>
#include <vector>

#include "bridge_platform.h"

namespace supple::host::bridge {

inline constexpr int kControlFd = 3;  // the bridge's end of the socketpair
inline constexpr std::uint32_t kMaxMessage = 64u << 20;

using Deadline = std::chrono::steady_clock::time_point;
inline Deadline deadlineAfter(int timeoutMs) {
    return timeoutMs < 0 ? Deadline::max()
                         : std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
}

enum class ReplyStatus : std::uint32_t { Ok = 0, Error = 1 };

// Writes one whole frame ([u32 size][u32 head][u32 instance][payload]) with an optional
// file descriptor; reads one (size-checked). False when the peer is gone.
bool sendFrame(Control socket, std::uint32_t head, std::uint32_t instance,
               const std::vector<std::uint8_t>& payload, Resource fd = noResource,
               Deadline deadline = Deadline::max());
bool recvFrame(Control socket, std::uint32_t& head, std::uint32_t& instance,
               std::vector<std::uint8_t>& payload, Resource* fd = nullptr, int timeoutMs = -1,
               int* descriptorCount = nullptr);
bool recvFrameUntil(Control socket, std::uint32_t& head, std::uint32_t& instance,
                    std::vector<std::uint8_t>& payload, Resource* fd, Deadline deadline,
                    int* descriptorCount = nullptr);

}  // namespace supple::host::bridge
