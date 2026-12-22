// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "budget.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <memory>

namespace supple::music {

std::int64_t Budget::maxFrames(double sampleRate) const {
    // A whole number of frames inside the time cap.
    const auto timed = static_cast<std::int64_t>(std::floor(kJobSeconds * sampleRate));
    return std::max(kMaxFrames, std::min(timed, frames));
}

std::size_t PoolHold::bytes() const { return share_ ? share_->bytes() : 0; }

void PoolHold::keep(std::size_t bytes) {
    // The kept bytes move to a new share without leaving the pool, and the
    // assignment returns the rest. Every copy sees the smaller share.
    if (share_ && bytes < share_->bytes()) *share_ = share_->split(bytes);
}

namespace detail {
namespace {
std::atomic<std::size_t> pool{0};
}  // namespace

Result<Reservation> Reservation::take(std::size_t bytes, std::string_view what) {
    if (!bytes) return Reservation();
    if (bytes > kJobPoolBytes)
        return Error("music.limit",
                     std::string(what) + " needs " + mebibytes(bytes) + ", more than the " +
                         mebibytes(kJobPoolBytes) + " shared by music jobs",
                     "/source", "shorten the item or lower the project sample rate");
    auto used = pool.load(std::memory_order_relaxed);
    do {
        if (used > kJobPoolBytes - bytes)
            return Error("music.busy",
                         std::string(what) + " needs " + mebibytes(bytes) +
                             " that other music jobs are using",
                         "/source", "retry when they finish, or cancel one");
    } while (!pool.compare_exchange_weak(used, used + bytes, std::memory_order_relaxed));
    return Reservation(bytes);
}

Reservation& Reservation::operator=(Reservation&& other) noexcept {
    if (this != &other) {
        if (bytes_) pool.fetch_sub(bytes_, std::memory_order_relaxed);
        bytes_ = other.bytes_;
        other.bytes_ = 0;
    }
    return *this;
}

Reservation Reservation::split(std::size_t bytes) {
    bytes = std::min(bytes, bytes_);
    bytes_ -= bytes;
    return Reservation(bytes);
}

Reservation::~Reservation() {
    if (bytes_) pool.fetch_sub(bytes_, std::memory_order_relaxed);
}

std::size_t reservedBytes() { return pool.load(std::memory_order_relaxed); }

std::string mebibytes(std::size_t bytes) {
    return std::to_string((bytes + kMiB - 1) / kMiB) + " MiB";
}

std::string millions(std::uint64_t units) { return std::to_string(units / 1000000) + " million"; }

}  // namespace detail
}  // namespace supple::music
