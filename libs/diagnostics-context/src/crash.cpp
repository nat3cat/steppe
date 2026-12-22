// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/diagctx/crash.h"

#include <algorithm>
#include <atomic>

#include "images.h"
#include "supple/diagctx/scope.h"
#include "supple/diagctx/table.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <time.h>
#endif

namespace supple::diagctx::detail {
namespace {
CrashRecord gCrash;
std::atomic<RunFile> gFile{-1};
static_assert(std::atomic<RunFile>::is_always_lock_free);

// The failing thread, its id plus one (0: none yet), and whether its crash was recorded.
std::atomic<std::uint64_t> gClaimant{0};
std::atomic<bool> gRecorded{false};
std::atomic<void (*)() noexcept> gHold{nullptr};
constexpr int kWaitMs = 1000;

void pauseBriefly() noexcept {
#if defined(_WIN32)
    Sleep(1);
#else
    const timespec millisecond{0, 1'000'000};
    (void)::nanosleep(&millisecond, nullptr);
#endif
}

void recordStack(const Registers& from) noexcept {
    static std::uint64_t addresses[kMaxFrames];
    gCrash.frameCount = walkStack(from, addresses, gCrash.stop);
    static const Image* images[kMaxFrames];
    for (std::uint32_t i = 0; i < gCrash.frameCount; ++i) {
        FrameRecord& frame = gCrash.frames[i];
        frame.module = -1;
        // A return address is after its call, which may be the last instruction of the image.
        const Image* image = imageAt(addresses[i] - (i > 0 ? 1 : 0));
        if (!image) continue;
        std::uint32_t m = 0;
        while (m < gCrash.moduleCount && images[m] != image) ++m;
        if (m == gCrash.moduleCount) {
            images[m] = image;
            gCrash.modules[m] = image->build;
            ++gCrash.moduleCount;
        }
        frame.module = static_cast<std::int32_t>(m);
        frame.offset = addresses[i] - image->bias;
    }
}

// Which plug-in entry each thread is in. A word of the table holds the address of its scope's
// frame (scope.h): the entry is on the thread whose stack holds it, and a thread is in the
// innermost one, the lowest. For the failing thread only those above its stack pointer count;
// where the others stand is not known, and they may be entering or leaving one now.
void recordThreads(std::uint64_t sp) noexcept {
    static std::uint64_t low[kMaxCrashThreads], high[kMaxCrashThreads], innermost[kMaxCrashThreads];
    const std::uint64_t self = currentThreadId();
    const SlotInfo mine = findThread(self);
    gCrash.threadCount = 1;
    gCrash.threads[0].role = mine.role;
    gCrash.threads[0].ordinal = mine.ordinal;
    for (auto& lowest : innermost) lowest = 0;
    low[0] = sp;
    high[0] = sp >= mine.stackLow && sp < mine.stackHigh ? mine.stackHigh : stackEnd(sp);
    for (const auto& slot : table().threads) {
        const SlotInfo found = slotInfo(slot);
        if (found.role == ThreadRole::None || slot.id.load(std::memory_order_relaxed) == self)
            continue;
        if (gCrash.threadCount == kMaxCrashThreads) {
            ++gCrash.threadsOmitted;
            continue;
        }
        const std::uint32_t t = gCrash.threadCount++;
        gCrash.threads[t].role = found.role;
        gCrash.threads[t].ordinal = found.ordinal;
        low[t] = found.stackLow;
        high[t] = found.stackHigh;
    }
    for (std::uint32_t cell = 0; cell < kMaxInstances; ++cell)
        for (const auto* word : {&table().instances[cell].audio, &table().instances[cell].main}) {
            const ScopeWord open = unpackWord(word->load(std::memory_order_acquire));
            if (open.kind == Entry::None) continue;
            std::uint32_t t = 0;
            // A word is rounded down to 16 bytes, so it may lie just below the stack pointer.
            while (t < gCrash.threadCount &&
                   (open.stack + (t == 0 ? 15 : 0) < low[t] || open.stack >= high[t]))
                ++t;
            if (t == gCrash.threadCount || open.stack == 0) {
                ++gCrash.entriesUnplaced;
                continue;
            }
            if (innermost[t] != 0 && innermost[t] <= open.stack) continue;
            innermost[t] = open.stack;
            gCrash.threads[t].entry = open.kind;
            gCrash.threads[t].cell = static_cast<std::uint16_t>(cell);
            gCrash.threads[t].generation = open.generation;
        }
}
}  // namespace

bool beginCrash() noexcept {
    const std::uint64_t self = currentThreadId() + 1;
    std::uint64_t claimant = 0;
    if (gClaimant.compare_exchange_strong(claimant, self, std::memory_order_acq_rel)) {
        if (const auto hold = gHold.load(std::memory_order_acquire)) hold();
        return true;
    }
    for (int ms = 0; claimant != self && ms < kWaitMs && !gRecorded.load(std::memory_order_acquire);
         ++ms)
        pauseBriefly();
    return false;
}

void endCrash() noexcept { gRecorded.store(true, std::memory_order_release); }

bool recordCrash(CrashCause cause, std::uint32_t code, const Registers* registers,
                 const Registers& here) noexcept {
    gCrash.cause = cause;
    gCrash.code = code;
    gCrash.registers = registers != nullptr;
    const Registers& from = registers ? *registers : here;
    recordStack(from);
    recordThreads(from.sp);
    gCrash.commandCount = readCommands(gCrash.commands);
    const auto& header = table().header;
    gCrash.threadsUnregistered = header.threadsDropped.load(std::memory_order_relaxed);
    gCrash.pluginsUntracked = header.untracked.load(std::memory_order_relaxed);
    gCrash.scopeOverflow = header.scopeOverflow.load(std::memory_order_relaxed);
    gCrash.commandsDropped = commandsDropped();
    gCrash.begin = gCrash.end = kCrashMagic;
    return writeRun(gFile.load(std::memory_order_acquire), offsetof(RunRecord, crash), &gCrash,
                    sizeof(gCrash));
}

const CrashRecord& crashRecord() noexcept { return gCrash; }
void setCrashFile(RunFile file) noexcept { gFile.store(file, std::memory_order_release); }

void resetCrashForTests() noexcept {
    gCrash = {};
    gClaimant.store(0);
    gRecorded.store(false);
    gHold.store(nullptr);
}
void setCrashHoldForTests(void (*hold)() noexcept) noexcept { gHold.store(hold); }

std::uint32_t walkFramePointers(MemoryReader read, const Registers& from,
                                std::uint64_t (&out)[kMaxFrames], WalkStop& stop) noexcept {
    constexpr std::uint64_t kMaxStep = std::uint64_t{1} << 30;  // the largest frame believed
    std::uint32_t count = 0;
    out[count++] = from.pc;
    std::uint64_t frame = from.fp, below = from.sp;
    stop = WalkStop::End;
    while (frame != 0) {
        if (count == kMaxFrames) {
            stop = WalkStop::Depth;
        } else if (count > 1 && frame <= below) {
            stop = WalkStop::Cycle;
        } else if (frame % 8 != 0 || frame < below || (count > 1 && frame - below > kMaxStep)) {
            stop = WalkStop::BadFramePointer;
        } else {
            std::uint64_t record[2];  // the caller's frame, the return address
            if (read(frame, record, sizeof(record))) {
#if defined(__aarch64__)
                record[1] &= 0x0000ffffffffffffULL;  // the pointer-authentication bits
#endif
                if (record[1] == 0) return count;
                out[count++] = record[1];
                below = frame;
                frame = record[0];
                continue;
            }
            stop = WalkStop::Unreadable;
        }
        return count;
    }
    return count;
}

}  // namespace supple::diagctx::detail
