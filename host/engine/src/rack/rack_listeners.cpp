// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "rack/rack_listeners.h"

#include <algorithm>
#include <string>
#include <utility>

namespace supple::engine::detail {

namespace sd = script::detail;

std::shared_ptr<const rack::ModuleType> probeModuleType() {
    static const auto t = [] {
        sd::InfoModel info;
        info.name = "Probe";
        info.id = std::string(kProbeModule);
        info.vendor = "Supple Audio";
        info.description = "rack.probe's listener.";
        sd::ParamModel seconds;
        seconds.key = seconds.member = "seconds";
        seconds.name = "Seconds";
        seconds.min = 0;
        seconds.max = kProbeMaxSeconds;
        seconds.def = 2;
        sd::PortModel in;
        in.key = in.member = "in";
        in.name = "In";
        in.signal = sd::PortModel::Signal::Cv;
        return rack::ModuleType::host(std::move(info), {seconds}, {in});
    }();
    return t;
}

void ProbeModule::process(const rack::HostContext& ctx) SUPPLE_RT {
    const script::Input& in = ctx.instance->inputMember(0);
    width = std::max(width, in.channels());
    const auto first = static_cast<int>(
        std::clamp<std::int64_t>(latencyOffset - frames_, 0, std::int64_t{ctx.frames}));
    for (int c = 0; c < kProbeChannels; ++c) {
        std::vector<float>& to = recorded[static_cast<std::size_t>(c)];
        for (int i = first; i < ctx.frames && to.size() < to.capacity(); ++i)
            to.push_back(static_cast<float>(in[c][i]));
    }
    frames_ += ctx.frames;
}

std::shared_ptr<const rack::ModuleType> captureModuleType() {
    static const auto t = [] {
        sd::InfoModel info;
        info.name = "Capture";
        info.id = std::string(kCaptureModule);
        info.vendor = "Supple Audio";
        info.description = "rack.capture's listener.";
        sd::ParamModel velocity;
        velocity.key = velocity.member = "use_velocity";
        velocity.name = "Use velocity";
        velocity.min = 0;
        velocity.max = 1;
        velocity.def = 0;
        std::vector<sd::PortModel> ports(3);
        const char* const keys[] = {"pitch", "gate", "velocity"};
        const char* const names[] = {"Pitch", "Gate", "Velocity"};
        const sd::PortModel::Signal signals[] = {sd::PortModel::Signal::Pitch,
                                                 sd::PortModel::Signal::Gate,
                                                 sd::PortModel::Signal::Unipolar};
        for (int k = 0; k < 3; ++k) {
            ports[k].key = ports[k].member = keys[k];
            ports[k].name = names[k];
            ports[k].signal = signals[k];
            ports[k].index = k;
        }
        return rack::ModuleType::host(std::move(info), {velocity}, std::move(ports));
    }();
    return t;
}

void CaptureModule::process(const rack::HostContext& ctx) SUPPLE_RT {
    const script::Input& pitch = ctx.instance->inputMember(0);
    const script::Input& gate = ctx.instance->inputMember(1);
    const script::Input& velocity = ctx.instance->inputMember(2);
    const bool useVelocity = ctx.instance->param(0) >= 0.5 && velocity.connected();
    const int voices = std::min(gate.channels(), kCaptureVoices);
    const int pitches = std::max(pitch.channels(), 1),
              velocities = std::max(velocity.channels(), 1);
    for (int i = 0; i < ctx.frames; ++i)
        for (int c = 0; c < kCaptureVoices; ++c) {
            auto& state = gates_[static_cast<std::size_t>(c)];
            if (!state.step(c < voices ? gate[c][i] : 0.0)) continue;
            const bool rise = state.high;
            if (events.size() == events.capacity()) {
                full = true;
                continue;
            }
            Event e;
            e.frame = frames + i;
            e.voice = c;
            e.on = rise;
            e.pitch = pitch[std::min(c, pitches - 1)][i];
            e.velocity = velocity[std::min(c, velocities - 1)][i];
            e.hasVelocity = useVelocity;
            events.push_back(e);
        }
    frames += ctx.frames;
}

}  // namespace supple::engine::detail
