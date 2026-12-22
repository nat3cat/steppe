// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The executors (ADR-0107): which one runs a plan, the nodes it runs, and the
// two sides of the launch exchange.
#pragma once

#include <array>
#include <atomic>
#include <cstdint>

namespace supple::engine {

enum class Executor : std::uint8_t {
    Callback,  // in-callback (not anticipative): every node, on the device thread
    Renderer,  // anticipative: the rendered nodes, on the renderer thread
    Live,      // anticipative, a split plan's live region, on the device thread
};
// The nodes an executor runs, by Node::live: all of them, the rendered ones
// or the live ones.
enum class NodeClass : std::int8_t { All = -1, Rendered = 0, Live = 1 };
constexpr NodeClass nodeClass(Executor e) noexcept {
    return e == Executor::Callback   ? NodeClass::All
           : e == Executor::Renderer ? NodeClass::Rendered
                                     : NodeClass::Live;
}
// Whether a node, live or not, is one of class `c`.
constexpr bool inClass(NodeClass c, bool live) noexcept {
    return c == NodeClass::All || live == (c == NodeClass::Live);
}
// Executors as bits of a launch slot (Engine::LaunchSlot::done, required,
// left): bit 0 the renderer, bit 1 the device callback's live side; the
// in-callback executor is both.
struct ExecutorMask {
    std::uint8_t bits = 0;
    friend constexpr ExecutorMask operator|(ExecutorMask a, ExecutorMask b) noexcept {
        return {static_cast<std::uint8_t>(a.bits | b.bits)};
    }
    friend constexpr ExecutorMask operator&(ExecutorMask a, ExecutorMask b) noexcept {
        return {static_cast<std::uint8_t>(a.bits & b.bits)};
    }
    // Every executor of `m` is in this mask.
    constexpr bool contains(ExecutorMask m) const noexcept { return (bits & m.bits) == m.bits; }
    friend constexpr bool operator==(ExecutorMask, ExecutorMask) noexcept = default;
};
inline constexpr ExecutorMask kRendererBit{1}, kLiveBit{2}, kBothBits{3};
// An ExecutorMask in one atomic byte, with the operations the slots use.
struct AtomicExecutorMask {
    std::atomic<std::uint8_t> bits{0};
    ExecutorMask load(std::memory_order order = std::memory_order_seq_cst) const noexcept {
        return {bits.load(order)};
    }
    void store(ExecutorMask m, std::memory_order order = std::memory_order_seq_cst) noexcept {
        bits.store(m.bits, order);
    }
    // The mask before.
    ExecutorMask fetchOr(ExecutorMask m,
                         std::memory_order order = std::memory_order_seq_cst) noexcept {
        return {bits.fetch_or(m.bits, order)};
    }
};
// The two sides of the launch exchange: the renderer, and the device
// callback (its in-callback executor or its live region).
enum class Side : std::uint8_t { Renderer = 0, Callback = 1 };
// One T per side, indexed by Side.
template <class T>
struct PerSide {
    std::array<T, 2> v{};
    constexpr T& operator[](Side s) noexcept { return v[static_cast<std::size_t>(s)]; }
    constexpr const T& operator[](Side s) const noexcept { return v[static_cast<std::size_t>(s)]; }
    constexpr auto begin() noexcept { return v.begin(); }
    constexpr auto end() noexcept { return v.end(); }
    constexpr auto begin() const noexcept { return v.begin(); }
    constexpr auto end() const noexcept { return v.end(); }
};
// The values before these types (ADR-0107 step 1): -1/0/1 classes, 1/2/3
// masks in a one-byte atomic, sides 0 and 1.
static_assert(static_cast<int>(NodeClass::All) == -1 &&
              static_cast<int>(NodeClass::Rendered) == 0 && static_cast<int>(NodeClass::Live) == 1);
static_assert(nodeClass(Executor::Callback) == NodeClass::All &&
              nodeClass(Executor::Renderer) == NodeClass::Rendered &&
              nodeClass(Executor::Live) == NodeClass::Live);
static_assert(kRendererBit.bits == 1 && kLiveBit.bits == 2 && kBothBits.bits == 3 &&
              (kRendererBit | kLiveBit) == kBothBits);
static_assert(sizeof(AtomicExecutorMask) == sizeof(std::atomic<std::uint8_t>) &&
              alignof(AtomicExecutorMask) == alignof(std::atomic<std::uint8_t>) &&
              std::atomic<std::uint8_t>::is_always_lock_free);
static_assert(static_cast<int>(Side::Renderer) == 0 && static_cast<int>(Side::Callback) == 1);
static_assert(sizeof(PerSide<std::uint64_t>) == sizeof(std::array<std::uint64_t, 2>));

}  // namespace supple::engine
