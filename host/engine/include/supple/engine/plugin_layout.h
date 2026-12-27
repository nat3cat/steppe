// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What a plug-in's ports mean where it plays. How much of its main ports, and of its key while
// something keys it, a chain connects (ADR-0020): the pair always, the channels past it as far as
// the plug-in's pins go. The plan's warning and the FX window say it alike.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>

#include "supple/host/instance.h"

namespace supple::engine {

// Whether it has a dry sound, which its wet level mixes it with: what goes in. Its catalogue entry
// doesn't say so: there are instruments that sound goes into, a vocoder for one.
inline bool mixesDry(const host::PluginPorts& ports) { return ports.in > 0 || ports.out == 0; }

struct MainChannels {
    // Of the main input and output: how many there are, and how many of them, from the first on,
    // the pins name. A pin of 0 names one too: it is unconnected because someone said so.
    std::size_t in = 0, inNamed = 0, out = 0, outNamed = 0, key = 0, keyNamed = 0;

    bool allNamed() const { return in == inNamed && out == outNamed && key == keyNamed; }
    // "2 of 6 channels", or each side by itself where they differ; empty when all are named.
    std::string shortfall() const {
        const std::string main = mainShortfall();
        if (key == keyNamed) return main;
        return main + (main.empty() ? "" : " and ") + side(keyNamed, key, "key channels");
    }

  private:
    static std::string side(std::size_t named, std::size_t all, const char* what) {
        return std::to_string(named) + " of " + std::to_string(all) + " " + what;
    }
    std::string mainShortfall() const {
        if (in == inNamed && out == outNamed) return {};
        if (in == out && inNamed == outNamed) return side(inNamed, in, "channels");
        if (in == inNamed) return side(outNamed, out, "output channels");
        if (out == outNamed) return side(inNamed, in, "input channels");
        return side(inNamed, in, "input and ") + side(outNamed, out, "output channels");
    }
};

// `inPins` and `outPins`: the lengths of PinMap::in and out. `keyNamed`: how many channels of its
// key are, with what key routes name; 0 while nothing keys it.
inline MainChannels mainChannels(const host::PluginPorts& ports, std::size_t inPins,
                                 std::size_t outPins, std::size_t keyNamed = 0) {
    MainChannels all{.in = ports.in, .out = std::size_t{ports.out} + ports.outPastPair};
    all.inNamed = std::min(all.in, std::max<std::size_t>(2, inPins));
    all.outNamed = std::min(all.out, std::max<std::size_t>(2, outPins));
    if (keyNamed > 0) {
        all.key = ports.key;
        all.keyNamed = std::min(all.key, std::max<std::size_t>(2, keyNamed));
    }
    return all;
}

}  // namespace supple::engine
