// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Internal: whether someone set a level, or the song moved it. Not a public interface.
#pragma once

#include <bit>
#include <cstdint>

#include "playback/pan.h"
#include "supple/base/rt.h"

namespace supple::engine::detail {

// All that a level or a pan comes from, but for the song's place in it, as one number. Where it is
// another than in the block before, someone has changed it: the step there is none of the song's.
class LevelMark {
  public:
    std::uint64_t value() const SUPPLE_RT { return mark_; }
    LevelMark& add(std::uint64_t bits) SUPPLE_RT {
        mark_ = (mark_ ^ bits) * 0x9e3779b97f4a7c15u;
        mark_ ^= mark_ >> 29;
        return *this;
    }
    LevelMark& add(double value) SUPPLE_RT { return add(std::bit_cast<std::uint64_t>(value)); }
    LevelMark& add(const PanSettings& pan) SUPPLE_RT {
        add(pan.pan).add(pan.width).add(pan.left).add(pan.right).add(pan.law.db);
        return add((static_cast<std::uint64_t>(pan.mode) << 1) | (pan.law.boost ? 1u : 0u));
    }

  private:
    std::uint64_t mark_ = 1;
};

}  // namespace supple::engine::detail
