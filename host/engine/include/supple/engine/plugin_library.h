// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include "supple/base/main_thread_wake.h"
#include "supple/engine/app_env.h"
#include "supple/engine/instance_pool.h"
#include "supple/engine/load_overrides.h"
#include "supple/host/catalogue.h"
#include "supple/host/instance.h"
#include "supple/host/presets.h"

namespace supple::engine {
class PresetSearchJobs;  // plugins/fx_preset_commands.cpp

// The plug-ins this run can load, and how it loads them: the catalogue a scan found, the overrides
// and the default isolation. It also keeps one instance of each plug-in that was asked about
// without playing (a probe). Model thread.
class PluginLibrary {
  public:
    PluginLibrary(const AppEnv& env, MainThreadWake& wake);

    // --- catalogue ---------------------------------------------------------------------
    // Scans the search path on the first call, and when `rescan` asks for it.
    Result<std::span<const host::PluginInfo>> catalogue(host::Rescan rescan = host::Rescan::No) {
        if (rescan != host::Rescan::No) presetSearches_.clear();
        return catalogue_.plugins(rescan);
    }
    // As it stands, never a scan: empty before the first one.
    std::span<const host::PluginInfo> known() const { return catalogue_.known(); }
    // What a background scan (plugin.scan {wait: false}) found.
    void install(std::vector<host::PluginInfo> list, host::ScanReport report);
    const host::ScanReport& scanReport() const { return catalogue_.report(); }
    std::string& scanJob() { return scanJob_; }  // the background scan that runs, or ""

    // --- DSP scripts -------------------------------------------------------------------
    // The folders the script player lists plug-ins from, in the order it looks: the user's
    // library, then the open project's (projectScriptFolders).
    const std::vector<std::filesystem::path>& scriptFolders() const { return scriptFolders_; }
    // Names them to the player, in this process and those started later, and scans again when
    // that changes what a catalogue already read would say.
    Status setScriptFolders(std::vector<std::filesystem::path> folders);

    // By id or display name (host::findPlugin), for a plug-in to load: "plugin.unknown" with the
    // closest id, "plugin.disabled" when an override disables it.
    Result<host::PluginInfo> find(std::string_view idOrName);
    // The same, disabled or not.
    Result<host::PluginInfo> lookup(std::string_view idOrName);
    // Whether `ref` means `info`: by its id, or as the catalogue resolves it.
    bool names(const model::PluginRef& ref, const host::PluginInfo& info) const;

    // --- presets of a plug-in's own ----------------------------------------------------
    // The last search for them (host::findPresets) that ended in this run, until a scan, and the
    // one that was started last, for everyone who asks while it runs.
    struct PresetSearch {
        std::optional<host::PresetListing> found;
        std::shared_ptr<PresetSearchJobs> running;
        std::string job;  // of those who don't wait for it, or ""
    };
    PresetSearch& presetSearch(const host::PluginInfo& info) {
        return presetSearches_[{info.format, info.id}];
    }

    // --- load overrides ----------------------------------------------------------------
    // How this run loads a named plug-in, whatever the project says. Not in the project or its
    // history, and kept across open and new.
    const LoadOverrides& overrides() const { return overrides_; }
    // Rises with every change, for a view that shows one.
    std::uint64_t overridesVersion() const { return overridesVersion_; }
    // By the key `ref` carries, else by the catalogue entry it names.
    LoadMode modeOf(const model::PluginRef& ref) const;
    // Bridging is refused ("plugin.override_unavailable") without a bridge executable and for a
    // stock plug-in. Returns whether anything changed; the plug-in's probe goes when it did.
    Result<bool> setOverride(const host::PluginInfo& info, LoadMode mode, bool stock);
    model::Isolation isolation() const { return isolation_; }
    Status setIsolation(model::Isolation isolation);

    // --- instances ---------------------------------------------------------------------
    // One of its own, on a dedicated bridge under a bridge override. A disabled plug-in is refused.
    // Every probe is made here.
    Result<std::unique_ptr<host::Instance>> make(const host::PluginInfo& info);
    // The kept probe of the plug-in a project names `name`; made from `info` when there is none.
    Result<host::Instance*> probe(const host::PluginInfo& info, const std::string& name);
    host::Instance* keptProbe(std::string_view name) const;
    void dropProbe(const std::string& name) { probes_.erase(name); }
    void dropProbes() { probes_.clear(); }
    const std::map<std::string, std::unique_ptr<host::Instance>>& probes() const { return probes_; }
    // How many instances make() has made. For tests: a bridged one is a process.
    std::size_t instancesMade() const { return instancesMade_; }
    // A pool that loads plug-ins as this run does.
    std::unique_ptr<InstancePool> makePool();

  private:
    const AppEnv& env_;
    MainThreadWake& wake_;
    host::Catalogue catalogue_;
    std::string scanJob_;
    std::vector<std::filesystem::path> scriptFolders_;
    bool scriptsChanged_ = false;  // since the background scan started
    std::map<std::pair<std::string, std::string>, PresetSearch> presetSearches_;  // format, id
    LoadOverrides overrides_;
    std::uint64_t overridesVersion_ = 0;
    model::Isolation isolation_ = model::Isolation::InProcess;
    std::map<std::string, std::unique_ptr<host::Instance>> probes_;
    std::size_t instancesMade_ = 0;
};
}  // namespace supple::engine
