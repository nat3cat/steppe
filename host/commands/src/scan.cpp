// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/commands/scan.h"
#include <supple/cmd/bus.h>
#include "supple/base/ascii.h"

namespace supple::plugin_commands {
namespace {
ScanReason scanReason(const Error& e) {
    ScanReason r{e.code, e.message, e.path, e.hint, {}};
    if (!e.details.empty()) {
        r.details = std::vector<json::Value>{};
        for (const auto& d : e.details) r.details->push_back(cmd::encodeError(d));
    }
    return r;
}

ScanReport scanReport(const host::ScanReport& source) {
    ScanReport r;
    for (const auto& f : source.failures)
        r.failures.push_back({f.module.string(), scanReason(f.reason), f.cached});
    for (const auto& w : source.warnings) r.warnings.push_back(scanReason(w));
    r.cachedModules = source.cachedModules;
    return r;
}

schema::Schema<ScanReport> scanReportSchema() {
    auto reason = schema::object<ScanReason>("scan_reason")
                      .field("code", &ScanReason::code)
                      .field("message", &ScanReason::message)
                      .field("path", &ScanReason::path)
                      .field("hint", &ScanReason::hint)
                      .field("details", &ScanReason::details)
                      .build();
    auto failure = schema::object<ScanFailure>("scan_failure")
                       .field("module", &ScanFailure::module)
                       .field("reason", &ScanFailure::reason, reason)
                       .field("cached", &ScanFailure::cached)
                       .build();
    return schema::object<ScanReport>("scan_report")
        .field("failures", &ScanReport::failures, schema::arrayOf(failure))
        .field("warnings", &ScanReport::warnings, schema::arrayOf(reason))
        .field("cached_modules", &ScanReport::cachedModules)
        .build();
}

bool matches(const host::PluginInfo& p, std::string_view filter) {
    return ascii::containsIgnoreCase(p.id, filter) || ascii::containsIgnoreCase(p.name, filter) ||
           ascii::containsIgnoreCase(p.vendor, filter);
}
}  // namespace

PluginList pluginList(std::span<const host::PluginInfo> plugins, const host::ScanReport& report,
                      std::string_view filter) {
    PluginList out;
    out.scan = scanReport(report);
    if (filter.empty()) out.plugins.reserve(plugins.size());
    bool privateId = false;
    for (std::size_t i = 0; i < plugins.size(); ++i) {
        const auto& p = plugins[i];
        // A copy left in a user's CLAP folder can be shadowed by the
        // private reader. Offering that row would load a different copy.
        if (!host::shadowed(plugins, i)) privateId = p.sessionOnly;
        if (privateId || p.sessionOnly || !matches(p, filter)) continue;
        out.plugins.push_back({p.id,
                               p.name,
                               p.vendor,
                               p.format,
                               p.version,
                               p.path.string(),
                               p.instrument,
                               p.semantic,
                               p.features,
                               {},
                               {}});
        if (!p.description.empty()) out.plugins.back().description = p.description;
        if (host::shadowed(plugins, i)) out.plugins.back().shadowed = true;
    }
    return out;
}

schema::Schema<PluginList> listSchema(Listing view) {
    const bool sandbox = view == Listing::Sandbox;
    auto entry = schema::object<PluginEntry>(sandbox ? "plugin" : "plugin_entry");
    entry.field("id", &PluginEntry::id)
        .field("name", &PluginEntry::name)
        .field("vendor", &PluginEntry::vendor)
        .field("description", &PluginEntry::description,
               schema::string().doc("The plug-in's own description, when available"));
    auto features = schema::arrayOf(schema::string());
    if (!sandbox) {
        entry.field("format", &PluginEntry::format, schema::string().doc("clap or vst3"));
        features = features.doc(
            "CLAP features (a VST3's subcategories): the main category "
            "first, then the kind of plugin, such as reverb");
    }
    entry.field("instrument", &PluginEntry::instrument)
        .field("semantic", &PluginEntry::semantic)
        .field("features", &PluginEntry::features, features)
        .field("path", &PluginEntry::path);
    auto shadowed = schema::boolean();
    if (sandbox) {
        entry.field("version", &PluginEntry::version);
        shadowed = shadowed.doc(
            "Not loadable by id: an earlier location on the "
            "plugin path has the same id (load it by path)");
    } else if (view == Listing::Engine) {
        shadowed = shadowed.doc(
            "Another location earlier on the plugin path has the "
            "same id; fx.add by id uses that one");
    }
    entry.field("shadowed", &PluginEntry::shadowed, shadowed);
    auto result = schema::object<PluginList>("plugin_list");
    result.field("plugins", &PluginList::plugins, schema::arrayOf(entry.build()))
        .field("scan", &PluginList::scan, scanReportSchema());
    if (view == Listing::Scan)
        result.field("job", &PluginList::job,
                     schema::string().doc("the background scan (wait: false)"));
    return result.build();
}

}  // namespace supple::plugin_commands
