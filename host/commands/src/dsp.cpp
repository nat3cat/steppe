// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/commands/dsp.h"

#include "dsp_commands.h"

namespace supple::dsp_commands {

const char* const kGain = R"(#include <supple/script.h>

struct Gain : Effect {
    static constexpr Info info = {.name = "Gain", .id = "com.example.gain"};
    Param gain = decibels("Gain", -24, 24, 0).smoothed(20).help("The level change.");

    void process(Block& io) {
        for (int c = 0; c < io.channels; ++c)
            for (int i = 0; i < io.frames; ++i) io[c][i] *= dbToGain(gain.at(i));
    }
};
)";

void registerCommands(cmd::Registry& registry, Access app, const std::string& effect,
                      cmd::Exposure exposure) {
    registerScripts(registry, app, exposure);
    registerDspTest(registry, app, effect, exposure);
    registerDspExport(registry, app, exposure);
    registerDspPreview(registry, app, exposure);
}

}  // namespace supple::dsp_commands
