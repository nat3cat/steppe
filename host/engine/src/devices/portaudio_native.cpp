// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <algorithm>
#include <cerrno>
#include <cstring>
#include <mutex>
#include "devices/portaudio_api.h"
#include "realtime/hybrid_cpus.h"
#if defined(__APPLE__)
#include <CoreAudio/CoreAudio.h>
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <mach/thread_policy.h>
#include <os/workgroup.h>
#include <pa_mac_core.h>
#include <pthread.h>
#elif defined(_WIN32)
#include <windows.h>

#include <asiosys.h>

#include <asio.h>
#include <avrt.h>
#include <pa_win_wasapi.h>
#endif
namespace supple::engine::detail {
#if defined(__APPLE__) || defined(_WIN32)
namespace {
std::mutex initializationMutex;
PaError initialize() {
    std::lock_guard lock(initializationMutex);
    return Pa_Initialize();
}
PaError terminate() {
    std::lock_guard lock(initializationMutex);
    return Pa_Terminate();
}
#if defined(__APPLE__)
double deviceRate(PaStream* stream, PaDeviceIndex) {
    AudioDeviceID device = PaMacCore_GetStreamOutputDevice(stream);
    AudioObjectPropertyAddress address{kAudioDevicePropertyNominalSampleRate,
                                       kAudioObjectPropertyScopeGlobal,
                                       kAudioObjectPropertyElementMain};
    Float64 rate = 0;
    UInt32 size = sizeof(rate);
    return AudioObjectGetPropertyData(device, &address, 0, nullptr, &size, &rate) == noErr ? rate
                                                                                           : 0;
}
void* streamInfo(PaHostApiTypeId type, bool changeRate) {
    if (type != paCoreAudio || !changeRate) return nullptr;
    // Input and output share these flags, as PortAudio requires for duplex.
    static PaMacCoreStreamInfo info = [] {
        PaMacCoreStreamInfo setup{};
        PaMacCore_SetupStreamInfo(&setup, paMacCoreChangeDeviceParameters);
        return setup;
    }();
    return &info;
}
// One thread joins at most one device workgroup; its token lives with the
// thread so leave() needs nothing but the thread.
thread_local os_workgroup_join_token_s joinToken;
thread_local const void* joinedGroup = nullptr;
class MacWorkgroup final : public AudioWorkgroup {
  public:
    MacWorkgroup(os_workgroup_t group, bool owned) : group_(group), owned_(owned) {}
    ~MacWorkgroup() override {
        if (owned_) os_release(group_);
    }
    int maxParallelThreads() const override {
        return os_workgroup_max_parallel_threads(group_, nullptr);
    }
    Status join() override {
        if (joinedGroup)
            return Error("workgroup.join", "the thread already joined an audio workgroup",
                         std::to_string(EALREADY), "report this; helpers join once");
        const int result = os_workgroup_join(group_, &joinToken);
        if (result != 0)
            return Error(
                "workgroup.join",
                "joining the device audio workgroup failed: " + std::string(std::strerror(result)),
                std::to_string(result),
                result == EINVAL ? "the device's workgroup was cancelled or the thread has no "
                                   "real-time policy; restart the engine"
                                 : "restart the engine; processing continues on time-constraint "
                                   "threads");
        joinedGroup = this;
        return okStatus();
    }
    void leave() noexcept override {
        if (joinedGroup != this) return;
        os_workgroup_leave(group_, &joinToken);
        joinedGroup = nullptr;
    }

  private:
    os_workgroup_t group_;
    bool owned_;
};
Result<std::shared_ptr<AudioWorkgroup>> deviceWorkgroup(PaStream* stream) {
    const AudioDeviceID device = PaMacCore_GetStreamOutputDevice(stream);
    if (device == kAudioObjectUnknown)
        return Error("workgroup.unavailable", "PortAudio did not report the output device", {},
                     "restart the engine");
    AudioObjectPropertyAddress address{kAudioDevicePropertyIOThreadOSWorkgroup,
                                       kAudioObjectPropertyScopeGlobal,
                                       kAudioObjectPropertyElementMain};
    os_workgroup_t group = nullptr;
    UInt32 size = sizeof(group);
    const OSStatus status = AudioObjectGetPropertyData(device, &address, 0, nullptr, &size, &group);
    if (status != noErr || !group)
        return Error("workgroup.unavailable",
                     "CoreAudio did not provide the device's IO workgroup (OSStatus " +
                         std::to_string(status) + ")",
                     std::to_string(status),
                     "helper threads run without it; use another output device or restart");
    // The property's reference is not released: its ownership is undocumented,
    // and a leaked reference per stream is harmless where a double release is not.
    return std::shared_ptr<AudioWorkgroup>(new MacWorkgroup(group, false));
}
#elif defined(_WIN32)
double deviceRate(PaStream*, PaDeviceIndex device) {
    const auto* info = Pa_GetDeviceInfo(device);
    const auto* host = info ? Pa_GetHostApiInfo(info->hostApi) : nullptr;
    ASIOSampleRate rate = 0;
    return host && host->type == paASIO && ASIOGetSampleRate(&rate) == ASE_OK ? rate : 0;
}
void* streamInfo(PaHostApiTypeId type, bool) {
    if (type != paWASAPI) return nullptr;
    // Shared mode runs at the mix format's rate: let Windows convert any other.
    // PortAudio would run its callback as an MMCSS "Audio" task, below the
    // engine's own "Pro Audio" threads: ask for the same task.
    static PaWasapiStreamInfo info = [] {
        PaWasapiStreamInfo setup{};
        setup.size = sizeof(setup);
        setup.hostApiType = paWASAPI;
        setup.version = 1;
        setup.flags = paWinWasapiAutoConvert | paWinWasapiThreadPriority;
        setup.threadPriority = eThreadPriorityProAudio;
        return setup;
    }();
    return &info;
}
// The logical processors by core and efficiency class, or none when the layout
// is incomplete, unexpected or partly reserved for exclusive use. `system`: the
// active processors of the only group. Parked processors count: parking
// follows the load of the moment.
std::vector<HybridCpu> hybridCpus(DWORD_PTR system) {
    ULONG length = 0;
    (void)GetSystemCpuSetInformation(nullptr, 0, &length, nullptr, 0);
    std::vector<std::byte> buffer(length);
    if (!length ||
        !GetSystemCpuSetInformation(reinterpret_cast<PSYSTEM_CPU_SET_INFORMATION>(buffer.data()),
                                    length, &length, nullptr, 0))
        return {};
    std::vector<HybridCpu> cpus;
    DWORD_PTR listed = 0;
    for (ULONG at = 0; at < length;) {
        // The entries are variable-sized, and unknown types are skipped.
        SYSTEM_CPU_SET_INFORMATION entry{};
        if (length - at < sizeof(entry)) return {};
        std::memcpy(&entry, buffer.data() + at, sizeof(entry));
        if (entry.Size < sizeof(entry) || entry.Size > length - at) return {};
        at += entry.Size;
        if (entry.Type != CpuSetInformation) continue;
        const auto& cpu = entry.CpuSet;
        if (cpu.Group != 0 || cpu.LogicalProcessorIndex >= sizeof(system) * 8 || cpu.Allocated)
            return {};
        listed |= DWORD_PTR{1} << cpu.LogicalProcessorIndex;
        cpus.push_back({cpu.LogicalProcessorIndex, cpu.CoreIndex, cpu.EfficiencyClass});
    }
    if (listed != system) return {};
    return cpus;
}
// Ideal processors are hints: the scheduler still moves a thread when its own
// is busy. Anyone who narrowed this process or its helpers, by affinity or by
// CPU Sets, already chose where they run, so nothing is hinted then.
std::size_t hintLiveThreads(std::span<const std::thread::native_handle_type> live) {
    DWORD_PTR process = 0, system = 0;
    ULONG sets = 0;
    if (live.empty() || GetActiveProcessorGroupCount() != 1 ||
        !GetProcessAffinityMask(GetCurrentProcess(), &process, &system) || process != system ||
        !GetProcessDefaultCpuSets(GetCurrentProcess(), nullptr, 0, &sets) || sets != 0)
        return 0;
    for (const auto thread : live) {
        GROUP_AFFINITY affinity{};
        if (!GetThreadGroupAffinity(thread, &affinity) || affinity.Group != 0 ||
            affinity.Mask != system || !GetThreadSelectedCpuSets(thread, nullptr, 0, &sets) ||
            sets != 0)
            return 0;
    }
    return hintAllOrNone(preferredHelperCpus(hybridCpus(system), live.size()),
                         [&](std::size_t helper, unsigned cpu, unsigned& previous) {
                             PROCESSOR_NUMBER ideal{}, before{};
                             ideal.Number = static_cast<BYTE>(cpu);
                             if (!SetThreadIdealProcessorEx(live[helper], &ideal, &before))
                                 return false;
                             previous = before.Number;
                             return true;
                         });
}
#endif
const PortAudioApi api{initialize,
                       terminate,
                       Pa_GetErrorText,
                       Pa_GetHostApiCount,
                       Pa_GetDefaultHostApi,
                       Pa_GetHostApiInfo,
                       Pa_GetDeviceCount,
                       Pa_GetDeviceInfo,
                       Pa_IsFormatSupported,
                       Pa_OpenStream,
                       Pa_SetStreamFinishedCallback,
                       Pa_StartStream,
                       Pa_StopStream,
                       Pa_CloseStream,
                       Pa_GetStreamInfo,
                       Pa_IsStreamActive,
                       deviceRate,
                       true,
                       true,
#if defined(__APPLE__)
                       deviceWorkgroup,
#else
                       nullptr,
#endif
                       true,
                       streamInfo,
#if defined(_WIN32)
                       hintLiveThreads};
#else
                       nullptr};
#endif
#if defined(_WIN32)
thread_local HANDLE mmcss = nullptr;
#endif
}  // namespace
#endif
#if defined(__APPLE__)
std::shared_ptr<AudioWorkgroup> wrapOsWorkgroup(void* workgroup, bool owned) {
    return std::make_shared<MacWorkgroup>(static_cast<os_workgroup_t>(workgroup), owned);
}
#endif
const PortAudioApi* nativePortAudioApi() {
#if defined(__APPLE__) || defined(_WIN32)
    return &api;
#else
    return nullptr;
#endif
}
Status prepareDeviceThread(double rate, std::uint32_t block, bool live) {
#if defined(_WIN32)
    (void)rate;
    (void)block;
    // When WASAPI gets its Pro Audio task, PortAudio leaves the callback at
    // normal, between live helpers and render-ahead work. ASIO sets its own.
    DWORD index = 0;
    mmcss = AvSetMmThreadCharacteristicsW(L"Pro Audio", &index);
    if (!mmcss ||
        !AvSetMmThreadPriority(mmcss, live ? AVRT_PRIORITY_CRITICAL : AVRT_PRIORITY_LOW)) {
        const auto code = GetLastError();
        if (mmcss) AvRevertMmThreadCharacteristics(mmcss);
        mmcss = nullptr;
        return Error("engine.audio_policy", "MMCSS Pro Audio setup failed: " + std::to_string(code),
                     {}, "use Audio processing threads Limit 1 or check the Windows audio service");
    }
    return okStatus();
#elif defined(__APPLE__)
    // Apply on the owning thread. The period comes from the opened device,
    // avoiding QoS's inability to elevate another pthread (ADR-0035).
    mach_timebase_info_data_t timebase{};
    mach_timebase_info(&timebase);
    const double ticks = double(block) / rate * 1e9 * timebase.denom / timebase.numer;
    const auto period = static_cast<std::uint32_t>(std::clamp(ticks, 1.0, double(UINT32_MAX)));
    thread_time_constraint_policy_data_t policy{};
    policy.period = period;
    policy.computation = std::max<std::uint32_t>(1, period / (live ? 3 : 6));
    policy.constraint = std::max(policy.computation, period / 2);
    policy.preemptible = TRUE;
    const auto thread = pthread_mach_thread_np(pthread_self());
    const auto result = thread_policy_set(thread, THREAD_TIME_CONSTRAINT_POLICY,
                                          reinterpret_cast<thread_policy_t>(&policy),
                                          THREAD_TIME_CONSTRAINT_POLICY_COUNT);
    if (result != KERN_SUCCESS)
        return Error("engine.audio_policy",
                     "device time-constraint setup failed: " + std::to_string(result), {},
                     "use Audio processing threads Limit 1 or choose another device block size");
    thread_time_constraint_policy_data_t effective{};
    mach_msg_type_number_t count = THREAD_TIME_CONSTRAINT_POLICY_COUNT;
    boolean_t useDefault = FALSE;
    if (thread_policy_get(thread, THREAD_TIME_CONSTRAINT_POLICY,
                          reinterpret_cast<thread_policy_t>(&effective), &count,
                          &useDefault) != KERN_SUCCESS ||
        useDefault || effective.period != policy.period ||
        effective.computation != policy.computation || effective.constraint != policy.constraint) {
        (void)thread_policy_set(thread, THREAD_STANDARD_POLICY, nullptr,
                                THREAD_STANDARD_POLICY_COUNT);
        return Error("engine.audio_policy", "device time-constraint policy could not be verified",
                     {},
                     "use Audio processing threads Limit 1 or choose another device block size");
    }
    return okStatus();
#else
    (void)rate;
    (void)block;
    (void)live;
    return okStatus();
#endif
}
void releaseDeviceThread() {
#if defined(_WIN32)
    if (mmcss) AvRevertMmThreadCharacteristics(mmcss);
    mmcss = nullptr;
#elif defined(__APPLE__)
    (void)thread_policy_set(pthread_mach_thread_np(pthread_self()), THREAD_STANDARD_POLICY, nullptr,
                            THREAD_STANDARD_POLICY_COUNT);
#endif
}
}  // namespace supple::engine::detail
