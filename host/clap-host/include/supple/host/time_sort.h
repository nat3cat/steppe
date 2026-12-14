// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Deterministic, allocation-free stable time-order sort for audio-path event buffers.
#pragma once

#include <algorithm>
#include <cstddef>
#include <functional>
#include <span>
#include <type_traits>
#include <utility>
#include "supple/base/rt.h"

namespace supple::host {

// Runs this long are insertion-sorted in place before any merge, so buffers no
// longer than this never touch scratch.
inline constexpr std::size_t kTimeSortSmallRun = 16;

namespace detail {

// Binary insertion: each out-of-order item rotates into place after its ties.
template <class T, class Less>
void insertionSort(T* first, T* last, const Less& less) SUPPLE_RT {
    for (T* i = first + 1; i < last; ++i)
        if (less(*i, i[-1])) std::rotate(std::upper_bound(first, i, *i, less), i, i + 1);
}

// Stable merge of sorted [first, mid) and [mid, last) without a buffer: cut the
// longer side at its middle, find the matching cut in the other, rotate the
// pieces between, then recurse into the smaller half and loop on the larger.
// Each recursion at most halves the range, so the depth stays below log2(n).
// O(n log n) moves per merge; cuts stay in range whatever `less` answers.
template <class T, class Less>
void mergeInPlace(T* first, T* mid, T* last, const Less& less) SUPPLE_RT {
    while (first != mid && mid != last && less(*mid, mid[-1])) {
        T* cut1 = first + (mid - first) / 2;
        T* cut2 = mid + (last - mid) / 2;
        if (mid - first >= last - mid)
            cut2 = std::lower_bound(mid, last, *cut1, less);
        else
            cut1 = std::upper_bound(first, mid, *cut2, less);
        T* const split = std::rotate(cut1, mid, cut2);
        if (split - first <= last - split) {
            mergeInPlace(first, cut1, split, less);
            first = split;
            mid = cut2;
        } else {
            mergeInPlace(split, cut2, last, less);
            last = split;
            mid = cut1;
        }
    }
}

}  // namespace detail

// Stable sort of `items` by ascending `key(item)`: equal keys keep input order.
// Ordered input costs one linear pass and no moves. Otherwise runs of
// kTimeSortSmallRun are insertion-sorted and merged bottom-up: through
// `scratch` in O(n log n) when it holds items.size() elements clear of
// `items`, else in place in O(n log^2 n) (scratch empty, short or aliased).
// No allocation, locks or logging; recursion depth below log2(n).
template <class T, class Key>
void stableTimeSort(std::span<T> items, std::span<T> scratch, Key&& key) SUPPLE_RT {
    static_assert(std::is_trivially_copyable_v<T>, "time sorts move plain event records");
    const auto less = [&key](const T& a, const T& b) SUPPLE_RT { return key(a) < key(b); };
    T* const data = items.data();
    const std::size_t n = items.size();
    if (std::is_sorted(data, data + n, less)) return;
    for (std::size_t lo = 0; lo < n; lo += kTimeSortSmallRun)
        detail::insertionSort(data + lo, data + std::min(lo + kTimeSortSmallRun, n), less);

    T* src = data;
    T* dst = scratch.data();
    const std::less<const T*> before{};
    const bool buffered = scratch.size() >= n && !(before(dst, data + n) && before(data, dst + n));
    for (std::size_t width = kTimeSortSmallRun; width < n; width *= 2) {
        for (std::size_t lo = 0; lo < n; lo += 2 * width) {
            T* const mid = src + std::min(lo + width, n);
            T* const end = src + std::min(lo + 2 * width, n);
            if (buffered)
                std::merge(src + lo, mid, mid, end, dst + lo, less);
            else
                detail::mergeInPlace(src + lo, mid, end, less);
        }
        if (buffered) std::swap(src, dst);
    }
    if (src != data) std::copy(src, src + n, data);
}

}  // namespace supple::host
