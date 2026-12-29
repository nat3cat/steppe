// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What rack.probe and rack.capture put in a rack to hear it.
#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string_view>
#include <vector>

#include "supple/rack/host_modules.h"
#include "supple/rack/schedule.h"

namespace supple::engine::detail {

// rack.probe's listener (never saved, in no catalog but a probe's): records
// the first kProbeChannels channels (voices) of its input, `seconds` (its
// knob) long, in device time: rack.probe's window of up to 10 song seconds lasts
// that over the lowest master playrate (0.25) at most, and a little more.
inline constexpr std::string_view kProbeModule = "com.suppleaudio.rack.probe";
inline constexpr int kProbeChannels = 4;
inline constexpr double kProbeMaxSeconds = 41;
// What rack.probe's listeners may hold in all: each of up to 8 ports reserves kProbeChannels
// float channels of the device seconds it needs. 512 MiB is a little more than the most a probe
// held before the playrate fix, 8 ports of 10.01 s at the schema's top rate of 384 kHz (492 MB),
// so every probe that worked then still works; a window that needs more than this (a low master
// playrate, many ports and a high project rate) is refused (rack.probe_size).
inline constexpr std::size_t kProbeBudgetBytes = std::size_t{512} << 20;
// The frames one listener reserves for `deviceSeconds`, with the rack grid's slack: what
// RackPool::module reserves and what the budget counts, written once.
inline std::size_t probeListenerFrames(double deviceSeconds, double sampleRate) {
    return static_cast<std::size_t>(std::ceil(deviceSeconds * sampleRate)) + rack::kGrid;
}
inline std::size_t probeListenerBytes(std::size_t ports, double deviceSeconds, double sampleRate) {
    return ports * kProbeChannels * sizeof(float) * probeListenerFrames(deviceSeconds, sampleRate);
}
std::shared_ptr<const rack::ModuleType> probeModuleType();
class ProbeModule final : public rack::HostModule {
  public:
    void process(const rack::HostContext& ctx) SUPPLE_RT override;
    void reserve(std::size_t frames) {
        for (auto& c : recorded) c.reserve(frames);
    }
    std::array<std::vector<float>, kProbeChannels> recorded;
    int width = 0;  // the most channels its input had
    // timelineShift + upstream arrival at its input: what comes before is of before the window.
    std::int64_t latencyOffset = 0;

  private:
    std::int64_t frames_ = 0;  // processed so far
};

// rack.capture's listener (never saved, in no catalog but a capture's): the
// notes on its pitch, gate and velocity inputs, voice by voice (a gate's rise
// past 0.5 starts one, its fall below 0.25 ends it), as events in time order.
// Its knob `use_velocity` (0 or 1): whether its velocity input is used.
inline constexpr std::string_view kCaptureModule = "com.suppleaudio.rack.capture";
inline constexpr int kCaptureVoices = 16;
inline constexpr std::size_t kCaptureEvents = 1 << 16;
std::shared_ptr<const rack::ModuleType> captureModuleType();
class CaptureModule final : public rack::HostModule {
  public:
    struct Event {
        std::int64_t frame = 0;  // from the render's start
        int voice = 0;
        bool on = false;
        double pitch = 0, velocity = 0;
        bool hasVelocity = false;
    };
    void process(const rack::HostContext& ctx) SUPPLE_RT override;
    void reserve() { events.reserve(kCaptureEvents); }
    std::vector<Event> events;
    std::int64_t frames = 0;         // processed so far
    std::int64_t latencyOffset = 0;  // timelineShift + upstream arrival at capture inputs
    bool full = false;               // events were dropped
  private:
    std::array<rack::host::NoteGate, kCaptureVoices> gates_{};
};

}  // namespace supple::engine::detail
