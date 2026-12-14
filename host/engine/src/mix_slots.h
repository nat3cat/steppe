// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Internal: 4-bank immutable mix control snapshots shared between the main
// thread (single writer) and up to two audio executors (renderer/all, live).
// Not a public interface.
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <cstdint>
#include <type_traits>
#include <vector>

#include "supple/base/rt.h"
#include "supple/engine/realtime.h"
#include "supple/model/ids.h"

namespace supple::engine::detail {

// Four immutable control banks guarantee the single main-thread writer can
// always pick a free bank without waiting: at most one bank is currently
// published and at most two banks are pinned by the two executor classes
// (reader 0: renderer or all, reader 1: live).
inline constexpr std::size_t kMixBanks = 4;
inline constexpr std::uint8_t kNoMixBank = 0xff;
inline constexpr std::uint64_t kMixBankMask = 3;

static_assert(kMixBanks == 4 && kMixBankMask == kMixBanks - 1,
              "bank index occupies the low 2 bits of the 64-bit publication token");
static_assert(std::atomic<std::uint64_t>::is_always_lock_free,
              "mix publication token must be lock-free");
static_assert(std::atomic<std::uint8_t>::is_always_lock_free, "mix reader pin must be lock-free");

inline constexpr std::uint64_t packMixToken(std::uint64_t version,
                                            std::size_t bank) noexcept SUPPLE_RT {
    return (version << 2) | (static_cast<std::uint64_t>(bank) & kMixBankMask);
}
inline constexpr std::size_t mixTokenBank(std::uint64_t token) noexcept SUPPLE_RT {
    return static_cast<std::size_t>(token & kMixBankMask);
}
inline constexpr std::uint64_t mixTokenVersion(std::uint64_t token) noexcept SUPPLE_RT {
    return token >> 2;
}

// Mix values a mix-only edit publishes into a running plan (ADR-0060), and
// the write holds of an automation pass (ADR-0061).
//
// Lock-free 4-bank protocol (1 main writer, 2 audio readers):
// - `published` packs `(version << 2) | bank` into a single 64-bit atomic.
//   The monotonic 62-bit version prevents bank-index ABA during validation.
// - Steady read: reader loads `published` (acquire) and compares with its
//   executor-local `seen`. When equal, no pin store, barrier, or bank read
//   occurs.
// - Changed read: reader pins `mixTokenBank(candidate)` with `seq_cst`, then
//   validates the entire 64-bit `published` token with `seq_cst`.
//   * Mismatch: unpin (release) and leave all local controls and `seen`
//     untouched for this block.
//   * Match: the bank is immutable until the reader unpins (release) after
//     copying its owned fields into local Node/Edge/HardwareRoute/ModEdge
//     storage.
// - Writer: scans both reader pins with `seq_cst`, excludes the currently
//   published bank and both pins, seeds the chosen free bank from the
//   currently published bank, updates fields from Session + holds, and stores
//   the new 64-bit token into `published` with `seq_cst`.
// - Why `seq_cst` is required on both producer publication/pin scans and
//   reader pin/validation (Dekker StoreLoad ordering):
//   A bank `B` validated at version `V` cannot be selected for reuse until at
//   least version `V + 2`, after the writer has stored `(V + 1, B')` to
//   `published` (`seq_cst`) and later scanned both pins (`seq_cst`). In the
//   single `seq_cst` total order `S`:
//     R_pin(B) <_S R_val(V, B) <_S W_pub(V + 1, B') <_S W_scan(W >= V + 2).
//   Thus `W_scan` cannot miss `R_pin(B)`: it either observes `B` (excluding
//   it) or observes `R_unpin` (release) or a subsequent pin/unpin (seq_cst /
//   release), establishing happens-before from all of the reader's non-atomic
//   reads of bank `B` to the writer's subsequent writes into bank `B`.
struct MixSlots {
    struct StripValue {
        double volumeDb = 0.0;
        double pan = 0.0;
        double width = 100.0;
        double panLeft = -100.0;
        double panRight = 100.0;
        bool mute = false;
        bool soloSilenced = false;
        bool holdVolume = false;
        bool holdPan = false;
        bool holdWidth = false;
        bool holdPanLeft = false;
        bool holdPanRight = false;
        bool holdPanBoost = false;
    };
    struct RouteValue {
        double volumeDb = 0.0;
        double pan = 0.0;
        bool mute = false;
        bool holdVolume = false;
        bool holdPan = false;
    };
    struct VcaValue {
        double volumeDb = 0.0;
        bool mute = false;
        bool holdVolume = false;
    };
    struct HardwareValue {
        bool mute = false;
    };
    struct StageValue {
        double wet = 1.0;
        bool bypass = false;
    };
    struct LaneValue {
        // Incremented by the main thread on every held: true -> false
        // transition so an executor that coalesces hold -> release -> hold
        // between blocks still sees the release and clears ParamLane::latched.
        std::uint32_t releaseGen = 0;
        bool held = false;
    };
    struct ModValue {
        double depth = 0.0;
        bool enabled = true;
    };

    static_assert(std::is_trivially_copyable_v<StripValue>);
    static_assert(std::is_trivially_copyable_v<RouteValue>);
    static_assert(std::is_trivially_copyable_v<VcaValue>);
    static_assert(std::is_trivially_copyable_v<HardwareValue>);
    static_assert(std::is_trivially_copyable_v<StageValue>);
    static_assert(std::is_trivially_copyable_v<LaneValue>);
    static_assert(std::is_trivially_copyable_v<ModValue>);

    struct alignas(64) Bank {
        std::vector<StripValue> strips;       // per node
        std::vector<RouteValue> routes;       // per edge (parent sends keep compiled defaults)
        std::vector<VcaValue> vcas;           // per VCA group
        std::vector<HardwareValue> hardware;  // per hardware MIDI route
        std::vector<StageValue> stages;       // per stage (forEachStage order from Node::stageSlot)
        std::vector<LaneValue> lanes;  // per ParamLane (forEachStage order from Stage::laneSlot)
        std::vector<ModValue> modulations;  // per ModEdge

        void copyFrom(const Bank& src) noexcept {
            assert(strips.size() == src.strips.size());
            assert(routes.size() == src.routes.size());
            assert(vcas.size() == src.vcas.size());
            assert(hardware.size() == src.hardware.size());
            assert(stages.size() == src.stages.size());
            assert(lanes.size() == src.lanes.size());
            assert(modulations.size() == src.modulations.size());
            std::copy(src.strips.begin(), src.strips.end(), strips.begin());
            std::copy(src.routes.begin(), src.routes.end(), routes.begin());
            std::copy(src.vcas.begin(), src.vcas.end(), vcas.begin());
            std::copy(src.hardware.begin(), src.hardware.end(), hardware.begin());
            std::copy(src.stages.begin(), src.stages.end(), stages.begin());
            std::copy(src.lanes.begin(), src.lanes.end(), lanes.begin());
            std::copy(src.modulations.begin(), src.modulations.end(), modulations.begin());
        }
    };

    struct alignas(64) ReaderSlot {
        std::atomic<std::uint8_t> pin{kNoMixBank};
        std::uint64_t seen = 0;  // executor-local only
    };

    struct AcquiredBank {
        const Bank* bank = nullptr;
        std::uint64_t token = 0;
        explicit operator bool() const noexcept SUPPLE_RT { return bank != nullptr; }
    };

    std::array<Bank, kMixBanks> banks{};
    std::vector<model::Id> vcaIds;         // main thread: the group of each VCA slot
    std::vector<model::Id> stageFx;        // main thread: the FX of each stage slot
    std::vector<model::Id> laneEnvelopes;  // main thread: the envelope of each lane slot

    alignas(64) std::atomic<std::uint64_t> published{packMixToken(0, 0)};
    std::array<ReaderSlot, 2> readers{};

    static constexpr std::size_t readerIndex(NodeClass cls) noexcept SUPPLE_RT {
        return cls == NodeClass::Live ? 1 : 0;
    }

    // Main thread only: currently published token and immutable bank.
    std::uint64_t publishedToken() const noexcept {
        return published.load(std::memory_order_relaxed);
    }
    const Bank& current() const noexcept { return banks[mixTokenBank(publishedToken())]; }
    Bank& current() noexcept { return banks[mixTokenBank(publishedToken())]; }

    // Main thread only: pick a bank excluded from `currentBank` and both
    // seq_cst reader pin scans. Always finds a bank without waiting.
    std::size_t selectFreeBank(std::size_t currentBank) const noexcept {
        const std::size_t pin0 = readers[0].pin.load(std::memory_order_seq_cst);
        const std::size_t pin1 = readers[1].pin.load(std::memory_order_seq_cst);
        for (std::size_t b = 0; b < kMixBanks; ++b)
            if (b != currentBank && b != pin0 && b != pin1) return b;
        assert(false && "4 banks always leave a free bank for 1 published + 2 readers");
        return (currentBank + 1) & kMixBankMask;
    }

    // Main thread only: publish the completed bank with seq_cst so subsequent
    // pin scans participate in the Dekker total order with reader validation.
    void publishBank(std::size_t bank, std::uint64_t version) noexcept {
        published.store(packMixToken(version, bank), std::memory_order_seq_cst);
    }

    // Audio thread (reader 0 or 1): separated candidate load, pin+validate,
    // unpin, and seen update so callers and protocol tests can drive each step.
    std::uint64_t loadCandidate() const noexcept SUPPLE_RT {
        return published.load(std::memory_order_acquire);
    }
    std::uint64_t seen(std::size_t reader) const noexcept SUPPLE_RT { return readers[reader].seen; }
    AcquiredBank acquireCandidate(std::size_t reader, std::uint64_t candidate) noexcept SUPPLE_RT {
        const std::size_t bank = mixTokenBank(candidate);
        readers[reader].pin.store(static_cast<std::uint8_t>(bank), std::memory_order_seq_cst);
        if (published.load(std::memory_order_seq_cst) != candidate) {
            readers[reader].pin.store(kNoMixBank, std::memory_order_release);
            return {};
        }
        return {&banks[bank], candidate};
    }
    void unpin(std::size_t reader) noexcept SUPPLE_RT {
        readers[reader].pin.store(kNoMixBank, std::memory_order_release);
    }
    void markSeen(std::size_t reader, std::uint64_t token) noexcept SUPPLE_RT {
        readers[reader].seen = token;
    }
};

}  // namespace supple::engine::detail
