// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/engine/plugin_library.h"
#include <utility>
#include "supple/base/ascii.h"
#include "supple/base/closest.h"
#include "supple/commands/script_library.h"
#include "supple/host/bridge.h"

namespace supple::engine {

PluginLibrary::PluginLibrary(const AppEnv& env, MainThreadWake& wake) : env_(env), wake_(wake) {}

// --- catalogue -----------------------------------------------------------------------------

Result<std::span<const host::PluginInfo>> PluginLibrary::catalogue(host::Rescan rescan) {
    if (!catalogue_ || rescan != host::Rescan::No) {
        const auto& chosen = env_.options.pluginPath;
        host::ScanOptions options;
        options.retryFailed = rescan == host::Rescan::Failed;
        host::ScanReport report;
        auto list =
            host::scan(chosen.empty() ? host::defaultSearchPath() : chosen, options, &report);
        if (!list) {
            scanReport_ = std::move(report);
            return std::move(list).error();
        }
        accept(std::move(*list), std::move(report));
    }
    return known();
}

void PluginLibrary::accept(std::vector<host::PluginInfo> list, host::ScanReport report) {
    host::orderCatalogue(list);  // the first location on the path wins an id
    catalogue_ = std::move(list);
    scanReport_ = std::move(report);
}

void PluginLibrary::install(std::vector<host::PluginInfo> list, host::ScanReport report) {
    accept(std::move(list), std::move(report));
    // It listed the scripts of the folders named when it started. The rest is cached now.
    if (std::exchange(scriptsChanged_, false)) (void)catalogue(host::Rescan::Changed);
}

Status PluginLibrary::setScriptFolders(std::vector<std::filesystem::path> folders) {
    scriptFolders_ = std::move(folders);
    if (!dsp_commands::nameScriptFolders(scriptFolders_)) return okStatus();
    scriptsChanged_ = !scanJob_.empty();
    if (!catalogue_) return okStatus();  // the first scan reads them
    if (auto read = catalogue(host::Rescan::Changed); !read) return std::move(read).error();
    return okStatus();
}

Result<host::PluginInfo> PluginLibrary::lookup(std::string_view idOrName) {
    auto all = catalogue();
    if (!all) return std::move(all).error();
    return find(*all, idOrName);
}

Result<host::PluginInfo> PluginLibrary::find(std::string_view idOrName) {
    auto info = lookup(idOrName);
    if (info && overrides_.mode(*info) == LoadMode::Disable) return LoadOverrides::disabled(*info);
    return info;
}

Result<host::PluginInfo> PluginLibrary::find(std::span<const host::PluginInfo> catalogue,
                                             std::string_view idOrName) {
    for (const auto& p : catalogue)
        if (p.id == idOrName) return p;
    for (const auto& p : catalogue)
        if (ascii::equalsIgnoreCase(p.id, idOrName) || ascii::equalsIgnoreCase(p.name, idOrName))
            return p;
    std::vector<std::string_view> ids;
    for (const auto& p : catalogue) ids.push_back(p.id);
    const std::string best = closestMatch(idOrName, ids);
    return Error(
        "plugin.unknown", "no plugin \"" + std::string(idOrName) + "\"", {},
        (best.empty() ? std::string() : "did you mean \"" + best + "\"? ") + "see plugin.list");
}

bool PluginLibrary::names(const model::PluginRef& ref, const host::PluginInfo& info) const {
    if (ref.id == info.id) return true;
    const auto found = find(known(), ref.id);
    return found && found->id == info.id && found->format == info.format;
}

// --- load overrides ------------------------------------------------------------------------

LoadMode PluginLibrary::modeOf(const model::PluginRef& ref) const {
    if (overrides_.empty()) return LoadMode::Normal;
    if (const auto direct = overrides_.mode(ref.format, ref.id); direct != LoadMode::Normal)
        return direct;
    const auto info = find(known(), ref.id);
    return info ? overrides_.mode(*info) : LoadMode::Normal;
}

Result<bool> PluginLibrary::setOverride(const host::PluginInfo& info, LoadMode mode, bool stock) {
    if (mode == LoadMode::Bridge) {
        if (host::bridgeExecutable().empty())
            return Error("plugin.override_unavailable",
                         "no plug-in bridge executable was found, so \"" + info.name +
                             "\" cannot be bridged",
                         "/mode",
                         "reinstall so that the bridge sits beside the app, or use mode "
                         "\"disable\" or \"normal\"");
        if (stock)
            return Error("plugin.override_unavailable",
                         "\"" + info.name + "\" is a stock plug-in; stock plug-ins are not bridged",
                         "/mode", "use mode \"disable\" or \"normal\"");
    }
    if (!overrides_.set(info.format, info.id, mode)) return false;
    ++overridesVersion_;
    // A probe made before is of the wrong kind now (in process, or bridged).
    std::erase_if(probes_, [&](const auto& entry) {
        return entry.second->info().format == info.format && entry.second->info().id == info.id;
    });
    return true;
}

Status PluginLibrary::setIsolation(model::Isolation isolation) {
    if (isolation == model::Isolation::Inherit)
        return Error("preferences.plugin_isolation", "inherit is not a default isolation",
                     "/plugin_isolation", "use in_process, shared_bridge or dedicated");
    isolation_ = isolation;
    return okStatus();
}

// --- instances -----------------------------------------------------------------------------

Result<std::unique_ptr<host::Instance>> PluginLibrary::make(const host::PluginInfo& info) {
    const LoadMode mode = overrides_.mode(info);
    if (mode == LoadMode::Disable) return LoadOverrides::disabled(info);
    auto made = host::Instance::create(info, env_.options.identity, mode == LoadMode::Bridge);
    if (!made) return made;
    ++instancesMade_;
    (*made)->setMainThreadWake(wake_);
    return made;
}

host::Instance* PluginLibrary::keptProbe(std::string_view name) const {
    const auto kept = probes_.find(std::string(name));
    return kept == probes_.end() ? nullptr : kept->second.get();
}

Result<host::Instance*> PluginLibrary::probe(const host::PluginInfo& info,
                                             const std::string& name) {
    if (auto* kept = keptProbe(name)) return kept;
    auto made = make(info);
    if (!made) return std::move(made).error();
    return (probes_[name] = std::move(*made)).get();
}

std::unique_ptr<InstancePool> PluginLibrary::makePool() {
    auto pool = std::make_unique<InstancePool>(
        [this](const model::PluginRef& ref) { return find(ref.id); }, env_.options.identity);
    pool->setMainThreadWake(wake_);
    pool->setDefaultIsolation(isolation_);
    pool->setOverrides(overrides_);
    return pool;
}
}  // namespace supple::engine
