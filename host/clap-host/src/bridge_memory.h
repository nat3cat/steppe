// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Internal: the memory a host and its bridge share for one activated instance: blocks, their
// events and the commands of the audio thread. The pointer-free layout is common to all
// platforms. Linux uses memfd, macOS unlinked shm, Windows a pagefile mapping.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <type_traits>

#include "supple/host/process.h"

namespace supple::host::bridge {

inline constexpr std::uint32_t kMagic = 0x31474253;  // "SBG1"
inline constexpr std::uint32_t kMaxEvents = 2048;
inline constexpr std::uint32_t kMaxOutEvents = 1024;

// The period the live class is sized for (macOS's time constraint), in ns:
// the device's, as the header carries it, whatever rate the plug-in was
// activated at (oversampling makes it 2 or 4 times the device's); without
// one, a block of `frames` at the activation's `rate`.
inline double liveClassPeriodNs(std::uint32_t livePeriodNs, std::uint32_t frames, double rate) {
    if (livePeriodNs) return livePeriodNs;
    return rate > 0 ? frames / rate * 1e9 : 0.0;
}

// Both endpoints use this native, pointer-free ABI; Layout accounts for its
// v6 size. Control-plane idle events encode each field without ABI padding.
static_assert(std::is_trivially_copyable_v<OutputEvent>);
static_assert(std::is_standard_layout_v<OutputEvent>);
static_assert(sizeof(OutputEvent) == 40);

// Commands the host runs on the bridge's audio thread, in order.
enum class Cmd : std::uint32_t { Process = 1, StartProcessing, StopProcessing, Reset, Flush, Quit };

struct Header {
    std::uint32_t magic, version;
    std::uint32_t maxFrames, inChannels, outChannels;
    std::uint32_t keyChannels, keyActive;            // the sidechain input (ADR-0020)
    std::uint32_t auxOutChannels;                    // auxiliary outputs
    alignas(64) std::atomic<std::uint32_t> request;  // bumped by the host (futex word)
    alignas(64) std::atomic<std::uint32_t> done;     // = request when finished (futex word)
    alignas(64) std::uint32_t cmd;
    std::uint32_t frames;
    std::int64_t steadyTime;
    std::uint64_t leftOut;           // this and the next two: ProcessBlock's of these names
    std::uint32_t askRest, stirred;  // 1: so
    std::uint32_t result;            // 1: ok
    std::uint32_t hasTransport;
    std::uint32_t hasKey;  // this block carries a key (else the plug-in gets silence)
    Transport transport;
    std::uint32_t eventCount;
    // Process: whether the host passed a sink, and the room it has left (at
    // most kMaxOutEvents), so the bridged plug-in sees the same pushes accepted
    // and refused as it would in process (ADR-0068).
    std::uint32_t outSink, outEventCapacity;
    std::uint32_t outEventCount, outEventsDropped, outEventsUnsupported;
    std::uint32_t processing;  // the plugin's processing state after the command
    std::uint64_t restsFor;    // Process: Instance::restsFor()
    // Every command: the class the audio thread runs it in (ADR-0012,
    // ADR-0081). audioClass 1: background, ThreadPolicy kind and priority in
    // audioPolicy/audioPriority (kind 0, None, keeps the current one); 2: live,
    // the callback's class (Linux: livePolicy/livePriority; macOS: a
    // time-constraint policy for livePeriodNs; Windows: MMCSS Pro Audio); 0:
    // unchanged.
    std::uint32_t audioPolicy, audioPriority;
    std::uint32_t audioClass, livePolicy, livePriority;
    // The device period in nanoseconds while an engine runs (0: none, the
    // live class then takes the command's block at the activation rate). A
    // duration: an oversampled plug-in's rate is not the device's.
    std::uint32_t livePeriodNs;
    // The bridge, with each answer: 1 when the thread did not get the class
    // last asked for (it keeps what it had), else 0.
    std::uint32_t classRefused;
    // The command's timing (ADR-0081 diagnostics), steady-clock nanoseconds,
    // one clock for both processes: posted by the host just before its wake,
    // seen and finished by the bridge's audio thread.
    std::int64_t postedNs, seenNs, finishedNs;
    // The bridge's audio thread with each answer: the CPU it ran the command
    // on (-1 unknown), how often it has changed CPU since it started, and
    // its class as read back after it last took one (ThreadPolicy kind and
    // priority; on macOS and Windows the kind the platform class maps to:
    // High for a time-constraint policy or MMCSS).
    std::int32_t cpu;
    std::uint32_t migrations;
    std::uint32_t appliedPolicy, appliedPriority;
};
static_assert(std::atomic<std::uint32_t>::is_always_lock_free);

// Offsets of the arenas and buffers in the region.
struct Layout {
    std::size_t events, outEvents, inAudio, keyAudio, outAudio, auxOutAudio, size;
    std::uint32_t maxFrames, inChannels, outChannels, keyChannels, auxOutChannels;
    Layout(std::uint32_t frames, std::uint32_t in, std::uint32_t out, std::uint32_t key = 0,
           std::uint32_t auxOut = 0)
        : maxFrames(frames),
          inChannels(in),
          outChannels(out),
          keyChannels(key),
          auxOutChannels(auxOut) {
        auto align = [](std::size_t n) { return (n + 63) & ~std::size_t{63}; };
        events = align(sizeof(Header));
        outEvents = align(events + sizeof(Event) * kMaxEvents);
        inAudio = align(outEvents + sizeof(OutputEvent) * kMaxOutEvents);
        keyAudio = align(inAudio + sizeof(float) * in * frames);
        outAudio = align(keyAudio + sizeof(float) * key * frames);
        auxOutAudio = align(outAudio + sizeof(float) * out * frames);
        size = align(auxOutAudio + sizeof(float) * auxOut * frames);
    }
};

}  // namespace supple::host::bridge
