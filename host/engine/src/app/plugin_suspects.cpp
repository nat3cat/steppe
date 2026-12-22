// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "app/plugin_suspects.h"
#include <algorithm>
#include <cstdio>
#include <map>
#include <optional>
#include "supple/diagnostics/reports.h"
#include "supple/host/bridge.h"
#include "suspects.h"

namespace supple::engine {

NamedHeads headsOf(const model::VersionStore& store) {
    NamedHeads out;
    for (const auto& name : store.branches())
        if (auto head = store.head(name)) out.emplace_back(name, std::move(head));
    return out;
}

PluginSuspects::PluginSuspects(PluginLibrary& library,
                               std::function<bool(const host::PluginInfo&)> stock,
                               std::filesystem::path reports, bool onStderr)
    : library_(library),
      stock_(std::move(stock)),
      reports_(std::move(reports)),
      onStderr_(onStderr) {}

std::vector<ProjectPlugin> PluginSuspects::list(const NamedHeads& heads,
                                                const std::string& current) const {
    using Key = std::pair<std::string, std::string>;
    std::map<Key, ProjectPlugin> byKey;
    for (const auto& [branch, session] : heads)
        for (const auto& entry : session->fx) {
            const model::PluginRef& ref = entry.value->plugin;
            std::optional<host::PluginInfo> resolved;
            if (const auto found = PluginLibrary::find(library_.known(), ref.id))
                resolved = std::move(*found);
            const Key key =
                resolved ? Key(resolved->format, resolved->id) : Key(ref.format, ref.id);
            auto [it, added] = byKey.try_emplace(key);
            ProjectPlugin& p = it->second;
            if (added) {
                p.format = key.first;
                p.id = key.second;
                p.name = ref.name.empty() && resolved ? resolved->name : ref.name;
                p.vendor = ref.vendor.empty() && resolved ? resolved->vendor : ref.vendor;
                p.version = ref.version.empty() && resolved ? resolved->version : ref.version;
                p.resolved = std::move(resolved);
                p.mode = library_.overrides().mode(key.first, key.second);
                p.stock = p.resolved && stock_(*p.resolved);
                p.bridgeable = p.resolved && !p.stock && !host::bridgeExecutable().empty();
            }
            if (branch == current) ++p.uses;
            if (std::ranges::find(p.branches, branch) == p.branches.end())
                p.branches.push_back(branch);
        }
    std::vector<ProjectPlugin> out;
    for (auto& [key, p] : byKey) out.push_back(std::move(p));
    return out;
}

void PluginSuspects::annotate(std::vector<ProjectPlugin>& plugins) const {
    auto found = diagnostics::suspects(reports_);
    if (!found || found->empty()) return;
    detail::SuspectCheck check(std::move(*found));
    for (auto& p : plugins) {
        if (!p.resolved) continue;  // not installed: nothing to load, nothing to protect
        const auto verdict = check.check(*p.resolved);
        if (!verdict.applies()) continue;
        p.suspectBuild = std::string(detail::buildName(verdict.build));
        p.attribution = verdict.attribution;
        p.incidents = verdict.incidents;
    }
}

void PluginSuspects::warnOf(const model::VersionStore& store,
                            std::vector<schema::Warning>* warnings) {
    const auto suspected = diagnostics::suspects(reports_);
    if (!suspected || suspected->empty()) return;
    const NamedHeads heads = headsOf(store);
    if (std::ranges::all_of(heads, [](const auto& head) { return head.second->fx.empty(); }))
        return;
    // The load scans the catalogue for these plug-ins anyway; the check needs it first.
    (void)library_.catalogue();
    auto plugins = list(heads, store.branch());
    annotate(plugins);
    for (const auto& p : plugins) {
        // A bridge or a disable already protects this run; a settled one is not a suspect.
        if (p.suspectBuild.empty() || p.mode != LoadMode::Normal) continue;
        const std::string who = (p.name.empty() ? p.id : p.name) + " (" + p.id + ")";
        const std::string how = p.suspectBuild == "unreadable"
                                    ? ", and the installed file could not be checked against it"
                                : p.suspectBuild == "version" ? ", for the version installed"
                                                              : ", for the build installed";
        const std::string remedy =
            p.stock ? "it looks like a product fault, so only disabling it is offered: "
                      "plugin.override {plugin, mode: \"disable\"}"
                    : (p.bridgeable ? "plugin.override {plugin, mode: \"bridge\" or \"disable\"}"
                                    : "plugin.override {plugin, mode: \"disable\"}") +
                          std::string(" before opening protects this run");
        std::string message = who + " may crash: crash report " + p.incidents.front() +
                              " points at it (" + p.attribution + how +
                              "); it loads normally here. " + remedy +
                              "; crash.settle the report once the plug-in is trusted.";
        if (onStderr_ && said_.insert(p.format + "/" + p.id).second)
            std::fprintf(stderr, "%s\n", message.c_str());
        if (warnings)
            warnings->push_back({"project.suspect_plugin", std::move(message), "/plugins/" + p.id});
    }
}

void PluginSuspects::noteRan(std::vector<InstancePool::Ran> plugins) {
    for (auto& plugin : plugins) {
        // An earlier project of the run may have run it already: the first sighting stands.
        const auto known = std::ranges::find_if(ran_, [&](const InstancePool::Ran& seen) {
            return seen.info.format == plugin.info.format && seen.info.id == plugin.info.id;
        });
        if (known == ran_.end())
            ran_.push_back(std::move(plugin));
        else
            known->since = std::min(known->since, plugin.since);
    }
}

void PluginSuspects::settleClean() {
    if (ran_.empty()) return;
    auto found = diagnostics::suspects(reports_);
    if (!found || found->empty()) return;
    detail::SuspectCheck check(std::move(*found));
    for (const auto& ran : ran_) {
        // Only the build the report named, or the version when it named none: a plug-in whose
        // file could not be checked ran fine, but is not known to be the one that crashed.
        const auto verdict = check.check(ran.info);
        if (verdict.build != detail::SuspicionVerdict::Build::Same &&
            verdict.build != detail::SuspicionVerdict::Build::Version)
            continue;
        // Only a report older than this run's first sight of the plug-in active: another process
        // sharing the folder may have crashed in it since, and a clean run here cannot clear that.
        for (std::size_t i = 0; i < verdict.incidents.size(); ++i)
            if (verdict.incidentTimes[i] < ran.since)
                (void)diagnostics::settle(verdict.incidents[i], reports_);
    }
    ran_.clear();
}
}  // namespace supple::engine
