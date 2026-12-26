// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Finding plug-ins: what a scan reads, what it finds, and the order a catalogue has
// (docs/specs/plugin-hosting.md).
#pragma once

#include <cstddef>
#include <filesystem>
#include <functional>
#include <span>
#include <string>
#include <vector>

#include "supple/base/result.h"

namespace supple::host {

struct PluginInfo {
    std::string id, name, vendor, version, description;
    // CLAP by default; VST3 class ids use vst3:<32 hex digits>.
    std::string format = "clap";
    std::filesystem::path path;
    std::vector<std::string> features;
    bool instrument = false;  // declares the "instrument" feature
    bool semantic = false;    // implements com.suppleaudio.semantic-params/1
    // Available to saved references by ID, omitted from lists and name suggestions.
    // Set by the host from the installation path, never from a module or its cache.
    bool sessionOnly = false;
};

// Scans files or directories (recursively) for.clap binaries and.vst3 bundles. Third-party
// modules run in one supervised bridge child per module. Its outcome is cached until the
// module changes; Rescan::Failed tries a failed one again.
Result<std::vector<PluginInfo>> scan(std::span<const std::filesystem::path> dirsOrFiles);
// What the owner of a catalogue wants read again: nothing it knows already, the
// modules that changed since, or those and the ones whose last scan failed (what
// a person asking for a rescan means; a slow first load is no reason to stay hidden).
enum class Rescan { No, Changed, Failed };
struct ScanOptions {
    int timeoutMs = 20000;
    std::size_t maxOutputBytes = 1u << 20;
    // Empty uses XDG_CACHE_HOME (or HOME/.cache), with the product slug.
    std::filesystem::path cacheDirectory;
    // Empty discovers the configured/build/installed bridge.
    std::filesystem::path bridgeExecutable;
    bool retryFailed = false;  // scan again what the cache says failed
    // Test-only: bypass supervision and the cache, like trusted stock modules.
    bool forceInProcess = false;
    // How many modules are read at once; 0: as many as the machine has cores, at most four.
    unsigned atOnce = 0;
    // Supervise every module, stock ones too, and refuse when the bridge is
    // missing: a scan off the main thread must not load a plug-in in process.
    bool superviseAll = false;
    // Asked while it runs, from its threads. True ends the scan, and what it was still reading is
    // not remembered as failed.
    std::function<bool()> cancelled = {};
};
struct ScanFailure {
    std::filesystem::path module;
    Error reason;
    bool cached = false;
};
struct ScanReport {
    std::vector<ScanFailure> failures;
    std::vector<Error> warnings;
    std::size_t cachedModules = 0;
};
Result<std::vector<PluginInfo>> scan(std::span<const std::filesystem::path> dirsOrFiles,
                                     const ScanOptions& options, ScanReport* report = nullptr);
// CLAP and VST3 standard search paths, plus CLAP_PATH/VST3_PATH (existing only).
std::vector<std::filesystem::path> defaultSearchPath();
// The executable image file of a scanned CLAP: its path, or for a macOS bundle the
// executable inside it. Empty for a VST3 (a folder bundle whose reports carry no build
// id) and when a bundle names none. Read-only; for comparing a build id with a crash
// report's.
std::filesystem::path pluginImageFile(const PluginInfo& info);
// Orders a scan result as a catalogue: by id, and within one id in search-path
// order, so a lookup by id takes the first location that has it (an explicit
// --plugin-path before ~/.clap). `shadowed` marks the later copies.
void orderCatalogue(std::vector<PluginInfo>& list);
bool shadowed(std::span<const PluginInfo> catalogue, std::size_t index);

}  // namespace supple::host
