// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Internal: how the two sides of a shared arena wake each other: shared futexes on Linux,
// shared address waits on macOS, duplicated auto-reset events on Windows.
#pragma once

#if defined(__linux__)
#include <linux/futex.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
#elif defined(__APPLE__)
#include <os/os_sync_wait_on_address.h>
#endif
#include <algorithm>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdint>

#include "bridge_platform.h"
#include "supple/base/rt.h"

namespace supple::host::bridge {

#if !defined(_WIN32)
// `timeoutNs` < 0: no timeout.
inline long futexWaitNs(std::atomic<std::uint32_t>& word, std::uint32_t expected,
                        long long timeoutNs) {
#if defined(__linux__)
    timespec ts{static_cast<time_t>(timeoutNs / 1'000'000'000),
                static_cast<long>(timeoutNs % 1'000'000'000)};
    return ::syscall(SYS_futex, reinterpret_cast<std::uint32_t*>(&word), FUTEX_WAIT, expected,
                     timeoutNs < 0 ? nullptr : &ts, nullptr, 0);
#elif defined(__APPLE__)
    if (timeoutNs < 0)
        return os_sync_wait_on_address(&word, expected, sizeof(expected),
                                       OS_SYNC_WAIT_ON_ADDRESS_SHARED);
    return os_sync_wait_on_address_with_timeout(
        &word, expected, sizeof(expected), OS_SYNC_WAIT_ON_ADDRESS_SHARED,
        OS_CLOCK_MACH_ABSOLUTE_TIME, static_cast<std::uint64_t>(timeoutNs));
#endif
}
inline long futexWait(std::atomic<std::uint32_t>& word, std::uint32_t expected, int timeoutMs) {
    return futexWaitNs(word, expected, timeoutMs < 0 ? -1 : timeoutMs * 1'000'000LL);
}
inline void futexWake(std::atomic<std::uint32_t>& word) {
#if defined(__linux__)
    ::syscall(SYS_futex, reinterpret_cast<std::uint32_t*>(&word), FUTEX_WAKE, 1, nullptr, nullptr,
              0);
#elif defined(__APPLE__)
    os_sync_wake_by_address_any(&word, sizeof(std::uint32_t), OS_SYNC_WAKE_BY_ADDRESS_SHARED);
#endif
}
#endif
#if defined(_WIN32) && !defined(CREATE_WAITABLE_TIMER_HIGH_RESOLUTION)
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif
// Private per-instance auto-reset events on Windows; zero-resource wrapper on POSIX.
// One waiter per direction. Release/acquire on the words, never event state,
// publishes commands and outputs. Stale event signals only cause a recheck.
class SharedSignals {
  public:
#if defined(_WIN32)
    // Tests: create() makes no high-resolution timer, so timed waits take the
    // sliced path that Windows before 10 1803 uses (ADR-0102).
    static inline std::atomic<bool> withoutHighResolutionTimer{false};
    // Whether timed waits end on a high-resolution timer.
    bool highResolution() const { return timer_ != nullptr; }
#endif
    SharedSignals() = default;
    SharedSignals(const SharedSignals&) = delete;
    SharedSignals& operator=(const SharedSignals&) = delete;
    ~SharedSignals() { clear(); }
    bool create() {
#if defined(_WIN32)
        clear();
        request_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        done_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!request_ || !done_) {
            clear();
            return false;
        }
        // The timed waits' end (ADR-0102): a millisecond wait at the default
        // timer resolution ends up to a 15.6 ms tick late. None: sliced waits.
        if (!withoutHighResolutionTimer.load(std::memory_order_relaxed))
            timer_ = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                            TIMER_ALL_ACCESS);
#endif
        return true;
    }
    void clear() {
#if defined(_WIN32)
        if (request_) CloseHandle(request_);
        if (done_ && done_ != request_) CloseHandle(done_);
        if (timer_) CloseHandle(timer_);
        request_ = done_ = timer_ = nullptr;
#endif
    }
#if defined(_WIN32)
    bool adopt(Resource request, Resource done) {
        clear();
        request_ = reinterpret_cast<HANDLE>(request);
        done_ = reinterpret_cast<HANDLE>(done);
        // Validate event handles before any audio thread can use them.
        if (!request_ || !done_ || request_ == INVALID_HANDLE_VALUE ||
            done_ == INVALID_HANDLE_VALUE || request_ == done_ || !SetEvent(request_) ||
            !SetEvent(done_)) {
            clear();
            return false;
        }
        ResetEvent(request_);
        ResetEvent(done_);
        return true;
    }
    Resource resource(bool completion) const {
        return reinterpret_cast<Resource>(completion ? done_ : request_);
    }
#endif
    long wait(std::atomic<std::uint32_t>& word, std::uint32_t seen, int timeoutMs,
              bool completion = false) {
        return waitNs(word, seen, timeoutMs < 0 ? -1 : timeoutMs * 1'000'000LL, completion);
    }
    // On Windows a timed wait ends by the timeout plus the high-resolution
    // timer's lateness: it waits on the event and the timer together. Without
    // that timer (before Windows 10 1803) it waits in whole milliseconds only
    // while more than a timer tick is left, and spins on the word, looking at
    // the event, for the rest (ADR-0102).
    long waitNs(std::atomic<std::uint32_t>& word, std::uint32_t seen, long long timeoutNs,
                bool completion = false) {
#if defined(_WIN32)
        if (word.load(std::memory_order_acquire) != seen) {
            errno = EAGAIN;
            return -1;
        }
        const HANDLE event = completion ? done_ : request_;
        DWORD result = WAIT_FAILED;
        if (timeoutNs < 0) {
            result = WaitForSingleObject(event, INFINITE);
        } else if (timer_) {
            LARGE_INTEGER due;
            due.QuadPart = -std::max<long long>(1, timeoutNs / 100);  // relative, 100 ns units
            if (SetWaitableTimer(timer_, &due, 0, nullptr, nullptr, FALSE)) {
                const HANDLE both[2] = {event, timer_};
                result = WaitForMultipleObjects(2, both, FALSE, INFINITE);
                if (result == WAIT_OBJECT_0 + 1) result = WAIT_TIMEOUT;
            }
        } else {
            constexpr long long kTickNs = 16'000'000;  // the default timer resolution, and some
            const auto end = std::chrono::steady_clock::now() + std::chrono::nanoseconds(timeoutNs);
            for (;;) {
                if (word.load(std::memory_order_acquire) != seen) return 0;
                const long long left = std::chrono::duration_cast<std::chrono::nanoseconds>(
                                           end - std::chrono::steady_clock::now())
                                           .count();
                if (left <= 0) {
                    result = WAIT_TIMEOUT;
                    break;
                }
                const DWORD ms =
                    left > 2 * kTickNs ? static_cast<DWORD>((left - kTickNs) / 1'000'000) : 0;
                result = WaitForSingleObject(event, ms);
                if (result != WAIT_TIMEOUT) break;
                if (ms == 0) YieldProcessor();
            }
        }
        if (result == WAIT_OBJECT_0) return 0;
        errno = result == WAIT_TIMEOUT ? ETIMEDOUT : EIO;
        return -1;
#else
        (void)completion;
#if defined(__APPLE__)
        if (word.load(std::memory_order_acquire) != seen) {
            errno = EAGAIN;
            return -1;
        }
#endif
        return futexWaitNs(word, seen, timeoutNs);
#endif
    }
    void wake(std::atomic<std::uint32_t>& word, bool completion = false) SUPPLE_RT {
        // All native wakes are one nonblocking syscall, including shutdown
        // invoked from main through this RT-annotated entry point.
        const rt::ScopedSanctionedSyscall sanctioned;
#if defined(_WIN32)
        (void)word;
        SetEvent(completion ? done_ : request_);
#else
        (void)completion;
        futexWake(word);
#endif
    }

  private:
#if defined(_WIN32)
    HANDLE request_ = nullptr, done_ = nullptr;
    HANDLE timer_ = nullptr;  // high-resolution, this side's timed waits (ADR-0102)
#endif
};

}  // namespace supple::host::bridge
