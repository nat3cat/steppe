// SPDX-License-Identifier: MIT
// Copyright (c) 2026 Supple Audio
//
// Buffers: what prepare() sizes, and how a reset copies it.
#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cstring>

#include "runtime.h"
#include "supple/script.h"
#include "supple/script_runtime.h"

namespace supple::script {

namespace {
std::atomic<std::size_t> gBufferAllocations{0};

template <class T>
T* allocateBuffer(int size) {
    if (size <= 0) return nullptr;
    const std::size_t bytes = static_cast<std::size_t>(size) * sizeof(T);
    auto* items = static_cast<T*>(std::calloc(static_cast<std::size_t>(size), sizeof(T)));
    if (!items) return nullptr;
    // calloc's zeros may be fresh pages nothing has written yet, which the
    // first touch faults in. That touch must not be the audio thread's: write
    // each page here (prepare(), or a copy that allocates). volatile, since a
    // store of the zero calloc promised is otherwise dropped. 4 KiB is the
    // smallest page on every platform.
    auto* touch = reinterpret_cast<volatile unsigned char*>(items);
    for (std::size_t i = 0; i < bytes; i += 4096) touch[i] = 0;
    touch[bytes - 1] = 0;
    gBufferAllocations.fetch_add(1, std::memory_order_relaxed);
    return items;
}

void freeBuffer(void* items) {
    if (!items) return;
    std::free(items);
    gBufferAllocations.fetch_sub(1, std::memory_order_relaxed);
}

// Read only on paths that allocate (prepare(), off the audio thread).
thread_local detail::PristineCopy* tPristineCopy = nullptr;

template <class T>
bool allZero(const T* items, int size) {
    // By bytes: -0.0 is not zero here, so a cleared copy is bit-identical.
    const auto* bytes = reinterpret_cast<const unsigned char*>(items);
    const std::size_t n = static_cast<std::size_t>(size) * sizeof(T);
    for (std::size_t i = 0; i < n; ++i)
        if (bytes[i] != 0) return false;
    return true;
}
}  // namespace

detail::Preparing::Preparing(Instance& instance) : scope_(&instance), instance_(instance) {
    instance_.memory = 0;
    instance_.outgrown = &outgrown_;
}
detail::Preparing::~Preparing() {
    instance_.memory = -1;
    instance_.outgrown = nullptr;
    for (void* block : outgrown_) freeBuffer(block);
}

detail::PristineCopy::PristineCopy() : previous_(tPristineCopy) { tPristineCopy = this; }
detail::PristineCopy::~PristineCopy() { tPristineCopy = previous_; }

detail::PristineCopy* detail::pristineCopy() { return tPristineCopy; }

std::size_t detail::bufferAllocations() {
    return gBufferAllocations.load(std::memory_order_relaxed);
}

// A Buffer with a size and no storage is zeros of that size: a prepared
// state kept without its content (detail::PristineCopy).
template <class T>
Buffer<T>& Buffer<T>::operator=(const Buffer& other) {
    if (this == &other) return *this;
    const bool zeros = !other.items_;
    const auto bytes = static_cast<std::size_t>(other.size_) * sizeof(T);
    if (size_ == other.size_ && (items_ || size_ == 0)) {
        // In place, as a restart copies: no allocation.
        if (size_ > 0)
            zeros ? std::memset(items_, 0, bytes) : std::memcpy(items_, other.items_, bytes);
        return *this;
    }
    freeBuffer(items_);
    items_ = nullptr;
    if (tPristineCopy && (zeros || allZero(other.items_, other.size_))) {
        size_ = other.size_;  // kept as its size alone
        tPristineCopy->longest = std::max(tPristineCopy->longest, size_);
        return *this;
    }
    items_ = allocateBuffer<T>(other.size_);  // calloc: zeros already
    size_ = items_ ? other.size_ : 0;
    if (size_ > 0 && !zeros) std::memcpy(items_, other.items_, bytes);
    return *this;
}

template <class T>
Buffer<T>::~Buffer() {
    freeBuffer(items_);
}

template <class T>
void Buffer<T>::resize(int size) {
    // A bound, not a policy: 64 M elements is far beyond any delay or table
    // a plugin needs, and keeps a mistaken size from exhausting memory.
    constexpr int kMax = 1 << 26;
    size = size < 0 ? 0 : (size > kMax ? kMax : size);
    // Counted before the size is compared: a second prepare() resizes to what it already has.
    if (!detail::reserve(static_cast<std::int64_t>(size) * static_cast<std::int64_t>(sizeof(T))))
        return;
    if (size == size_ && (items_ || size == 0)) return;
    T* grown = allocateBuffer<T>(size);
    if (size > 0 && !grown) return;  // out of memory: keep what there was
    const int keep = !items_ ? 0 : (size < size_ ? size : size_);
    if (keep > 0) std::memcpy(grown, items_, static_cast<std::size_t>(keep) * sizeof(T));
    detail::Instance* in = items_ ? detail::current() : nullptr;
    if (in && in->outgrown)
        in->outgrown->push_back(items_);
    else
        freeBuffer(items_);
    items_ = grown;
    size_ = size;
}

template class Buffer<double>;
template class Buffer<float>;
template class Buffer<int>;

// A reset copies from the prepared image, which holds a ScratchBuffer as its
// size alone: equal sizes, so the contents stay, in O(1), whatever they are.
// The image itself never keeps contents (no scan, no copy). Anything else is
// a Buffer's copy.
template <class T>
ScratchBuffer<T>& ScratchBuffer<T>::operator=(const ScratchBuffer& other) {
    if (this == &other) return *this;
    if (!other.items_ && this->size_ == other.size_ && (this->items_ || this->size_ == 0))
        return *this;
    if (tPristineCopy) {
        freeBuffer(this->items_);
        this->items_ = nullptr;
        this->size_ = other.size_;
        return *this;
    }
    Buffer<T>::operator=(other);
    return *this;
}

template class ScratchBuffer<double>;

}  // namespace supple::script
