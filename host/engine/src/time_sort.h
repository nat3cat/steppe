// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Deterministic, allocation-free stable time-order sort for audio-path event buffers.
#pragma once

#include <algorithm>
#include <cstddef>
#include <span>
#include <utility>
#include "supple/base/rt.h"

namespace supple::engine::detail {

// Stable sort of `items` by ascending `key(item)` using caller-owned preallocated
// `scratch` (size >= items.size(); falls back to in-place stable insertion sort
// without allocating if smaller).
//
// Complexity: O(n) with zero element moves when already ordered; O(n log n)
// worst case via small-run insertion sort + bottom-up stable merge. Stack usage
// is O(1). Equal keys strictly preserve input order.
//
// Reusable for any time-stamped audio-path event type (e.g. host::Event with
// `[](const host::Event& e) noexcept SUPPLE_RT { return e.time; }` and a
// preallocated scratch buffer).
template <class T, class Key>
void stableTimeSort(std::span<T> items, std::span<T> scratch, Key&& key) SUPPLE_RT {
    const std::size_t count = items.size();
    if (count < 2) return;
    T* const data = items.data();
    bool ordered = true;
    for (std::size_t i = 1; i < count; ++i) {
        if (key(data[i]) < key(data[i - 1])) {
            ordered = false;
            break;
        }
    }
    if (ordered) return;

    auto insertionSort = [&](std::size_t first, std::size_t last) SUPPLE_RT {
        for (std::size_t i = first + 1; i < last; ++i) {
            if (!(key(data[i]) < key(data[i - 1]))) continue;
            T value = std::move(data[i]);
            const auto valueKey = key(value);
            std::size_t j = i;
            do {
                data[j] = std::move(data[j - 1]);
                --j;
            } while (j > first && valueKey < key(data[j - 1]));
            data[j] = std::move(value);
        }
    };

    constexpr std::size_t kRun = 16;
    if (count <= kRun || scratch.size() < count) {
        insertionSort(0, count);
        return;
    }

    for (std::size_t start = 0; start < count; start += kRun)
        insertionSort(start, std::min(start + kRun, count));

    T* src = data;
    T* dst = scratch.data();
    for (std::size_t width = kRun; width < count;) {
        for (std::size_t left = 0; left < count;) {
            const std::size_t mid = count - left > width ? left + width : count;
            const std::size_t right = count - mid > width ? mid + width : count;
            if (mid == right || !(key(src[mid]) < key(src[mid - 1]))) {
                std::move(src + left, src + right, dst + left);
            } else {
                std::size_t i = left, j = mid, out = left;
                while (i < mid && j < right) {
                    if (key(src[j]) < key(src[i]))
                        dst[out++] = std::move(src[j++]);
                    else
                        dst[out++] = std::move(src[i++]);
                }
                if (i < mid)
                    std::move(src + i, src + mid, dst + out);
                else if (j < right)
                    std::move(src + j, src + right, dst + out);
            }
            left = right;
        }
        std::swap(src, dst);
        if (width >= count - width) break;
        width *= 2;
    }
    if (src != data) std::move(src, src + count, data);
}

template <class T>
void stableFrameSort(std::span<T> items, std::span<T> scratch) SUPPLE_RT {
    stableTimeSort(items, scratch, [](const T& event) noexcept SUPPLE_RT { return event.frame; });
}

}  // namespace supple::engine::detail
