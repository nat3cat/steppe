// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#if defined(_WIN32)
#include <windows.h>
// After windows.h, whose types it uses (tools/ci/windows_includes.py).
#include <avrt.h>
#elif defined(__APPLE__)
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <mach/thread_policy.h>
#include <pthread.h>
#else
#include <pthread.h>
#include <sched.h>
#endif

#include <algorithm>

#include "../src/bridge_memory.h"
#include "audio_class.h"

namespace supple::host::bridge {

ThreadPolicy policyFrom(std::uint32_t kind, std::uint32_t priority) {
    return {kind <= static_cast<std::uint32_t>(ThreadPolicy::Kind::High)
                ? static_cast<ThreadPolicy::Kind>(kind)
                : ThreadPolicy::Kind::None,
            static_cast<int>(std::min(priority, 99u))};
}

bool takeAudioClass(const AudioClass& want, double rate, std::uint32_t frames) {
#if defined(_WIN32)
    static thread_local HANDLE mmcss = nullptr;
    const auto thread = GetCurrentThread();
    if (want.kind == 2) {
        (void)rate;
        (void)frames;
        DWORD index = 0;
        if (!mmcss) mmcss = AvSetMmThreadCharacteristicsW(L"Pro Audio", &index);
        return mmcss && AvSetMmThreadPriority(mmcss, AVRT_PRIORITY_CRITICAL);
    }
    if (mmcss) AvRevertMmThreadCharacteristics(mmcss);
    mmcss = nullptr;
#elif defined(__APPLE__)
    const auto thread = ::pthread_self();
    const auto mach = pthread_mach_thread_np(thread);
    if (want.kind == 2) {
        mach_timebase_info_data_t timebase{};
        mach_timebase_info(&timebase);
        const double ticks =
            liveClassPeriodNs(want.periodNs, frames, rate) * timebase.denom / timebase.numer;
        const auto period = static_cast<std::uint32_t>(std::clamp(ticks, 1.0, double(UINT32_MAX)));
        thread_time_constraint_policy_data_t policy{};
        policy.period = period;
        policy.computation = std::max<std::uint32_t>(1, period / 3);
        policy.constraint = std::max(policy.computation, period / 2);
        policy.preemptible = TRUE;
        if (thread_policy_set(mach, THREAD_TIME_CONSTRAINT_POLICY,
                              reinterpret_cast<thread_policy_t>(&policy),
                              THREAD_TIME_CONSTRAINT_POLICY_COUNT) != KERN_SUCCESS)
            return false;
        // Read back, as Linux does: the thread has the constraint asked for.
        thread_time_constraint_policy_data_t got{};
        mach_msg_type_number_t count = THREAD_TIME_CONSTRAINT_POLICY_COUNT;
        boolean_t isDefault = FALSE;
        return thread_policy_get(mach, THREAD_TIME_CONSTRAINT_POLICY,
                                 reinterpret_cast<thread_policy_t>(&got), &count,
                                 &isDefault) == KERN_SUCCESS &&
               !isDefault && got.period == policy.period;
    }
    (void)thread_policy_set(mach, THREAD_STANDARD_POLICY, nullptr, THREAD_STANDARD_POLICY_COUNT);
#else
    (void)rate;
    (void)frames;
    const auto thread = ::pthread_self();
    if (want.kind == 2) {
        if (want.live.kind == ThreadPolicy::Kind::None) return true;
        return setThreadPolicy(thread, want.live) && threadPolicy(thread) == want.live;
    }
#endif
    if (want.background.kind == ThreadPolicy::Kind::None) return true;
    return static_cast<bool>(setThreadPolicy(thread, want.background));
}

std::int32_t currentCpu() {
#if defined(_WIN32)
    return static_cast<std::int32_t>(GetCurrentProcessorNumber());
#elif defined(__linux__)
    return static_cast<std::int32_t>(sched_getcpu());
#else
    return -1;
#endif
}

ThreadPolicy appliedClass() {
#if defined(_WIN32)
    return threadPolicy(GetCurrentThread());
#elif defined(__APPLE__)
    // The live class is a Mach time-constraint policy, which the QoS that
    // threadPolicy() reads does not show.
    thread_time_constraint_policy_data_t policy{};
    mach_msg_type_number_t count = THREAD_TIME_CONSTRAINT_POLICY_COUNT;
    boolean_t isDefault = FALSE;
    if (thread_policy_get(pthread_mach_thread_np(::pthread_self()), THREAD_TIME_CONSTRAINT_POLICY,
                          reinterpret_cast<thread_policy_t>(&policy), &count,
                          &isDefault) == KERN_SUCCESS &&
        !isDefault && policy.period > 0)
        return {ThreadPolicy::Kind::High, 0};
    return threadPolicy(::pthread_self());
#else
    return threadPolicy(::pthread_self());
#endif
}

}  // namespace supple::host::bridge
