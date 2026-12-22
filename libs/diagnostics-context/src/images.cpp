// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "images.h"

#include <atomic>
#include <mutex>

namespace supple::diagctx::detail {
namespace {
// Two lists: a handler reads the one in force while the other is being filled.
struct List {
    std::size_t count;
    Image images[kMaxImages];
};
List gLists[2];
std::atomic<const List*> gCurrent{nullptr};
std::mutex gListing;
}  // namespace

void listImages() noexcept {
    const std::lock_guard lock(gListing);
    List& next = gCurrent.load(std::memory_order_relaxed) == &gLists[0] ? gLists[1] : gLists[0];
    next.count = loadedImages(next.images);
    gCurrent.store(&next, std::memory_order_release);
}

const Image* imageAt(std::uint64_t address) noexcept {
    const List* list = gCurrent.load(std::memory_order_acquire);
    if (!list) return nullptr;
    for (std::size_t i = 0; i < list->count; ++i)
        if (address >= list->images[i].start && address < list->images[i].end)
            return &list->images[i];
    return nullptr;
}

}  // namespace supple::diagctx::detail
