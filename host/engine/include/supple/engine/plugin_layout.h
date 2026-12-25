// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// How much of a plug-in's main ports a chain connects (ADR-0020): the pair always, the channels
// past it as far as the plug-in's pins go. The plan's warning and the FX window say it alike.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>

#include "supple/host/instance.h"

namespace supple::engine {

struct MainChannels {
    // Of the main input and output: how many there are, and how many of them, from the first on,
    // the pins name. A pin of 0 names one too: it is unconnected because someone said so.
    std::size_t in = 0, inNamed = 0, out = 0, outNamed = 0;

    bool allNamed() const { return in == inNamed && out == outNamed; }
    // "2 of 6 channels", or each side by itself where they differ; empty when all are named.
    std::string shortfall() const {
        const auto side = [](std::size_t named, std::size_t all, const char* what) {
            return std::to_string(named) + " of " + std::to_string(all) + " " + what;
        };
        if (allNamed()) return {};
        if (in == out && inNamed == outNamed) return side(inNamed, in, "channels");
        if (in == inNamed) return side(outNamed, out, "output channels");
        if (out == outNamed) return side(inNamed, in, "input channels");
        return side(inNamed, in, "input and ") + side(outNamed, out, "output channels");
    }
};

// `inPins` and `outPins`: the lengths of PinMap::in and out.
inline MainChannels mainChannels(const host::PluginPorts& ports, std::size_t inPins,
                                 std::size_t outPins) {
    MainChannels all{.in = ports.in, .out = std::size_t{ports.out} + ports.outPastPair};
    all.inNamed = std::min(all.in, std::max<std::size_t>(2, inPins));
    all.outNamed = std::min(all.out, std::max<std::size_t>(2, outPins));
    return all;
}

}  // namespace supple::engine
