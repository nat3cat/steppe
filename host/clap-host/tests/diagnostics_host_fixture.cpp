// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A program that hosts plug-ins under the diagnostics frontend, as the engine does, and then
// faults, for host_inventory.py:
//   <diagnostics folder> loaded         some plug-ins in this process
//   <diagnostics folder> bridged <n>... each <n> in a bridge of its own: the crash plug-in, told to
//                                       misbehave in mode n (fixture_plugins.cpp)
//   <diagnostics folder> shared         a healthy plug-in and a crashing one in one bridge
//   <diagnostics folder> killed         a bridge the host is running is ended with the host
#include <supple/diagnostics/frontend.h>
#include <supple/host/bridge.h>
#include <supple/host/instance.h>
#include <supple/host/scan.h>

#include <array>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <thread>

#include "fixture_fault.h"

namespace {
using supple::host::Instance;
using supple::host::PluginInfo;

// The crash plug-in misbehaves in its next process(), and the host sees its bridge end. The
// report's incident is printed, "none" where the host was given none.
bool misbehave(const PluginInfo& info, double mode,
               std::shared_ptr<supple::host::BridgeProcess> shared = nullptr) {
    auto made = Instance::create(info, {}, true, std::move(shared));
    if (!made) {
        std::fprintf(stderr, "%s\n", made.error().toString().c_str());
        return false;
    }
    Instance& instance = **made;
    if (!instance.activate(48000.0, 1, 64) || !instance.startProcessing()) return false;
    if (!instance.setParam(1, mode)) return false;
    std::array<float, 64> in{}, out{};
    const float* inputs[1]{in.data()};
    float* outputs[1]{out.data()};
    supple::host::ProcessBlock block;
    block.inputs = inputs;
    block.outputs = outputs;
    block.inputChannels = block.outputChannels = 1;
    block.frames = 64;
    // Mode 2 hangs: only this instance's calls get a short deadline, which ends it.
    if (mode == 2.0) instance.setCallDeadlineMs(200);
    (void)instance.process(block);
    if (mode == 5.0) {
        // It passes this block and faults when the bridge destroys it, as the host lets go.
        made->reset();
        return true;
    }
    // Asking observes the end; a bridge that is still going down, or that hangs, is asked again.
    std::string incident = instance.bridgeIncident();
    for (int i = 0; i < 6000 && instance.bridgePid() > 0; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
        incident = instance.bridgeIncident();
    }
    std::printf("mode %g incident %s\n", mode, incident.empty() ? "none" : incident.c_str());
    std::fflush(stdout);
    return instance.failed();
}

int body(int argc, char** argv) {
    const std::filesystem::path path = FIXTURE_CLAP_PATH;
    auto found = supple::host::scan(std::span<const std::filesystem::path>(&path, 1));
    if (!found) return 2;
    const auto find = [&](const char* id) {
        for (const auto& info : *found)
            if (info.id == id) return info;
        return PluginInfo{};
    };
    const auto gain = find("com.suppleaudio.test.gain"), crash = find("com.suppleaudio.test.crash");
    // A bridge a loaded machine is slow to run still gets to its fault.
    supple::host::setBridgeDeadlineMs(60'000);
    supple::host::setBridgeExecutable(BRIDGE_PATH);
    const std::string mode = argv[2];
    if (mode == "bridged") {
        for (int i = 3; i < argc; ++i)
            if (!misbehave(crash, std::atof(argv[i]))) {
                std::fprintf(stderr, "mode %s was not seen by the host\n", argv[i]);
                return 7;
            }
    } else if (mode == "shared") {
        auto process = supple::host::createBridgeProcess();
        if (!process) return 10;
        auto healthy = Instance::create(gain, {}, true, *process);
        if (!healthy || !(*healthy)->activate(48000.0, 1, 64)) return 11;
        if (!misbehave(crash, 4.0, *process)) return 7;
        healthy->reset();
    } else if (mode == "killed") {
        static auto bridged = Instance::create(gain, {}, true);
        if (!bridged) {
            std::fprintf(stderr, "%s\n", bridged.error().toString().c_str());
            return 12;
        }
    } else {
        // One active, one only created, one that was created and destroyed before the fault.
        static auto active = Instance::create(gain, {});
        static auto idle = Instance::create(crash, {});
        if (!active || !idle || !(*active)->activate(48000.0, 64, 64)) return 3;
        if (!Instance::create(gain, {})) return 5;
    }
    supple::test::badWrite();
    return 0;
}
}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) return 1;
    return supple::diagnostics::runFrontend(argc, argv, supple::diagnostics::Role::Fixture, body,
                                            {std::filesystem::path(argv[1])});
}
