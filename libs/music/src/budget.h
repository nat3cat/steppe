// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The process-wide memory pool shared by Background and Extended work.
#pragma once
#include <supple/base/result.h>
#include <supple/music/music.h>
#include <cstddef>

namespace supple::music::detail {

// A share of kProfilePoolBytes, held for one evaluation or one render and
// returned when destroyed. Taking zero bytes always succeeds and holds
// nothing, so Interactive work never touches the pool.
class Reservation {
  public:
    Reservation() = default;
    // music.busy when the pool cannot hold `bytes` beside what other work
    // already holds; music.limit when `bytes` exceeds the whole pool.
    static Result<Reservation> take(std::size_t bytes, std::string_view what);
    Reservation(Reservation&& other) noexcept : bytes_(other.bytes_) { other.bytes_ = 0; }
    Reservation& operator=(Reservation&& other) noexcept;
    Reservation(const Reservation&) = delete;
    Reservation& operator=(const Reservation&) = delete;
    ~Reservation();
    std::size_t bytes() const { return bytes_; }
    // Moves `bytes` (at most bytes()) of this share into a new one without
    // touching the pool, so the moved bytes stay held throughout and are
    // never counted twice.
    Reservation split(std::size_t bytes);

  private:
    explicit Reservation(std::size_t bytes) : bytes_(bytes) {}
    std::size_t bytes_ = 0;
};

// Bytes currently held across the process, for tests.
std::size_t reservedBytes();

// "1280 MiB", "600 million units": the wording limit errors use, so the
// Interactive messages read exactly as before.
std::string mebibytes(std::size_t bytes);
std::string millions(std::uint64_t units);

}  // namespace supple::music::detail
