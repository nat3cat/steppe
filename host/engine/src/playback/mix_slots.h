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
#include <span>
#include <type_traits>
#include <utility>
#include <vector>

#include "playback/executors.h"
#include "supple/base/rt.h"
#include "supple/model/ids.h"
#include "supple/model/session.h"

namespace supple::engine::detail {

inline constexpr std::size_t kMixBanks = 4;
inline constexpr std::size_t kMixReaders = 2;

// Mix values published into a running plan (ADR-0060) and automation write
// holds (ADR-0061).
//
// Lock-free 4-bank protocol (1 main writer, 2 audio readers):
// - `published_` packs `(version << 2) | bank` in one 64-bit atomic so the
//   monotonic 62-bit version prevents bank-index ABA during validation.
// - Bank 0 is pre-applied to all executor-owned fields on the main thread
//   before plan publication (`compile`/`prepare`/`seedMix`), so both readers
//   start with `seen == 0` (`packToken(0, 0)`).
// - Fast unchanged path: `readIfChanged` loads `published_` (acquire) and
//   returns `false` immediately when equal to executor-local `seen` (no pin,
//   barrier, or copy).
// - Changed read (always single-shot, even on first adoption): `tryRead` pins
//   `bank` (`seq_cst`) and validates the full 64-bit `published_` token
//   (`seq_cst`). On mismatch, unpins (`release`) and returns `false`, skipping
//   this block while leaving coherent state. On match, invokes `fn(bank)`
//   while pinned, records `seen`, and unpins (`release`).
// - Writer: scans both reader pins (`seq_cst`), picks a bank excluded from the
//   published bank and both pins (always available for 1 published + 2 readers
//   in 4 banks), seeds from the published bank, writes updates, and publishes
//   the next 64-bit token (`seq_cst`).
// - Dekker `seq_cst` proof: bank `B` validated at version `V` cannot be reused
//   before version `V + 2`, after `W_pub(V + 1, B')` (`seq_cst`) and a later
//   `W_scan` (`seq_cst`). In the `seq_cst` total order `S`:
//     R_pin(B) <_S R_val(V, B) <_S W_pub(V + 1, B') <_S W_scan(W >= V + 2).
//   Hence `W_scan` either observes `R_pin(B)` (excluding `B`) or observes
//   `R_unpin` (`release`) or a later `seq_cst` pin/unpin, establishing
//   happens-before from all non-atomic reads of `B` to any reuse of `B`.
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
        bool holdWet = false;
        bool holdBypass = false;
    };
    struct LaneValue {
        // Incremented on every main-thread held: true -> false transition and
        // preserved across plan recompiles by envelope id so coalesced
        // hold -> release -> hold transitions clear ParamLane::latched.
        std::uint32_t releaseGen = 0;
        bool held = false;
    };
    struct ModValue {
        double depth = 0.0;
        bool enabled = true;
    };
    struct KnobValue {
        bool held = false;
    };

    static_assert(
        std::is_trivially_copyable_v<StripValue> && std::is_trivially_copyable_v<RouteValue> &&
        std::is_trivially_copyable_v<VcaValue> && std::is_trivially_copyable_v<HardwareValue> &&
        std::is_trivially_copyable_v<StageValue> && std::is_trivially_copyable_v<LaneValue> &&
        std::is_trivially_copyable_v<ModValue> && std::is_trivially_copyable_v<KnobValue>);

    struct alignas(64) Bank {
        std::vector<StripValue> strips;       // per node
        std::vector<RouteValue> routes;       // per edge (parent sends keep compiled defaults)
        std::vector<VcaValue> vcas;           // per VCA group
        std::vector<HardwareValue> hardware;  // per hardware MIDI route
        std::vector<StageValue> stages;       // per stage (forEachStage order from Node::stageSlot)
        std::vector<LaneValue> lanes;  // per ParamLane (forEachStage order from Stage::laneSlot)
        std::vector<ModValue> modulations;  // per ModEdge
        std::vector<KnobValue> knobs;       // per RackCurve (node order, RackCurve::slot)

        void copyFrom(const Bank& src) noexcept {
            auto copyVec = [](auto& dst, const auto& from) noexcept {
                assert(dst.size() == from.size());
                std::copy(from.begin(), from.end(), dst.begin());
            };
            copyVec(strips, src.strips);
            copyVec(routes, src.routes);
            copyVec(vcas, src.vcas);
            copyVec(hardware, src.hardware);
            copyVec(stages, src.stages);
            copyVec(lanes, src.lanes);
            copyVec(modulations, src.modulations);
            copyVec(knobs, src.knobs);
        }
    };

    std::array<Bank, kMixBanks> banks{};
    std::vector<model::Id> vcaIds;         // main thread: the group of each VCA slot
    std::vector<model::Id> stageFx;        // main thread: the FX of each stage slot
    std::vector<model::Id> laneEnvelopes;  // main thread: the envelope of each lane slot
    std::vector<model::Id> knobEnvelopes;  // main thread: the envelope of each rack curve

    static constexpr std::size_t tokenBank(std::uint64_t token) noexcept SUPPLE_RT {
        return static_cast<std::size_t>(token & kBankMask);
    }
    static constexpr std::uint64_t tokenVersion(std::uint64_t token) noexcept SUPPLE_RT {
        return token >> 2;
    }

    // Main thread: currently published token, bank index, and immutable snapshot.
    std::uint64_t publishedToken() const noexcept {
        return published_.load(std::memory_order_relaxed);
    }
    std::size_t publishedBank() const noexcept { return tokenBank(publishedToken()); }
    const Bank& current() const noexcept { return banks[publishedBank()]; }
    // Pre-publication initialization only (compile/prepare/seed); never mutate
    // a bank after publication.
    Bank& current() noexcept {
        assert(publishedToken() == packToken(0, 0) &&
               readers_[0].pin.load(std::memory_order_relaxed) == kNoBank &&
               readers_[1].pin.load(std::memory_order_relaxed) == kNoBank);
        return banks[publishedBank()];
    }

    // Main thread: select a free bank excluded from the published bank and both
    // seq_cst reader pin scans.
    std::size_t selectFreeBank() const noexcept {
        const std::size_t currentIdx = publishedBank();
        const std::size_t pin0 = readers_[0].pin.load(std::memory_order_seq_cst);
        const std::size_t pin1 = readers_[1].pin.load(std::memory_order_seq_cst);
        for (std::size_t b = 0; b < kMixBanks; ++b)
            if (b != currentIdx && b != pin0 && b != pin1) return b;
        assert(false && "4 banks always leave a free bank for 1 published + 2 readers");
        return (currentIdx + 1) & kBankMask;
    }

    // Main thread: publish the completed bank with seq_cst.
    void publishBank(std::size_t bankIdx) noexcept {
        assert(bankIdx < kMixBanks);
        published_.store(packToken(tokenVersion(publishedToken()) + 1, bankIdx),
                         std::memory_order_seq_cst);
    }

    // Audio thread: single-shot pin + full-token validation of `candidate`.
    // Runs `fn(bank)` while pinned, marks `candidate` seen, and unpins.
    template <typename Fn>
    bool tryRead(NodeClass cls, std::uint64_t candidate, Fn&& fn) {
        const std::size_t reader = readerIndex(cls);
        assert(reader < kMixReaders);
        const std::size_t bankIdx = tokenBank(candidate);
        readers_[reader].pin.store(static_cast<std::uint8_t>(bankIdx), std::memory_order_seq_cst);
        if (published_.load(std::memory_order_seq_cst) != candidate) {
            readers_[reader].pin.store(kNoBank, std::memory_order_release);
            return false;
        }
        fn(std::as_const(banks[bankIdx]));
        readers_[reader].seen = candidate;
        readers_[reader].pin.store(kNoBank, std::memory_order_release);
        return true;
    }

    // Audio thread: single-shot read-if-changed. Unchanged reads return false
    // after one acquire load; raced reads skip this block without retrying.
    template <typename Fn>
    bool readIfChanged(NodeClass cls, Fn&& fn) {
        const std::size_t reader = readerIndex(cls);
        assert(reader < kMixReaders);
        const std::uint64_t candidate = published_.load(std::memory_order_acquire);
        return candidate != readers_[reader].seen && tryRead(cls, candidate, std::forward<Fn>(fn));
    }

    std::uint64_t seen(NodeClass cls) const noexcept SUPPLE_RT {
        const std::size_t reader = readerIndex(cls);
        assert(reader < kMixReaders);
        return readers_[reader].seen;
    }
    bool pinned(NodeClass cls) const noexcept SUPPLE_RT {
        const std::size_t reader = readerIndex(cls);
        assert(reader < kMixReaders);
        return readers_[reader].pin.load(std::memory_order_relaxed) != kNoBank;
    }

  private:
    static constexpr std::uint8_t kNoBank = 0xff;
    static constexpr std::uint64_t kBankMask = kMixBanks - 1;
    static_assert(kMixBanks == 4 && kMixReaders == 2 && kMixBanks >= kMixReaders + 2 &&
                      (kMixBanks & kBankMask) == 0,
                  "4 banks guarantee a free bank for 1 published + 2 readers and occupy 2 bits");
    static_assert(std::atomic<std::uint64_t>::is_always_lock_free &&
                      std::atomic<std::uint8_t>::is_always_lock_free,
                  "mix publication token and reader pins must be lock-free");

    static constexpr std::uint64_t packToken(std::uint64_t version,
                                             std::size_t bankIdx) noexcept SUPPLE_RT {
        return (version << 2) | (static_cast<std::uint64_t>(bankIdx) & kBankMask);
    }
    static constexpr std::size_t readerIndex(NodeClass cls) noexcept SUPPLE_RT {
        return cls == NodeClass::Live ? 1 : 0;
    }

    struct alignas(64) ReaderSlot {
        std::atomic<std::uint8_t> pin{kNoBank};
        std::uint64_t seen = packToken(0, 0);  // executor-local; bank 0 is pre-applied
    };

    alignas(64) std::atomic<std::uint64_t> published_{packToken(0, 0)};
    std::array<ReaderSlot, kMixReaders> readers_{};
};

// Main thread, before `next` is handed off to any executor: preserves lane
// hold/release history from `previous`'s published bank by envelope id,
// applies active write holds to `next`'s initial bank, and syncs executor-owned
// fields to that coherent bank when anything changed from compiled defaults.
// `released`: as publishMix's.
void seedMix(Plan& next, const Plan* previous, const model::Session& s,
             std::span<const model::EnvTarget> holds,
             std::span<const model::EnvTarget> released = {});

}  // namespace supple::engine::detail
