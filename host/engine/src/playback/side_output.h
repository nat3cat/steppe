// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Where the callback adds what plays beside the project, the clicks and an audition: the
// device channels of the main master, so that it is heard where the project is.
#pragma once

#include <cstddef>
#include <cstdint>

#include "supple/base/rt.h"

namespace supple::engine::detail {

// 0-based device channels; right < 0 plays (L+R)/2 on `left`, as a master's do.
struct SideChannels {
    int left = 0, right = 1;

    // These, where the device has one of them at least; else its first two.
    SideChannels on(std::uint32_t deviceOutputs) const SUPPLE_RT {
        const auto has = [&](int c) SUPPLE_RT {
            return c >= 0 && static_cast<std::uint32_t>(c) < deviceOutputs;
        };
        return has(left) || has(right) ? *this : SideChannels{};
    }
};

// A stereo pair of a device block to add to. A channel the device does not have is null.
class SideOutput {
  public:
    SideOutput(SideChannels channels, float* const* out, std::uint32_t deviceOutputs) SUPPLE_RT
        : mono_(channels.right < 0) {
        const auto at = [&](int c) SUPPLE_RT -> float* {
            return c >= 0 && static_cast<std::uint32_t>(c) < deviceOutputs ? out[c] : nullptr;
        };
        left_ = at(channels.left);
        right_ = at(channels.right);
    }
    SideOutput from(std::uint32_t frame) const SUPPLE_RT {
        SideOutput later = *this;
        if (left_) later.left_ += frame;
        if (right_) later.right_ += frame;
        return later;
    }
    void add(std::size_t i, float left, float right) const SUPPLE_RT {
        if (left_) left_[i] += mono_ ? 0.5f * (left + right) : left;
        if (right_) right_[i] += right;
    }

  private:
    float* left_ = nullptr;
    float* right_ = nullptr;
    bool mono_ = false;
};

}  // namespace supple::engine::detail
