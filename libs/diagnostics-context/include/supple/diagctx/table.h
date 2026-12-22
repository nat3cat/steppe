// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
// The execution table: which owned threads exist and which plug-in entry each instance is
// inside, as one static block a fault handler can read (crash.h).
//
// It holds integers and enums only, each an atomic word: never a string, a pointer to model
// or plug-in memory, or anything a user typed.
//
// GPL, under libs/ so that command-bus can link it without depending on host products;
// core-base and modules/rack are MIT and plug-in-linked and never include this.
#include <atomic>
#include <cstddef>
#include <cstdint>

#include "supple/base/rt.h"

namespace supple::diagctx {

// Slots are sized for the real maximum of owned threads: the fixed ones (model, render,
// MIDI output, recorder, one offline render), a live pool and a background pool of up to
// 64 helpers each, and an export's own pool of up to 63. A machine with 32 CPUs runs 92 of
// them while it exports; 256 leaves room for a second concurrent render.
constexpr std::size_t kMaxThreadSlots = 256, kMaxInstances = 1024;

// What an owned thread does. The names are the report's contract; None is an unclaimed
// slot. Threads nobody registered (a driver's device callback, a plug-in's own threads)
// have no slot.
enum class ThreadRole : std::uint8_t {
    None = 0,
    Model,
    AudioRender,
    AudioLive,
    AudioBackground,
    AudioOffline,
    Recorder,
    MidiOutput,
    BridgeControl,  // a bridge process's command loop (its main thread)
    BridgeAudio,    // a bridge process's plug-in `process` thread, numbered from 1
    Count_          // one past the last role
};
constexpr std::uint8_t kThreadRoleCount = static_cast<std::uint8_t>(ThreadRole::Count_);
// The report string for a role ("model", "audio_render", ...); nullptr for None or out of
// range.
const char* threadRoleName(ThreadRole role) noexcept;

struct Table {
    using W32 = std::atomic<std::uint32_t>;
    using W64 = std::atomic<std::uint64_t>;
    // Threads and instances the table had no room for, and scopes whose stack address does
    // not fit a word.
    struct Header {
        W32 threadsDropped, untracked, scopeOverflow;
    };
    // A registered thread. `id` is the operating system's id for the thread (Linux and
    // Windows thread id, macOS Mach thread port name) and is written last when a slot is
    // claimed and cleared last when it is released, so a slot with id 0 is free or still
    // being claimed and everything else in it belongs to `id`. `info` packs role (bits
    // 0-7) and an ordinal (bits 8-23) for numbered workers such as audio-live-2.
    // `stackLow` and `stackHigh` are the thread's stack, recorded while cold, so that a
    // stack address finds the thread; 0 when the system would not say.
    struct ThreadSlot {
        W64 id, info, stackLow, stackHigh;
    };
    // Two words per instance, each with one writer: `audio` for the audio-thread entries
    // and `main` for everything else. A cell fills a cache line of its own: instances that
    // different workers process at the same moment would otherwise write words of one line,
    // and the line would bounce between their cores (measured with scopes around nothing: 6
    // to 9 ns for each scope with four cells to a line, against under 2 ns with one).
    // `mainOwner` is the token of the thread that is inside a main-thread entry, 0 when none:
    // it keeps two threads from writing `main` at once (see scope.h).
    struct alignas(64) InstanceCell {
        W64 audio, main, mainOwner;
    };
    Header header;
    ThreadSlot threads[kMaxThreadSlots];
    InstanceCell instances[kMaxInstances];
};
static_assert(Table::W32::is_always_lock_free && Table::W64::is_always_lock_free);

// The process's table: static storage, zero-filled, so it costs the binary nothing.
Table& table() noexcept SUPPLE_RT;

// A slot's role and ordinal, None for a free slot. `stackLow` and `stackHigh` are the stack
// the thread recorded, 0 and 0 when it recorded none.
struct SlotInfo {
    ThreadRole role = ThreadRole::None;
    std::uint16_t ordinal = 0;
    std::uint64_t stackLow = 0, stackHigh = 0;
};
SlotInfo slotInfo(const Table::ThreadSlot& slot) noexcept;
// The slot of the thread with operating-system id `id`: role None if no registered thread
// has it. Atomic loads only, so a fault handler may call it.
SlotInfo findThread(std::uint64_t id) noexcept;

// Registers the calling thread; cold, owned threads only, never from an audio path.
// Idempotent per thread (a second call keeps the first role). The slot is released when
// the thread exits. False if the table is full (counted once per thread in
// `threadsDropped`) or the thread id is unavailable. The thread hook runs once for the
// thread either way, so a thread without a slot still gets its alternate stack.
bool registerThread(ThreadRole role, std::uint16_t ordinal = 0) noexcept;
// The id registerThread records for the calling thread, 0 if unavailable. A fault handler
// may call it.
std::uint64_t currentThreadId() noexcept;
// Called once on each thread that registers, after its slot is claimed (or found
// unavailable): what the fault handlers need on that thread (crash.h). Set while cold.
using ThreadHook = void (*)() noexcept;
void setThreadHook(ThreadHook hook) noexcept;

namespace detail {
// A slot that is being claimed: no thread has this id.
constexpr std::uint64_t kClaiming = ~std::uint64_t{0};
// A test seam: called on a thread that is releasing its slot, after the first of the two
// release steps and before the second. Null in production; costs one relaxed load at
// thread exit.
using ReleaseHook = void (*)() noexcept;
void setReleaseHook(ReleaseHook hook) noexcept;
}  // namespace detail

}  // namespace supple::diagctx
