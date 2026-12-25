// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Internal: the control plane's frames between a host and its bridge.
//
// POSIX: a socketpair, [u32 size][u32 op/status][u32 instance][payload] with SCM_RIGHTS
// resources. Windows: an overlapped pipe; an additional u64 recipient-owned handle follows the
// prefix.
#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "bridge_platform.h"
#include "supple/base/result.h"

namespace supple::host::bridge {

inline constexpr int kControlFd = 3;  // the bridge's end of the socketpair
// What a project file may be: samplers and convolvers put their samples into their state.
inline constexpr std::uint32_t kMaxMessage = 1u << 30;
// What one deadline covers. A frame takes as long as its size needs, so a large state is not taken
// for a peer that hangs.
inline constexpr std::size_t kFramePart = std::size_t{16} << 20;

using Deadline = std::chrono::steady_clock::time_point;
inline Deadline deadlineAfter(int timeoutMs) {
    return timeoutMs < 0 ? Deadline::max()
                         : std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
}

enum class ReplyStatus : std::uint32_t { Ok = 0, Error = 1 };

// Writes one whole frame ([u32 size][u32 head][u32 instance][payload]) with an optional
// file descriptor; reads one (size-checked). `timeoutMs` is for each part of kFramePart, the
// wait for the first included. False when the peer is gone or late, so whoever sends checks
// the size first (tooLarge()): a payload above kMaxMessage is the sender's mistake.
bool sendFrame(Control socket, std::uint32_t head, std::uint32_t instance,
               const std::vector<std::uint8_t>& payload, Resource fd = noResource,
               int timeoutMs = -1);
bool recvFrame(Control socket, std::uint32_t& head, std::uint32_t& instance,
               std::vector<std::uint8_t>& payload, Resource* fd = nullptr, int timeoutMs = -1,
               int* descriptorCount = nullptr);
// Why `payload` is not sent: it is above `most`. The peer is told nothing and lives on.
std::optional<Error> tooLarge(const std::vector<std::uint8_t>& payload, std::size_t most);

}  // namespace supple::host::bridge
