// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include "supple/base/rt.h"

namespace supple::engine::detail {

// Items that wait for their time, the earliest first and as pushed at a tie. Fixed capacity.
template <class T, std::size_t Capacity>
class TimedQueue {
  public:
    bool push(std::int64_t at, const T& item) SUPPLE_RT {
        if (count_ == Capacity) return false;
        entries_[count_++] = {at, order_++, item};
        std::push_heap(entries_.begin(), end(), later);
        return true;
    }
    // The next one due before `limit`.
    bool pop(std::int64_t limit, std::int64_t& at, T& item) SUPPLE_RT {
        if (!count_ || entries_[0].at >= limit) return false;
        std::pop_heap(entries_.begin(), end(), later);
        const Entry& entry = entries_[--count_];
        at = entry.at;
        item = entry.item;
        return true;
    }
    template <class Keep>
    void keepIf(Keep&& keep) SUPPLE_RT {
        std::size_t kept = 0;
        for (std::size_t i = 0; i < count_; ++i)
            if (keep(entries_[i].item)) entries_[kept++] = entries_[i];
        if (kept == count_) return;
        count_ = kept;
        std::make_heap(entries_.begin(), end(), later);
    }
    void clear() SUPPLE_RT { count_ = 0; }

  private:
    struct Entry {
        std::int64_t at = 0;
        std::uint64_t order = 0;
        T item;
    };
    static bool later(const Entry& a, const Entry& b) SUPPLE_RT {
        return a.at > b.at || (a.at == b.at && a.order > b.order);
    }
    auto end() SUPPLE_RT { return entries_.begin() + static_cast<std::ptrdiff_t>(count_); }
    std::array<Entry, Capacity> entries_{};
    std::size_t count_ = 0;
    std::uint64_t order_ = 0;
};

}  // namespace supple::engine::detail
