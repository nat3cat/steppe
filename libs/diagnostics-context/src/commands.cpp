// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/diagctx/commands.h"

#include <algorithm>
#include <atomic>
#include <cstring>

#include "supple/diagctx/scope.h"
#include "supple/diagctx/table.h"

namespace supple::diagctx {
namespace {
constexpr std::size_t kNameWords = kMaxCommandName / sizeof(std::uint64_t);
struct Note {
    // 0 while the rest is being written, or never was.
    std::atomic<std::uint64_t> seq;
    std::atomic<std::uint32_t> facts;  // origin, state, length
    std::atomic<std::uint64_t> name[kNameWords];
};
Note gRing[kMaxCommandEntries];
std::atomic<std::uint64_t> gHead{0};  // the last sequence number given out
std::atomic<std::uint64_t> gOwner{0};
std::atomic<std::uint32_t> gDropped{0};

constexpr std::uint32_t pack(CommandOrigin origin, CommandState state, std::size_t length) {
    return static_cast<std::uint32_t>(origin) | static_cast<std::uint32_t>(state) << 8 |
           static_cast<std::uint32_t>(length) << 16;
}

// Cold: only a thread that is not the ring's owner asks.
bool modelThreadRegistered() noexcept {
    return std::any_of(std::begin(table().threads), std::end(table().threads),
                       [](const auto& slot) { return slotInfo(slot).role == ThreadRole::Model; });
}

bool ownsRing() noexcept {
    const std::uint64_t me = threadToken();
    if (gOwner.load(std::memory_order_relaxed) == me) return true;
    if (findThread(currentThreadId()).role == ThreadRole::Model) {
        gOwner.store(me, std::memory_order_relaxed);
        return true;
    }
    std::uint64_t none = 0;
    return !modelThreadRegistered() &&
           gOwner.compare_exchange_strong(none, me, std::memory_order_relaxed);
}
}  // namespace

const char* commandOriginName(CommandOrigin origin) noexcept {
    switch (origin) {
        case CommandOrigin::Ui:
            return "ui";
        case CommandOrigin::Script:
            return "script";
        case CommandOrigin::Mcp:
            return "mcp";
        case CommandOrigin::Rpc:
            return "rpc";
        case CommandOrigin::Test:
            return "test";
        case CommandOrigin::Internal:
            return "internal";
        case CommandOrigin::Agent:
            return "agent";
        case CommandOrigin::None:
        case CommandOrigin::Count_:
            break;
    }
    return nullptr;
}
const char* commandStateName(CommandState state) noexcept {
    switch (state) {
        case CommandState::Begun:
            return "begun";
        case CommandState::Ended:
            return "ended";
        case CommandState::None:
        case CommandState::Count_:
            break;
    }
    return nullptr;
}

std::uint64_t beginCommand(std::string_view name, CommandOrigin origin) noexcept {
    if (!ownsRing()) {
        gDropped.fetch_add(1, std::memory_order_relaxed);
        return 0;
    }
    std::uint64_t words[kNameWords]{};
    const std::size_t length = std::min(name.size(), kMaxCommandName);
    std::memcpy(words, name.data(), length);
    // The slot is emptied, filled, and then labelled with its sequence number, so a reader
    // takes it whole or not at all.
    const std::uint64_t seq = gHead.load(std::memory_order_relaxed) + 1;
    Note& entry = gRing[seq % kMaxCommandEntries];
    entry.seq.store(0, std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_release);
    entry.facts.store(pack(origin, CommandState::Begun, length), std::memory_order_relaxed);
    for (std::size_t i = 0; i < kNameWords; ++i)
        entry.name[i].store(words[i], std::memory_order_relaxed);
    entry.seq.store(seq, std::memory_order_release);
    gHead.store(seq, std::memory_order_relaxed);
    return seq;
}

void endCommand(std::uint64_t seq) noexcept {
    if (seq == 0) return;
    Note& entry = gRing[seq % kMaxCommandEntries];
    if (entry.seq.load(std::memory_order_relaxed) != seq) return;  // overwritten by nesting
    const std::uint32_t facts = entry.facts.load(std::memory_order_relaxed);
    entry.facts.store(
        (facts & ~std::uint32_t{0xff00}) | static_cast<std::uint32_t>(CommandState::Ended) << 8,
        std::memory_order_relaxed);
}

std::uint32_t readCommands(CommandRecord (&out)[kMaxCommandEntries]) noexcept {
    // The newest is one past the head when the writer was stopped between its last two stores.
    std::uint64_t newest = gHead.load(std::memory_order_relaxed);
    if (gRing[(newest + 1) % kMaxCommandEntries].seq.load(std::memory_order_acquire) == newest + 1)
        ++newest;
    std::uint32_t count = 0;
    // As many as the ring holds, and `out`: a writer that runs on meanwhile adds none.
    for (std::uint64_t seq = newest >= kMaxCommandEntries ? newest - kMaxCommandEntries + 1 : 1;
         seq <= newest; ++seq) {
        const Note& entry = gRing[seq % kMaxCommandEntries];
        if (entry.seq.load(std::memory_order_acquire) != seq) continue;
        CommandRecord& command = out[count];
        command = {};
        command.seq = seq;
        const std::uint32_t facts = entry.facts.load(std::memory_order_relaxed);
        command.origin = static_cast<CommandOrigin>(facts & 0xff);
        command.state = static_cast<CommandState>((facts >> 8) & 0xff);
        command.length = static_cast<std::uint8_t>(facts >> 16);
        for (std::size_t i = 0; i < kNameWords; ++i) {
            const std::uint64_t word = entry.name[i].load(std::memory_order_relaxed);
            std::memcpy(command.name + i * sizeof(word), &word, sizeof(word));
        }
        std::atomic_thread_fence(std::memory_order_acquire);
        if (entry.seq.load(std::memory_order_relaxed) == seq) ++count;
    }
    return count;
}

std::uint32_t commandsDropped() noexcept { return gDropped.load(std::memory_order_relaxed); }

namespace detail {
void resetCommandsForTests() noexcept {
    gOwner.store(0);
    gHead.store(0);
    gDropped.store(0);
    for (auto& entry : gRing) entry.seq.store(0);
}
}  // namespace detail

}  // namespace supple::diagctx
