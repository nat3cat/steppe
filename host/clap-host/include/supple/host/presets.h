// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The presets a plug-in has besides those this program keeps: .vstpreset files where every VST3
// host looks for them, the programs a VST3 lists, and what a CLAP's preset discovery finds
// (docs/specs/plugin-hosting.md#presets). Instance::loadPreset() loads one.
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "supple/base/result.h"
#include "supple/host/scan.h"

namespace supple::host {

struct NativePreset {
    enum class Kind : std::uint8_t {
        VstFile,       // `location`: a .vstpreset file
        Vst3Program,   // `location`: the parameter that selects programs, `key`: the program
        ClapFile,      // `location`: a file of the plug-in's own, `key`: which preset in it
        ClapInternal,  // `key`: a preset inside the plug-in
    };
    Kind kind = Kind::VstFile;
    std::string name;
    // Where a list shows it, "Bass/Deep": the folder it is in, else what the plug-in calls its
    // kind. Empty: nowhere in particular.
    std::string group;
    bool factory = false;       // came with the plug-in or a sound pack, not from the user
    std::string location, key;  // UTF-8

    // Names it in every run, as long as it stays where it is.
    std::string id() const;
    bool operator==(const NativePreset&) const = default;
};

// A folder of .vstpreset files, as one of the standard places: <path>/<vendor>/<plug-in>/...
struct PresetFolder {
    std::filesystem::path path;
    bool factory = false;
};

struct PresetScanOptions {
    std::vector<PresetFolder> folders;       // empty: the standard places
    std::filesystem::path bridgeExecutable;  // empty: as ScanOptions
    int timeoutMs = 20000;                   // for the plug-in's own code
    std::size_t maxOutputBytes = 32u << 20;
    // Asked while it runs, on its thread. True ends the search; what it gives then is not all.
    std::function<bool()> cancelled = {};
};
struct PresetListing {
    std::vector<NativePreset> presets;  // those of one group together
    bool truncated = false;             // there are more than a list holds, or than time allowed
    std::optional<Error> problem;       // the plug-in could not say what it has
};
// The files of a VST3, or what the preset discovery of a CLAP finds, which runs in a bridge
// process of its own. (An Instance gives a VST3's programs.) May take long; any thread.
PresetListing findPresets(const PluginInfo& info, const PresetScanOptions& options = {});

// What a .vstpreset file holds for `info`, as Instance::saveState() would give it.
Result<std::vector<std::uint8_t>> readVstPreset(const std::filesystem::path& file,
                                                const PluginInfo& info);

}  // namespace supple::host
