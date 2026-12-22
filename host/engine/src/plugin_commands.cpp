// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Plug-in catalogue commands.
#include <algorithm>
#include "command_helpers.h"
#include "plugin_inspect.h"
#include "supple/commands/scan.h"

namespace supple::engine {

namespace {

struct PluginArgs {
    std::optional<std::string> filter, feature;
};

using plugin_commands::Listing;
using plugin_commands::PluginList;

// Search in the catalogue's own vocabulary as well as the common CLAP terms.
// Keep the reported features verbatim so a caller can search for any of them.
bool matchesFeature(const plugin_commands::PluginEntry& plugin, std::string_view feature) {
    auto equal = [](std::string_view a, std::string_view b) {
        auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : int(c); };
        return std::equal(a.begin(), a.end(), b.begin(), b.end(),
                          [&](char x, char y) { return lower(x) == lower(y); });
    };
    if (plugin.instrument && equal(feature, "instrument")) return true;
    return std::any_of(plugin.features.begin(), plugin.features.end(), [&](const auto& name) {
        if (equal(name, feature)) return true;
        if (plugin.format != "vst3") return false;
        return (equal(name, "Fx") && equal(feature, "audio-effect")) ||
               (equal(name, "Synth") && equal(feature, "synthesizer")) ||
               (equal(name, "EQ") && equal(feature, "equalizer"));
    });
}

struct ScanArgs {
    std::optional<bool> wait;
};

struct OverrideArgs {
    std::string plugin;
    LoadMode mode = LoadMode::Normal;
};

struct OverrideResult {
    std::string plugin, name, format;
    LoadMode mode = LoadMode::Normal;
    bool changed = false;
    std::vector<std::string> fx;  // the fx of this plug-in in the head session
};

struct OverrideEntry {
    std::string plugin, name, format;
    LoadMode mode = LoadMode::Bridge;
    std::vector<std::string> fx;
};

struct OverrideList {
    std::vector<OverrideEntry> overrides;
    bool bridgeAvailable = false;
};

auto loadModeSchema() {
    return schema::enumeration<LoadMode>({{LoadMode::Normal, "normal"},
                                          {LoadMode::Bridge, "bridge"},
                                          {LoadMode::Disable, "disable"}});
}

// The fx of the head session that load `info`.
std::vector<std::string> fxOf(EngineApp& app, const host::PluginInfo& info) {
    std::vector<std::string> out;
    auto plugins = app.plugins().catalogue();
    for (const auto& entry : app.head().fx) {
        const auto& ref = entry.value->plugin;
        bool same = ref.id == info.id;
        if (!same && plugins)
            if (auto found = PluginLibrary::find(*plugins, ref.id))
                same = found->id == info.id && found->format == info.format;
        if (same) out.push_back(entry.id.str());
    }
    return out;
}

}  // namespace

void registerPluginCommands(cmd::Registry& registry) {
    registerPluginDescribe(registry);
    [&] {
        Command<PluginArgs, PluginList> c("plugin.list", Kind::Query, cmd::Exposure::McpTool);
        c.summary =
            "Find plug-ins by feature, id, name or vendor. Inspect one with plugin.describe.";
        c.tags = {"plugin"};
        c.args =
            schema::object<PluginArgs>("plugin_list_args")
                .field("filter", &PluginArgs::filter,
                       schema::string().doc("Part of an id, name or vendor, in any case."))
                .field("feature", &PluginArgs::feature,
                       schema::string().minLength(1).doc(
                           "Whole feature, ignoring ASCII case. Try instrument, reverb or delay. "
                           "For VST3, audio-effect, synthesizer and equalizer also match Fx, Synth "
                           "and EQ."))
                .build();
        c.result = plugin_commands::listSchema(Listing::Engine);
        c.examples = {{"Find a test synth", j(R"({"filter":"test.sine"})"),
                       j(R"({"plugins":"<any>","scan":"<any>"})"), "empty"}};
        c.run = [](const PluginArgs& a, Context& ctx) -> Result<PluginList> {
            auto found = app(ctx).plugins().catalogue();
            if (!found) return std::move(found).error();
            auto out = plugin_commands::pluginList(*found, app(ctx).plugins().scanReport(),
                                                   a.filter.value_or(""));
            if (a.feature)
                std::erase_if(out.plugins,
                              [&](const auto& p) { return !matchesFeature(p, *a.feature); });
            return out;
        };
        addChecked(registry, std::move(c));
    }();
    [&] {
        Command<ScanArgs, PluginList> c("plugin.scan", Kind::Action);
        c.summary = "Rescan configured plugin paths and return the available plugins.";
        c.description =
            "Reads new and changed plug-ins, and tries those that failed again. wait: false "
            "scans in the background (every module in its own process) and returns at once "
            "with the current list (empty before the first scan) and the scan's job; the "
            "catalogue changes when the job is done. A background scan already running is "
            "returned instead of a second one.";
        c.tags = {"plugin"};
        c.args = schema::object<ScanArgs>("plugin_scan_args")
                     .field("wait", &ScanArgs::wait,
                            schema::boolean().doc("false: scan in the background (default true)"))
                     .build();
        c.result = plugin_commands::listSchema(Listing::Scan);
        c.examples = {{"Scan", j("{}"), j(R"({"plugins":"<any>","scan":"<any>"})"), "empty"}};
        c.run = [](const ScanArgs& a, Context& ctx) -> Result<PluginList> {
            EngineApp& engine = app(ctx);
            const bool wait = a.wait.value_or(true);
            std::optional<std::string> job;
            if (!wait) {
                auto& jobs = ctx.service<cmd::JobManager>();
                std::string& running = engine.plugins().scanJob();
                const auto state =
                    running.empty() ? Result<json::Value>(json::Value()) : jobs.status(running);
                if (!state || !state->isObject() || !state->find("status") ||
                    state->find("status")->asString() != "running") {
                    running = jobs.create();
                    auto& dispatcher = ctx.service<cmd::Dispatcher>();
                    const auto& configured = engine.options().pluginPath;
                    auto paths = configured.empty() ? host::defaultSearchPath() : configured;
                    engine.startJob([&engine, &jobs, &dispatcher, id = running,
                                     paths = std::move(paths)](supple::StopToken) {
                        host::ScanReport report;
                        host::ScanOptions options;
                        options.superviseAll = true;  // nothing loads in this thread
                        options.retryFailed = true;
                        auto found = host::scan(paths, options, &report);
                        if (!found) {
                            (void)jobs.fail(id, std::move(found).error());
                            return;
                        }
                        dispatcher.post(
                            "plugin.scan.done",
                            [&engine, &jobs, id, list = std::move(*found),
                             report = std::move(report)]() mutable -> Status {
                                auto result = json::Value::object(
                                    {{"plugins", static_cast<std::int64_t>(list.size())}});
                                engine.plugins().install(std::move(list), std::move(report));
                                return jobs.complete(id, std::move(result));
                            });
                    });
                }
                job = running;
            }
            if (wait)
                if (auto scanned = engine.plugins().catalogue(host::Rescan::Failed); !scanned)
                    return std::move(scanned).error();
            auto out = plugin_commands::pluginList(engine.plugins().known(),
                                                   engine.plugins().scanReport());
            out.job = std::move(job);
            return out;
        };
        addChecked(registry, std::move(c));
    }();
    [&] {
        Command<OverrideArgs, OverrideResult> c("plugin.override", Kind::Action);
        c.summary = "Load a plug-in normally, on a bridge, or not at all for this run.";
        c.description =
            "A safety choice for a plug-in suspected of crashing: mode bridge runs it in a "
            "dedicated bridge process (a crash then stays there; a live bridge can drop blocks "
            "under load), disable does not load it (its strips pass audio through and a rack "
            "module of it is silent), normal loads it as the project says. It holds until the "
            "app quits, is not in the project or its history, and is not saved: a project saved "
            "while it holds is byte-for-byte the one saved without. Instances of the plug-in "
            "restart, so state that was never saved is lost and held notes end. Stock plug-ins "
            "cannot be bridged, and bridge needs the bridge executable; both are refused with "
            "plugin.override_unavailable.";
        c.tags = {"plugin"};
        c.args = schema::object<OverrideArgs>("plugin_override_args")
                     .field("plugin", &OverrideArgs::plugin,
                            schema::string().doc("id or name, as plugin.list shows it"))
                     .field("mode", &OverrideArgs::mode, loadModeSchema())
                     .build();
        c.result = schema::object<OverrideResult>("plugin_override_result")
                       .field("plugin", &OverrideResult::plugin)
                       .field("name", &OverrideResult::name)
                       .field("format", &OverrideResult::format)
                       .field("mode", &OverrideResult::mode, loadModeSchema())
                       .field("changed", &OverrideResult::changed,
                              schema::boolean().doc("false: it was set that way already"))
                       .field("fx", &OverrideResult::fx,
                              schema::arrayOf(schema::string())
                                  .doc("the fx of this plug-in in the project now"))
                       .build();
        c.examples = {
            {"Load normally", j(R"({"plugin":"com.suppleaudio.test.gain","mode":"normal"})"),
             j(R"({"plugin":"com.suppleaudio.test.gain","name":"<any>","format":"clap","mode":"normal","changed":false,"fx":[]})"),
             "empty"}};
        c.run = [](const OverrideArgs& a, Context& ctx) -> Result<OverrideResult> {
            EngineApp& engine = app(ctx);
            auto info = engine.plugins().lookup(a.plugin);
            if (!info) return std::move(info).error().at("/plugin");
            auto changed = engine.setLoadOverride(*info, a.mode);
            if (!changed) return std::move(changed).error();
            OverrideResult r;
            r.plugin = info->id;
            r.name = info->name;
            r.format = info->format;
            r.mode = a.mode;
            r.changed = *changed;
            r.fx = fxOf(engine, *info);
            return r;
        };
        addChecked(registry, std::move(c));
    }();
    [&] {
        Command<NoArgs, OverrideList> c("plugin.overrides", Kind::Query);
        c.summary = "List the plug-ins this run bridges or has disabled.";
        c.description =
            "What plugin.override set, with the fx of each plug-in in the project now. "
            "bridge_available: a bridge executable was found, so mode bridge can be set.";
        c.tags = {"plugin"};
        c.args = schema::object<NoArgs>("plugin_overrides_args").build();
        auto entry = schema::object<OverrideEntry>("plugin_override_entry")
                         .field("plugin", &OverrideEntry::plugin)
                         .field("name", &OverrideEntry::name)
                         .field("format", &OverrideEntry::format)
                         .field("mode", &OverrideEntry::mode, loadModeSchema())
                         .field("fx", &OverrideEntry::fx)
                         .build();
        c.result = schema::object<OverrideList>("plugin_override_list")
                       .field("overrides", &OverrideList::overrides, schema::arrayOf(entry))
                       .field("bridge_available", &OverrideList::bridgeAvailable)
                       .build();
        c.examples = {
            {"None set", j("{}"), j(R"({"overrides":[],"bridge_available":"<any>"})"), "empty"}};
        c.run = [](const NoArgs&, Context& ctx) -> Result<OverrideList> {
            EngineApp& engine = app(ctx);
            OverrideList out;
            out.bridgeAvailable = !host::bridgeExecutable().empty();
            auto plugins = engine.plugins().catalogue();
            for (const auto& [key, mode] : engine.plugins().overrides().all()) {
                OverrideEntry e;
                e.plugin = key.second;
                e.format = key.first;
                e.mode = mode;
                if (plugins)
                    for (const auto& p : *plugins)
                        if (p.id == key.second && p.format == key.first) {
                            e.name = p.name;
                            e.fx = fxOf(engine, p);
                            break;
                        }
                out.overrides.push_back(std::move(e));
            }
            return out;
        };
        addChecked(registry, std::move(c));
    }();
}

}  // namespace supple::engine
