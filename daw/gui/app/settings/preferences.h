// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// App-wide settings, never project state: saved in
// <config>/<slug>/preferences.json (supple.preferences/1.14) and applied to
// the engine. PreferencesDialog edits them; the render, audio device and sync
// dialogs and the safe load keep their choices here too.
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "settings/audio_settings.h"
#include "supple/engine/app.h"
#include "supple/json/config.h"

namespace supple::gui {

// A choice kept for one exact build of a plug-in (opt-in, listed in Preferences).
struct RememberedLoad {
    std::string format, id, buildId;    // the key: the build is the plug-in's binary identity
    std::string mode;                   // "normal", "bridge" or "disable"
    std::string name, vendor, version;  // for the Preferences list only
    std::int64_t rememberedMs = 0;
    bool operator==(const RememberedLoad&) const = default;
};

struct Preferences {
    model::Monitor defaultMonitor = model::Monitor::On;
    unsigned audioThreads = 0;  // Automatic; otherwise limit 1..64, including each executor
    // Fit live and background work to hybrid CPUs where supported; off, the system places it.
    bool hybridScheduling = true;
    bool lockMemory = false;
    bool preventDeepIdle = false;
    std::filesystem::path renderDirectory{};  // empty: the app's default (mediaHome())
    bool copyImports = true;  // imported audio is copied into the project's media folder
    // A recording pass over an item is a new take of it; off, it is laid on top
    // as an item (ADR-0014).
    bool stackRecordedTakes = true;
    double clickVolumeDb = engine::MetronomeSettings{}.volumeDb;  // of the metronome, -60..6
    // Moving, copying and cutting an item takes along what its track's automation plays over it.
    bool automationFollowsItems = true;
    AudioDeviceSettings audio;      // the device the engine starts with
    bool renderOpenFolder = false;  // open the render folder when a render finishes
    engine::SyncSettings sync;      // external sync and LTC output (ADR-0070)
    // Where third-party plug-ins left on inherit run (ADR-0081).
    model::Isolation pluginIsolation = model::Isolation::InProcess;
    // Applied without asking when a crash report points at that build.
    std::vector<RememberedLoad> rememberedLoads;

    static std::filesystem::path defaultFile(std::string_view slug);
    static json::Loaded<Preferences> load(const std::filesystem::path& file);
    Status check() const;  // whether every value is one save() may write
    Status save(const std::filesystem::path& file) const;
    bool operator==(const Preferences&) const = default;
};

// The preferences while the app runs. UI thread only.
class PreferencesStore {
  public:
    // Applies `values` to the engine. `file` empty: changes are not saved
    // (tests, offscreen runs).
    explicit PreferencesStore(engine::EngineApp& app, Preferences values = {},
                              std::filesystem::path file = {});
    const Preferences& values() const { return values_; }
    engine::EngineApp& app() const { return app_; }

    // Saves the edited values, then applies what changed to the engine at
    // once. A value out of range or a failed save changes nothing. Any other
    // error is the engine's (it could not lock memory now): the setting is
    // kept, and holds from when it can.
    using Edit = std::function<void(Preferences&)>;
    Status change(const Edit& edit);
    // As change(), but reaches the engine even when it is the saved choice:
    // record.set {stack_takes} may have put another in force for this run.
    Status setStackRecordedTakes(bool on);
    std::function<void()> onChange;  // the open dialog shows it

  private:
    Status apply(const Preferences* before);
    engine::EngineApp& app_;
    Preferences values_;
    std::filesystem::path file_;
};

}  // namespace supple::gui
