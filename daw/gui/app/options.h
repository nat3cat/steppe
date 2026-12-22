// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The app's command line (docs/specs/gui.md#starting-and-the-command-line).
#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "supple/ui/theme.h"

namespace supple::gui {

struct Options {
    std::filesystem::path project, workdir, socket, snapshot;
    std::vector<std::filesystem::path> pluginPath;
    std::string instance = "default";
    bool offscreen = false, bench = false, serve = true;
    bool script = false;  // move the lanes' viewport every frame
    bool dummyMidi = false;
    int width = 1280, height = 800;
    int frames = 0;                      // draw this many and stop; 0: run until closed
    int generate = 0;                    // tracks of a generated session
    double idleSeconds = 0;              // then measure the CPU an idle app takes
    double viewStart = -1, viewPps = 0;  // the lanes' first viewport
    std::string audio;                   // jack | portaudio | dummy | none; empty: the saved device
    std::optional<ui::Design> design;    // for this run only
    // Run in order once the project and its UI state are loaded: an action id,
    // optionally followed by a space and a JSON object of its prompted inputs.
    std::vector<std::string> actions;
    // Whether changed settings are saved for the user (never offscreen).
    bool saveSettings = true;

    // Someone is at the window: it may open dialogs and start their device.
    bool interactive() const { return !offscreen && frames == 0; }
};

// Nothing when the arguments make no sense: print usageText().
std::optional<Options> parseOptions(int argc, const char* const* argv);
std::string usageText();

}  // namespace supple::gui
