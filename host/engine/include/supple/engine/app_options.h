// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>
#include "supple/engine/runtime_protection.h"
#include "supple/host/instance.h"
#include "supple/host/presets.h"

namespace supple::engine {
// AppOptions::auditionMaxFrames' default, and prepareAudition's.
inline constexpr std::int64_t kAuditionMaxFrames = 28'800'000;

struct AppOptions {
    std::vector<std::string> dummyMidiInputs,
        dummyMidiOutputs;                 // explicitly declared dummy fixtures
    std::filesystem::path midiPortsFile;  // loadMidiPorts; empty: embedding owns persistence

    std::vector<std::filesystem::path> pluginPath;      // empty = host::defaultSearchPath()
    std::vector<host::PresetFolder> vst3PresetFolders;  // empty = where every VST3 host looks
    host::HostIdentity identity;
    std::filesystem::path workdir;
    std::filesystem::path rendersDir;  // empty = <workdir>/renders; setRendersDir changes it
    // The library: folders that outlive a project. create() puts one left empty inside workdir,
    // under the name given here, so a run given its own workdir never touches the user's;
    // useUserLibrary() names the user's own.
    std::filesystem::path chainDir;            // chains: <name>.json (fx.chain.*)
    std::filesystem::path presetDir;           // presets: a folder per plug-in (fx.preset.*)
    std::filesystem::path templateDir;         // track-templates: <name>.json
    std::filesystem::path projectTemplateDir;  // templates: <name>/project.json
    std::filesystem::path renderPresetDir;     // render-presets, with the default (ADR-0055)
    std::filesystem::path scriptDir;           // scripts: <name>/<name>.cpp (ADR-0032)
    std::filesystem::path musicDir;            // music-code: <name>.lua
    std::filesystem::path moduleDir;           // modules: <name>/<name>.cpp (ADR-0062)
    std::filesystem::path rackPresetDir;       // rack-presets: <name>.json
    // diagnostics: the crash reports of earlier runs (crash.* commands, ADR-0083), where the
    // diagnostics frontend writes them (diagnostics::defaultDirectory()).
    std::filesystem::path diagnosticsDir;
    // A service (--mcp, --rpc) says once per plug-in, on standard error, when a project it opens
    // holds a plug-in an earlier crash report points at; never a prompt, and one-shot
    // exec and the tests say nothing. The warning project.suspect_plugin is given either way.
    bool warnSuspectsOnStderr = false;
    // An unsaved project's own folder (the GUI's, one per run): its media (the
    // recordings) and autosaves live in <scratchDir>/<media_dir> and
    // <scratchDir>/autosave-<n>.json until the first save moves the media
    // beside the project file; clearScratch() deletes it when the unsaved
    // project is discarded. The app holds an OS lock on its session.lock
    // while it uses it (ADR-0078); other folders beside it in the same parent
    // are earlier runs', recoverableSessions() lists those a run left
    // behind. Empty: <workdir>/media, never deleted, no autosaves.
    std::filesystem::path scratchDir;
    std::string jackLibrary = "libjack.so.0";                    // tests use a stand-in
    std::shared_ptr<RuntimeProtectionOps> runtimeProtectionOps;  // null: Linux operations
    std::function<void()> jobStartedHook;   // worker-entry barrier for deterministic tests
    std::function<void()> jobFinishedHook;  // worker completion notification for tests
    std::function<void()> mediaHook;  // the same barrier where the audio of a plan is prepared
    std::size_t maxProjectBytes = 0;  // tests: the largest project file saved (0: any that opens)
    // Tests: how many bytes a recording's hash worker reads at a time (0: 64 KiB), and a call
    // from that worker between two chunks, with nothing locked, so a test can save mid-read.
    std::size_t hashChunkBytes = 0;
    std::function<void()> hashChunkHook;
    // External sync's locate time (ADR-0070): how long a seek takes to be
    // heard, which starts and relocates lead by. Unset: measured on the steady
    // clock as the app seeks (production). Set: that many seconds (clamped to
    // 0-0.5), never measured, for a device whose time does not pass while the
    // main thread seeks (the dummy backend's manual mode; tests, which must
    // not pass or fail by the wall clock).
    std::optional<double> syncLocateSeconds;
    // The cap of an audition made in memory (generated music, a MIDI passage;
    // ADR-0094), in frames so that its memory is bounded at any rate: neither the
    // audio nor the voice resampled to the device's rate is longer (ten minutes at
    // 48 kHz, 2.5 at 192 kHz; about 230 MB of stereo float). A file has none.
    std::int64_t auditionMaxFrames = kAuditionMaxFrames;
};

// Names the user's own library folders, which every project, the app and the
// command line share. For every run without a workdir of its own.
void useUserLibrary(AppOptions& options);
}  // namespace supple::engine
