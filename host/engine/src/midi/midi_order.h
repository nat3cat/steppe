// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numeric>
#include <span>
#include <utility>
#include <vector>
#include "midi/midi_message.h"
#include "playback/time_sort.h"
#include "supple/base/rt.h"

namespace supple::engine::detail {

// Matches stableTimeSort's small-run threshold: buffers no larger than this
// sort in-place without touching scratch, so small tracks need no extra buffer.
inline constexpr std::size_t kEventSortInlineLimit = kTimeSortSmallRun;
// Per-node ceiling for stage-driven sort scratch growth (~3.5 MiB for
// host::Event). Oversized blocks fall back to O(n log^2 n) in-place
// stableTimeSort without allocating on the audio thread.
inline constexpr std::size_t kMaxEventSortScratch = std::size_t{1} << 16;

// Stable time-order sort using caller-owned preallocated `scratch` (may be
// null, empty, undersized, or aliased to `items`). Zero allocations on the
// audio path: uses O(n log n) merge when `scratch` is distinct and has room,
// else falls back to in-place stableTimeSort.
template <class T, class Key>
void stableTimeSortWithScratch(std::vector<T>& items, std::vector<T>* scratch,
                               Key&& key) SUPPLE_RT {
    const std::size_t count = items.size();
    if (count < 2) return;
    std::span<T> buf;
    if (count > kEventSortInlineLimit && scratch && scratch != &items &&
        scratch->capacity() >= count) {
        if (scratch->size() < count) scratch->resize(count);
        buf = std::span<T>(scratch->data(), count);
    }
    stableTimeSort(std::span<T>(items), buf, std::forward<Key>(key));
}

inline bool validNoteOnAddress(std::int16_t port, std::int16_t channel, std::int16_t key,
                               std::int32_t noteId) noexcept SUPPLE_RT {
    return port >= 0 && channel >= 0 && channel <= 15 && key >= 0 && key <= 127 && noteId >= -1;
}

// NoteOff / NoteChoke / NoteEnd address: -1 is the only valid wildcard.
inline bool validNoteEndAddress(std::int16_t port, std::int16_t channel, std::int16_t key,
                                std::int32_t noteId) noexcept SUPPLE_RT {
    return port >= -1 && channel >= -1 && channel <= 15 && key >= -1 && key <= 127 && noteId >= -1;
}

// Where an event stands among those of its frame: releases, what a start in the middle sends in
// that order (chasedMark), controllers, onsets.
inline constexpr int kReleaseRank = 0, kOnsetRank = std::numeric_limits<int>::max(),
                     kControllerRank = kOnsetRank - 1;
inline int chasedRank(std::uint32_t mark) SUPPLE_RT {
    return static_cast<int>(std::min<std::uint32_t>(mark, kControllerRank - 1));
}

// Prepared scratch keeps sorting allocation-free. Releases normally precede
// onsets, except when that would reverse a voice's own chronology at a frame
// (late events and playrate compression can put an entire note at one frame).
struct MidiOrder {
    std::vector<std::size_t> indices;
    std::vector<std::uint8_t> chronological;
    void prepare(std::size_t events, std::uint32_t frames) {
        indices.reserve(events);
        chronological.resize(frames);
    }
    template <class T, class Time, class Address, class Rank>
    void sort(std::vector<T>& events, std::vector<T>& scratch, Time time, Address address,
              Rank rank) SUPPLE_RT {
        const std::size_t count = events.size();
        if (count < 2) return;
        // Guard against oversized or aliased scratch so the audio path never
        // allocates or corrupts buffers.
        if (&scratch == &events || count > indices.capacity() || count > scratch.capacity()) {
            stableTimeSort(std::span<T>(events), std::span<T>{},
                           [&](const T& event) SUPPLE_RT { return time(event); });
            return;
        }
        indices.resize(count);
        std::iota(indices.begin(), indices.end(), 0);
        std::fill(chronological.begin(), chronological.end(), 0);
        // Only a voice's release after its own onset at one frame marks that
        // frame chronological: a block without both kinds skips the pass.
        bool onsets = false, releases = false;
        for (const auto& event : events) {
            onsets = onsets || rank(event) == kOnsetRank;
            releases = releases || rank(event) == kReleaseRank;
        }
        if (onsets && releases) {
            std::sort(indices.begin(), indices.end(), [&](auto a, auto b) {
                if (address(events[a]) != address(events[b]))
                    return address(events[a]) < address(events[b]);
                if (time(events[a]) != time(events[b])) return time(events[a]) < time(events[b]);
                return a < b;
            });
            auto previous = count;
            bool onset = false;
            for (auto i : indices) {
                const auto frame = time(events[i]);
                if (previous == count || time(events[previous]) != frame ||
                    address(events[previous]) != address(events[i]))
                    onset = false;
                if (rank(events[i]) == kOnsetRank)
                    onset = true;
                else if (rank(events[i]) == kReleaseRank && onset && frame < chronological.size())
                    chronological[frame] = 1;
                previous = i;
            }
        }
        std::sort(indices.begin(), indices.end(), [&](auto a, auto b) {
            const auto frame = time(events[a]);
            if (frame != time(events[b])) return frame < time(events[b]);
            if (frame < chronological.size() && chronological[frame]) return a < b;
            if (rank(events[a]) != rank(events[b])) return rank(events[a]) < rank(events[b]);
            if (address(events[a]) != address(events[b]))
                return address(events[a]) < address(events[b]);
            return a < b;
        });
        if (std::is_sorted(indices.begin(), indices.end())) return;  // already in order
        scratch.resize(count);
        for (std::size_t i = 0; i < count; ++i) scratch[i] = std::move(events[indices[i]]);
        // Preserve larger shared scratch capacity on the node.
        if (scratch.capacity() == events.capacity())
            events.swap(scratch);
        else
            std::move(scratch.begin(), scratch.begin() + static_cast<std::ptrdiff_t>(count),
                      events.begin());
    }
};
}  // namespace supple::engine::detail
