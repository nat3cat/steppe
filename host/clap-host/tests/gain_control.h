// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The test gain's control extension: hooks a test calls on an in-process
// com.suppleaudio.test.gain (fixture_plugins.cpp) to act as its editor, read
// what the host delivered, or make its next patch misbehave. The fixture
// fills this layout and the tests read it, so both see one definition.
#pragma once

#include <clap/clap.h>

#include <cstdint>

namespace supple::test {

inline constexpr const char kGainControlId[] = "supple.test.gain-control";

struct GainControl {
    // An editor edit: sets the gain to a value (dB) and reports it, inside a
    // gesture, with these event flags at the next flush or block.
    void (*edit)(const clap_plugin_t*, double, std::uint32_t);
    // How many values the host delivered: parameter events and applied
    // patches.
    std::uint32_t (*deliveries)(const clap_plugin_t*);
    // Picks the latency (true: 64 samples) and requests a restart.
    void (*latency)(const clap_plugin_t*, bool);
    // How many gain instances this library has made.
    std::uint32_t (*creates)();
    // The rescan flags a later applied patch reports (0: none).
    void (*patchRescan)(const clap_plugin_t*, std::uint32_t);
    // What the next applied patch does besides its values, once: 1 reports
    // another latency without a restart, 2 asks the host to clear the gain's
    // automation, 3 asks to process, 4 asks to process and fails the
    // activation that follows.
    void (*patchEffect)(const clap_plugin_t*, std::uint32_t);
    // A hand on the editor's gain knob: sets it to `db` at once and reports
    // it at the next block, opening the gesture first (`what` & 1) and
    // closing it after (`what` & 2); a gesture can span many calls. With `what` & 4 the
    // hand moves nothing: `db` is ignored.
    void (*hand)(const clap_plugin_t*, double db, std::uint32_t what);
};

// The plug-in's control extension, or null when it has none.
inline const GainControl* gainControlOf(const clap_plugin_t* plugin) {
    return static_cast<const GainControl*>(plugin->get_extension(plugin, kGainControlId));
}

}  // namespace supple::test
