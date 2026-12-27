// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The song as it is heard behind the transport (docs/specs/realtime.md).
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>

#include "supple/base/rt.h"
#include "supple/engine/transport.h"

namespace supple::engine::detail {

// A unity plan's loop passes, for what runs some frames behind the transport because it waits for
// another's latency, or ahead of it because of its own (a take chain's input). When the transport
// has gone back to the loop's start, what is behind still has the last frames of the pass before
// to play, and what is ahead was there before it. So each goes through the loop's end and begins
// the next pass where it gets there itself. On a playrate plan the PlayrateTimeline does this.
class LoopFold {
  public:
    // The transport goes on from `pos` in `loop`. (Past its end it never wraps.)
    void within(const LoopRange& loop, std::int64_t pos) SUPPLE_RT {
        const bool comes = loop.active() && pos < loop.end;
        next_ = comes ? loop.start : 0;
        until_ = comes ? loop.end : kNever;
    }
    // The transport has gone back to `start` from `length` after it. A loop that was changed since
    // it wrapped last leaves what is behind the passes of the one before.
    void wrapped(std::int64_t start, std::int64_t length) SUPPLE_RT {
        if (count_ > 0 && wraps_[0].start == start && wraps_[0].length == length) {
            ++wraps_[0].passes;
            return;
        }
        count_ = std::min(count_ + 1, wraps_.size());
        std::copy_backward(wraps_.begin(), wraps_.begin() + static_cast<std::ptrdiff_t>(count_) - 1,
                           wraps_.begin() + static_cast<std::ptrdiff_t>(count_));
        wraps_[0] = {start, length, 1};
    }
    // Whether the transport may go back in one more loop: what `sample` hears, the farthest behind
    // it, is of the loops that are kept then.
    bool takes(std::int64_t sample) const SUPPLE_RT {
        if (count_ < wraps_.size()) return true;
        std::int64_t by = 0;
        for (std::size_t i = 0; i + 1 < count_; ++i) by += wraps_[i].passes * wraps_[i].length;
        return sample >= wraps_[count_ - 1].start - by;
    }
    // The plan sample heard at `sample`, the transport's less what this runs behind it.
    std::int64_t song(std::int64_t sample) const SUPPLE_RT { return sample + passAt(sample).by; }
    // The same, without the passes to come.
    std::int64_t behind(std::int64_t sample) const SUPPLE_RT {
        return sample >= until_ ? sample : song(sample);
    }
    // The frames of [sample, sample + n) that are heard in one pass.
    std::uint32_t until(std::int64_t sample, std::uint32_t n) const SUPPLE_RT {
        const std::int64_t rest = passAt(sample).ends - sample;
        return rest < n ? static_cast<std::uint32_t>(rest) : n;
    }
    // The place in the song that the pass after the one at `sample` begins at, if one comes.
    std::optional<std::int64_t> next(std::int64_t sample) const SUPPLE_RT {
        const std::int64_t ends = passAt(sample).ends;
        return ends < kNever ? std::optional(song(ends)) : std::nullopt;
    }
    // Whether a new pass begins with `sample`.
    bool begins(std::int64_t sample) const SUPPLE_RT { return passAt(sample).begins == sample; }
    // Whether nothing goes back between the two.
    bool together(std::int64_t a, std::int64_t b) const SUPPLE_RT {
        return passAt(a).begins == passAt(b).begins;
    }
    // Calls run(from, to, how far after `sample` that is) with the song samples heard in the `n`
    // frames from `sample` on, a pass at a time, until it returns true. (Behind a whole pass to
    // come all are the same.)
    template <class Run>
    void eachPass(std::int64_t sample, std::int64_t n, Run&& run) const SUPPLE_RT {
        for (std::int64_t walked = 0; walked < n;) {
            const std::int64_t at = sample + walked;
            const Pass pass = passAt(at);
            const std::int64_t here = std::min(n - walked, pass.ends - at);
            if (run(at + pass.by, at + pass.by + here, walked)) return;
            if (at >= until_ && here == until_ - next_) return;
            walked += here;
        }
    }
    // Whether what is heard in the `n` frames from `sample` on meets [from, to) of the song.
    bool meets(std::int64_t sample, std::int64_t n, std::int64_t from,
               std::int64_t to) const SUPPLE_RT {
        bool met = false;
        eachPass(sample, n, [&](std::int64_t at, std::int64_t stop, std::int64_t) SUPPLE_RT {
            return met = at < to && stop > from;
        });
        return met;
    }

  private:
    // The song is `by` later in it than the samples from `begins` to `ends`.
    struct Pass {
        std::int64_t by, begins, ends;
    };
    Pass passAt(std::int64_t sample) const SUPPLE_RT {
        if (sample >= until_) {
            const std::int64_t length = until_ - next_;
            const std::int64_t by = (sample - next_) / length * length;
            return {-by, next_ + by, until_ + by};
        }
        Pass at{0, -kNever, until_};
        for (std::size_t i = 0; i < count_; ++i) {
            const Wrap& w = wraps_[i];
            const std::int64_t begins = w.start - at.by;
            if (sample >= begins) {
                at.begins = begins;
                return at;
            }
            const std::int64_t back =
                std::min(w.passes, (begins - sample + w.length - 1) / w.length);
            at.by += back * w.length;
            at.ends = begins - (back - 1) * w.length;
            if (back < w.passes) {
                at.begins = at.ends - w.length;
                return at;
            }
        }
        return at;  // before the first pass there is what the song has before the loop
    }
    static constexpr std::int64_t kNever = std::numeric_limits<std::int64_t>::max() / 2;
    // The transport went back that often to `start` from `length` after it.
    struct Wrap {
        std::int64_t start, length, passes;
    };
    // The latest first. A change of the loop that would need more begins an epoch (takes).
    std::array<Wrap, 64> wraps_{};
    std::size_t count_ = 0;
    std::int64_t next_ = 0, until_ = kNever;  // the loop the transport is in
};

}  // namespace supple::engine::detail
