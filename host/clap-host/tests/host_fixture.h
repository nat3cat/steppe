// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The fixture plug-ins of the tests, and a block to play through them.
#pragma once

#include <doctest/doctest.h>

#include <cstring>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "supple/host/bridge.h"
#include "supple/host/instance.h"
#include "supple/host/scan.h"
#include "supple/test/result.h"

namespace supple::host {

inline const std::filesystem::path kFixture = FIXTURE_CLAP_PATH;
inline const std::filesystem::path kVst3Fixture = FIXTURE_VST3_PATH;

inline PluginInfo find(const std::string& id) {
    auto list = requireValue(scan(std::span<const std::filesystem::path>(&kFixture, 1)));
    for (auto& p : list)
        if (p.id == id) return p;
    FAIL("fixture plugin not found: ", id);
    return {};
}

struct Buffers {
    std::vector<float> l, r, ol, orr;
    float* in[2];
    float* out[2];
    explicit Buffers(std::uint32_t n) : l(n), r(n), ol(n), orr(n) {
        in[0] = l.data();
        in[1] = r.data();
        out[0] = ol.data();
        out[1] = orr.data();
    }
    ProcessBlock block(std::uint32_t n, std::span<const Event> events = {}, bool withInput = true) {
        ProcessBlock b;
        b.inputs = withInput ? in : nullptr;
        b.inputChannels = withInput ? 2 : 0;
        b.outputs = out;
        b.outputChannels = 2;
        b.frames = n;
        b.events = events;
        return b;
    }
};

inline double gainClap(double db) {
    // The fixture uses ADR-0010 normalization: linear curve over -60..12 dB.
    return (db + 60.0) / 72.0;
}

inline PluginInfo findVst3(const std::string& name) {
    auto list = requireValue(scan(std::span<const std::filesystem::path>(&kVst3Fixture, 1)));
    for (auto& p : list)
        if (p.name == name) return p;
    FAIL("VST3 fixture plugin not found: ", name);
    return {};
}

inline std::unique_ptr<Instance> create(const PluginInfo& info, bool isolated = false,
                                        std::shared_ptr<BridgeProcess> bridge = {}) {
    if (isolated) setBridgeExecutable(BRIDGE_PATH);
    return requireValue(Instance::create(info, {}, isolated, std::move(bridge)));
}

inline void activateAndStart(Instance& p) {
    REQUIRE(p.activate(48000, 1, 64));
    REQUIRE(p.startProcessing());
}

inline void stopAndDeactivate(Instance& p) {
    p.stopProcessing();
    p.deactivate();
}

}  // namespace supple::host
