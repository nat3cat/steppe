// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <filesystem>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>
#include "supple/engine/instance_pool.h"
#include "supple/engine/plugin_library.h"
#include "supple/engine/project_plugins.h"
#include "supple/model/versions.h"
#include "supple/schema/schema.h"

namespace supple::engine {
// Each branch and its head.
using NamedHeads = std::vector<std::pair<std::string, std::shared_ptr<const model::Session>>>;
NamedHeads headsOf(const model::VersionStore& store);

// The plug-ins projects name, and which of them a crash report points at. Model thread.
class PluginSuspects {
  public:
    // `reports`: the folder of the crash reports. `onStderr`: each suspect is said there too, once
    // a run.
    PluginSuspects(PluginLibrary& library, std::function<bool(const host::PluginInfo&)> stock,
                   std::filesystem::path reports, bool onStderr);

    // The plug-ins `heads` use, each once, as the catalogue resolves them. Never a scan. `current`
    // is the branch whose uses are counted.
    std::vector<ProjectPlugin> list(const NamedHeads& heads, const std::string& current) const;
    // Marks those a crash report points at, when the installed file may be the one that crashed.
    void annotate(std::vector<ProjectPlugin>& plugins) const;
    // The warnings about a project that is about to be loaded, before anything of it is.
    void warnOf(const model::VersionStore& store, std::vector<schema::Warning>* warnings);

    // Plug-ins that ran in this process, which settleClean() takes for trusted: at a clean end of
    // the run, reports from before a plug-in ran that suspect exactly its build are settled.
    void noteRan(std::vector<InstancePool::Ran> plugins);
    void settleClean();

  private:
    PluginLibrary& library_;
    std::function<bool(const host::PluginInfo&)> stock_;
    std::filesystem::path reports_;
    bool onStderr_ = false;
    std::vector<InstancePool::Ran> ran_;
    std::set<std::string> said_;
};
}  // namespace supple::engine
