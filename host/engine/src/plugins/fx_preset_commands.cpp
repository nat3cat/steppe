// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// One plugin's settings by name: its factory patches (read-only, from the
// plugin), the user's own, a supple.preset/1.0 file each (the sandbox's
// format, sandbox.md) in <dir>/<plugin id>/<name>.json, and what a plugin of
// another maker brings in its own formats (supple/host/presets.h).
#include <algorithm>
#include <atomic>
#include <memory>
#include <mutex>
#include <tuple>

#include "app/background_job.h"
#include "automation/env_domain.h"
#include "commands/command_helpers.h"
#include "plugins/fx_presets.h"
#include "project/preset_store.h"
#include "supple/base/ascii.h"
#include "supple/base/files.h"
#include "supple/base/paths.h"

namespace supple::engine {

// Who a search for presets runs for. It goes on until none of them wants it any more.
class PresetSearchJobs {
  public:
    PresetSearchJobs(const cmd::JobManager& jobs, const std::string& first) { add(jobs, first); }
    // False once it has ended, or stopped because nobody wanted it. Model thread.
    bool join(const cmd::JobManager& jobs, const std::string& id) {
        const std::lock_guard lock(mutex_);
        if (over_) return false;
        add(jobs, id);
        return true;
    }
    // Any thread. Once it isn't, it stays so.
    bool wanted() {
        const std::lock_guard lock(mutex_);
        over_ = over_ || std::ranges::all_of(jobs_, [](const auto& job) {
                    return job.second && job.second->load(std::memory_order_acquire);
                });
        return !over_;
    }
    // It has found what there is: those it ran for.
    std::vector<std::string> end() {
        const std::lock_guard lock(mutex_);
        over_ = true;
        std::vector<std::string> ids;
        for (const auto& [id, cancelled] : jobs_) ids.push_back(id);
        return ids;
    }

  private:
    void add(const cmd::JobManager& jobs, const std::string& id) {
        jobs_.emplace_back(id, jobs.cancellationFlag(id));
    }
    std::mutex mutex_;
    std::vector<std::pair<std::string, std::shared_ptr<const std::atomic<bool>>>> jobs_;
    bool over_ = false;
};

namespace {

struct PresetDocument {
    std::optional<std::string> schema;
    std::optional<std::int64_t> version;
    std::string plugin, name;
    std::optional<std::string> pluginName, notes;
    std::optional<std::vector<std::string>> tags;
    std::optional<json::Value> patch;
    std::optional<std::string> state;
};

const schema::Schema<PresetDocument>& presetSchema() {
    static const auto value =
        schema::object<PresetDocument>("preset")
            .field("schema", &PresetDocument::schema,
                   schema::string().pattern("^supple\\.preset/1\\.0$", "supple.preset/1.0"))
            .field("version", &PresetDocument::version, schema::integer().min(1).max(1))
            .field("plugin", &PresetDocument::plugin, schema::string().minLength(1))
            .field("plugin_name", &PresetDocument::pluginName)
            .field("name", &PresetDocument::name, schema::string().minLength(1))
            .field("tags", &PresetDocument::tags)
            .field("notes", &PresetDocument::notes)
            .field("patch", &PresetDocument::patch)
            .field("state", &PresetDocument::state)
            .build();
    return value;
}

constexpr PresetKind kKind{"plug-in preset", "fx.preset_name", "fx.preset_exists",
                           "fx.unknown_preset", "fx.preset.list"};

// A folder no other plug-in id shares.
PresetStore userStore(const EngineApp& app, const model::PluginRef& plugin) {
    return {app.options().presetDir / paths::idFolder(plugin.id), kKind};
}

const model::FxInstance* presetFx(const model::Session& s, const std::string& fx, Id& id) {
    auto parsed = Id::parse(fx);
    if (!parsed || parsed->kind != model::Kind::Fx) return nullptr;
    id = *parsed;
    return s.fx.find(id);
}

Error unknownFx(const std::string& fx) {
    return Error("fx.unknown", "no plugin instance " + fx, "/fx",
                 "use an fx id from fx.add, fx.copy or session.describe");
}

// The factory patches' names in the plugin's order; none for a plain plugin.
Result<std::vector<std::string>> factoryNames(EngineApp& app, Id id, const model::FxInstance& fx) {
    auto patches = app.fx().factoryPatches(id, fx);
    if (!patches) return std::move(patches).error();
    std::vector<std::string> names;
    if (patches->isArray())
        for (const auto& p : patches->asArray())
            if (const auto* name = p.find("name"); name && name->isString())
                names.push_back(name->asString());
    return names;
}

struct UserPreset {
    std::string name;
    fs::path path;
    PresetDocument doc;
    bool legacy = false;
};

// Adds the plug-in's presets in `store` to `rows`. A document that does not
// parse is skipped with a warning, one for another plug-in without.
Status readPresets(const PresetStore& store, const model::FxInstance& fx, bool legacy,
                   cmd::Context& ctx, std::vector<UserPreset>& rows) {
    auto files = store.files();
    if (!files) return std::move(files).error();
    for (const fs::path& file : *files) {
        auto doc = readPreset(file, presetSchema());
        if (doc && doc->plugin != fx.plugin.id) continue;
        if (doc && doc->patch.has_value() == doc->state.has_value())
            doc = Error("fx.preset_invalid", "a preset needs exactly one patch or state", "/state",
                        "save the preset again");
        if (doc)
            rows.push_back({doc->name, file, std::move(*doc), legacy});
        else
            ctx.warn("fx.preset_invalid", file.string() + ": " + doc.error().message);
    }
    return {};
}

// Sorted by name, those in the plug-in's own folder before those of the same
// name in the folder earlier versions used (which other plug-ins' ids share).
Result<std::vector<UserPreset>> userPresets(const EngineApp& app, const model::FxInstance& fx,
                                            cmd::Context& ctx) {
    std::vector<UserPreset> rows;
    SUPPLE_TRY(readPresets(userStore(app, fx.plugin), fx, false, ctx, rows));
    const PresetStore older(app.options().presetDir / paths::legacyIdFolder(fx.plugin.id), kKind);
    SUPPLE_TRY(readPresets(older, fx, true, ctx, rows));
    std::sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) {
        return std::tie(a.name, a.legacy, a.path) < std::tie(b.name, b.legacy, b.path);
    });
    return rows;
}

// The plug-in of `fx`, if it may have presets of its own. A semantic one's factory patches and the
// user's presets are all it has.
std::optional<host::PluginInfo> withLibrary(EngineApp& app, const model::FxInstance& fx) {
    auto info = app.plugins().find(fx.plugin.id);
    if (!info || info->semantic) return std::nullopt;
    return std::move(*info);
}

struct OwnPresets {
    std::vector<host::NativePreset> rows;  // the programs of a VST3, then what a search found
    std::optional<std::string> problem;    // why some are missing
};

OwnPresets ownPresets(EngineApp& app, Id id, const model::FxInstance& fx,
                      const host::PluginInfo& info) {
    OwnPresets own;
    if (info.format == "vst3") {
        // One that failed cannot say, and has the presets kept here all the same.
        auto programs = app.fx().programs(id, fx);
        if (programs)
            own.rows = std::move(*programs);
        else
            own.problem = programs.error().message;
    }
    if (const auto& found = app.plugins().presetSearch(info).found) {
        own.rows.insert(own.rows.end(), found->presets.begin(), found->presets.end());
        if (found->problem)
            own.problem = found->problem->message;
        else if (found->truncated)
            own.problem = "there are more than were read; keep fewer files in its preset folders";
    }
    return own;
}

host::PresetScanOptions searchOptions(const EngineApp& app) {
    return {.folders = app.options().vst3PresetFolders};
}

// Keeps what a search found. One that failed says so, and leaves what an earlier one did.
void take(PluginLibrary::PresetSearch& search, host::PresetListing found) {
    if (found.problem && search.found) found.presets = std::move(search.found->presets);
    search.found = std::move(found);
}

// A job for one who asks for the presets of `info`: of the search that runs, or of a new one. Who
// waits gets one of their own, since the answer is to what they asked and their cancel is theirs.
// Those who don't, share one.
std::string searchInBackground(EngineApp& engine, cmd::Context& ctx, const host::PluginInfo& info,
                               bool waits) {
    auto& jobs = ctx.service<cmd::JobManager>();
    auto& search = engine.plugins().presetSearch(info);
    const bool runs = search.running && search.running->wanted();
    if (runs && !waits && !search.job.empty() && !jobs.cancelled(search.job)) return search.job;
    const std::string id = jobs.create();
    if (!waits) search.job = id;
    if (runs && search.running->join(jobs, id)) return id;
    const auto run = search.running = std::make_shared<PresetSearchJobs>(jobs, id);
    if (waits) search.job.clear();
    engine.startJob([&engine, &jobs, &dispatcher = ctx.service<cmd::Dispatcher>(), run, info,
                     options = searchOptions(engine)](StopToken stop) mutable {
        options.cancelled = [&] { return stop.stop_requested() || !run->wanted(); };
        auto found = host::findPresets(info, options);
        if (options.cancelled()) return;
        dispatcher.post("fx.preset.found",
                        [&engine, &jobs, run, info, found = std::move(found)]() mutable -> Status {
                            const auto result = json::Value::object(
                                {{"presets", static_cast<std::int64_t>(found.presets.size())}});
                            take(engine.plugins().presetSearch(info), std::move(found));
                            // One that was cancelled stays so.
                            for (const auto& job : run->end()) (void)jobs.complete(job, result);
                            return okStatus();
                        });
    });
    return id;
}

struct PresetArgs {
    std::string fx;
    std::optional<std::string> name, source, id;
    // What the preset gave: the files, the bank and the plug-in may be others by the time a branch
    // is merged.
    std::optional<std::string> state;
    std::optional<json::Value> patch;
};

struct PresetDeleteArgs {
    std::string fx, name;
};

struct PresetSaveArgs {
    std::string fx, name;
    bool replace = false;
};

struct PresetEntry {
    std::string name, source;
    std::optional<std::string> path, id, group;
    std::optional<bool> factory;
};

struct PresetListArgs {
    std::string fx;
    std::optional<std::string> filter;
    bool refresh = false;
    std::optional<bool> wait;
};

struct PresetListResult {
    std::vector<PresetEntry> presets;
    std::optional<std::string> problem, job;
};

struct PresetLoadResult {
    std::string name, source;
};

struct PathResult {
    std::string path;
};

const schema::Schema<PresetListResult>& presetListSchema() {
    static const auto value = [] {
        const auto entry =
            schema::object<PresetEntry>("fx_preset_entry")
                .field("name", &PresetEntry::name)
                .field("source", &PresetEntry::source)
                .field("path", &PresetEntry::path)
                .field("id", &PresetEntry::id,
                       schema::string().doc("Names a preset of source plugin for fx.preset.load."))
                .field("group", &PresetEntry::group,
                       schema::string().doc("Its folder or category in the plug-in's library."))
                .field("factory", &PresetEntry::factory,
                       schema::boolean().doc("Of source plugin: it came with the plug-in."))
                .build();
        return schema::object<PresetListResult>("fx_preset_list_result")
            .field("presets", &PresetListResult::presets, schema::arrayOf(entry))
            .field("problem", &PresetListResult::problem,
                   schema::string().doc("Why presets of the plug-in's own are missing."))
            .field("job", &PresetListResult::job,
                   schema::string().doc("The search that runs, with wait: false."))
            .build();
    }();
    return value;
}

// The presets as far as they are known.
Result<PresetListResult> knownPresets(EngineApp& app, const PresetListArgs& a, cmd::Context& ctx) {
    const auto s = app.view();
    Id id;
    const auto* fx = presetFx(s, a.fx, id);
    if (!fx) return unknownFx(a.fx);
    auto factory = factoryNames(app, id, *fx);
    if (!factory) return std::move(factory).error();
    auto user = userPresets(app, *fx, ctx);
    if (!user) return std::move(user).error();
    OwnPresets own;
    if (const auto info = withLibrary(app, *fx)) own = ownPresets(app, id, *fx, *info);
    const auto wanted = [&](const std::string& name, const std::string& group = {}) {
        return !a.filter || ascii::containsIgnoreCase(name, *a.filter) ||
               ascii::containsIgnoreCase(group, *a.filter);
    };
    PresetListResult result;
    result.problem = std::move(own.problem);
    auto& rows = result.presets;
    for (auto& name : *factory)
        if (wanted(name)) rows.push_back({.name = std::move(name), .source = "factory"});
    for (auto& p : *user)
        if (wanted(p.name) &&
            (rows.empty() || rows.back().source != "user" || rows.back().name != p.name))
            rows.push_back({.name = p.name, .source = "user", .path = p.path.string()});
    for (auto& p : own.rows) {
        if (!wanted(p.name, p.group)) continue;
        PresetEntry row{.name = p.name, .source = "plugin", .id = p.id(), .factory = p.factory};
        if (!p.group.empty()) row.group = std::move(p.group);
        if (p.kind == host::NativePreset::Kind::VstFile ||
            p.kind == host::NativePreset::Kind::ClapFile)
            row.path = std::move(p.location);
        rows.push_back(std::move(row));
    }
    return result;
}

Result<PresetListResult> fxPresetList(const PresetListArgs& a, cmd::Context& ctx) {
    auto& app = ctx.service<EngineApp>();
    const auto s = app.view();
    Id id;
    const auto* fx = presetFx(s, a.fx, id);
    if (!fx) return unknownFx(a.fx);
    std::optional<std::string> job;
    const auto info = withLibrary(app, *fx);
    if (info && (a.refresh || !app.plugins().presetSearch(*info).found)) {
        const bool wait = a.wait.value_or(true);
        if (!wait || ctx.canAnswerLater()) job = searchInBackground(app, ctx, *info, wait);
        if (wait && job)
            return ctx.answerLater(
                {.job = std::move(*job), .finish = [&app, a](json::Value& out, cmd::Context& to) {
                     auto known = knownPresets(app, a, to);
                     if (!known) to.warn(known.error().code, known.error().message);
                     out = presetListSchema().encode(known ? *known : PresetListResult{});
                 }});
        if (wait)
            take(app.plugins().presetSearch(*info), host::findPresets(*info, searchOptions(app)));
    }
    auto known = knownPresets(app, a, ctx);
    if (known) known->job = std::move(job);
    return known;
}

void addFxPresetList(cmd::Registry& registry) {
    cmd::Command<PresetListArgs, PresetListResult> c("fx.preset.list", cmd::Kind::Query);
    c.summary = "List a plugin's presets: its factory ones, the user's, then its own library.";
    c.description =
        "source factory: the plugin's own patches in its order (read-only; the same as "
        "fx.patch.list's names). source user: the user's saved presets for this plugin, "
        "sorted by name, with their file path. source plugin: what another maker's plugin "
        "brings: .vstpreset files and programs of a VST3, or what a CLAP's preset discovery "
        "finds. Read-only, by group, each with an id. The first call in a run searches for "
        "these, which can take seconds; later ones answer from what was found until refresh: "
        "true or plugin.scan. wait: false answers at once with what is known and the search's "
        "job. A synth may have thousands: use filter. See fx.preset.load and fx.preset.save.";
    c.tags = {"fx", "presets"};
    c.args = schema::object<PresetListArgs>("fx_preset_list_args")
                 .field("fx", &PresetListArgs::fx, schema::string().pattern("^fx_[0-9]+$", "fx id"))
                 .field("filter", &PresetListArgs::filter,
                        schema::string().minLength(1).doc("Part of a name or group, in any case."))
                 .field("refresh", &PresetListArgs::refresh,
                        schema::boolean().doc("Search the plugin's own library again."))
                 .defaultValue(false)
                 .field("wait", &PresetListArgs::wait,
                        schema::boolean().doc("false: search in the background (default true)."))
                 .build();
    c.result = presetListSchema();
    c.errors = {{"fx.unknown", "no such plugin instance", "use an fx id from fx.add"}};
    c.examples = {{"List presets", j(R"({"fx":"fx_2"})"), j(R"({"presets":[]})"), "song_with_fx"}};
    c.run = fxPresetList;
    addChecked(registry, std::move(c));
}

// Keeps `state` as the whole of the plug-in's settings.
void setState(EngineApp& app, Id id, const std::string& hash,
              std::shared_ptr<const model::Blob> state) {
    if (app.view().fx.find(id)->state == hash) app.instances().loadAgain(id);
    app.txn().putBlob(hash, std::move(state));
    app.txn().modify<model::FxInstance>(id, [&](model::FxInstance& f) {
        f.state = hash;
        f.params.clear();  // the state holds every value
        f.displaced.clear();
    });
}

void setState(EngineApp& app, Id id, std::vector<std::uint8_t> state) {
    const std::string hash = detail::stateHash(state);
    setState(app, id, hash, std::make_shared<const model::Blob>(model::Blob{std::move(state)}));
}

// Tells the automation what `loaded`, an instance with the preset's settings, has now.
void recordLoaded(cmd::Context& ctx, const model::Session& before, Id id,
                  const host::Instance& loaded) {
    recordSettings(ctx, before, id, [&](const EnvDomain& domain) -> std::optional<double> {
        if (!domain.paramId) return std::nullopt;
        const auto value = loaded.paramValue(*domain.paramId);
        return value ? std::optional(*value) : std::nullopt;
    });
}

// Loads one of the plug-in's own on a probe, and keeps the state that leaves: the project never
// needs the preset itself again.
Result<PresetLoadResult> loadOwnPreset(EngineApp& app, Id id, const model::FxInstance& fx,
                                       const host::PluginInfo& info,
                                       const host::NativePreset& preset, cmd::Context& ctx) {
    const model::Session before = app.view();
    const auto invalid = [&](const Error& e) {
        return Error("fx.preset_invalid", e.message, "/name",
                     e.hint.empty() ? "list the presets again with refresh: true" : e.hint);
    };
    // A file is all of the settings. A program is one parameter of those the plug-in has, whose
    // bank and other parts stay.
    const bool program = preset.kind == host::NativePreset::Kind::Vst3Program;
    auto probe = program ? app.fx().twin(id, fx) : app.plugins().make(info);
    if (!probe) return program ? invalid(probe.error()) : std::move(probe).error();
    host::Instance& instance = **probe;
    if (program) {
        const auto there = instance.programs();
        if (!there) return invalid(there.error());
        if (std::ranges::none_of(*there, [&](const auto& p) { return p.id() == preset.id(); }))
            return invalid(Error("", "the plug-in has no program \"" + preset.name + "\" now"));
    }
    if (auto loaded = instance.loadPreset(preset); !loaded) return invalid(loaded.error());
    // Some plug-ins only take note of it, and load it when their main thread is served or while
    // they process.
    instance.serviceMainThread();
    if (auto settled = instance.settleEdits(app.view().project->sampleRate); !settled)
        return invalid(settled.error());
    instance.serviceMainThread();
    auto state = instance.saveState();
    if (!state) return invalid(state.error());
    // What a program sets the edit controller may only learn from the state.
    if (std::ranges::any_of(before.envelopes,
                            [&](const auto& e) { return e.value->target.object == id; }))
        if (auto again = instance.loadState(*state); !again) return invalid(again.error());
    setState(app, id, std::move(*state));
    recordLoaded(ctx, before, id, instance);
    return PresetLoadResult{preset.name, "plugin"};
}

// The one of the plug-in's own presets that `a` names, if any.
Result<std::optional<host::NativePreset>> chosenOwn(const std::vector<host::NativePreset>& rows,
                                                    const PresetArgs& a) {
    const auto named = [&](const host::NativePreset& p) {
        return a.id ? p.id() == *a.id : p.name == *a.name;
    };
    const auto first = std::ranges::find_if(rows, named);
    if (first == rows.end()) return std::optional<host::NativePreset>{};
    if (!a.id && std::find_if(first + 1, rows.end(), named) != rows.end())
        return Error("fx.preset_ambiguous",
                     "the plug-in has several presets named '" + *a.name + "'", "/name",
                     "give the id of one, from fx.preset.list");
    return std::optional(*first);
}

// Gives the FX what an earlier run of the command took from the preset.
Status loadRecorded(EngineApp& app, Id id, const model::FxInstance& fx, const PresetArgs& a) {
    if (a.patch) {
        auto patch = app.fx().mergedPatch(fx, *a.patch, true);
        if (!patch) return std::move(patch).error();
        app.txn().modify<model::FxInstance>(id, [&](model::FxInstance& f) { f.patch = *patch; });
        return {};
    }
    if (fx.patch)
        return Error("fx.preset_invalid", "a semantic plugin has a patch and no state", "/state",
                     "give its patch");
    auto blob = detail::keptState(app, *a.state);
    if (!blob)
        return Error("fx.state_missing", "no kept version holds the state " + *a.state, "/state",
                     "load the preset by its name or id");
    setState(app, id, *a.state, std::move(blob));
    return {};
}

Result<PresetLoadResult> loadPreset(EngineApp& app, Id id, const model::FxInstance& fx,
                                    const PresetArgs& a, cmd::Context& ctx) {
    const model::Session before = app.view();
    if (!a.id && !a.name)
        return Error("fx.unknown_preset", "no preset is named", "/name",
                     "give a name or an id from fx.preset.list");
    const auto from = [&](std::string_view source) {
        return source == "plugin" ? a.id || !a.source || *a.source == source
                                  : !a.id && (!a.source || *a.source == source);
    };
    std::vector<std::string> factory;
    if (from("factory")) {
        auto names = factoryNames(app, id, fx);
        if (!names) return std::move(names).error();
        factory = std::move(*names);
    }
    std::vector<UserPreset> user;
    if (from("user")) {
        auto rows = userPresets(app, fx, ctx);
        if (!rows) return std::move(rows).error();
        user = std::move(*rows);
    }
    const bool inFactory =
        a.name && std::find(factory.begin(), factory.end(), *a.name) != factory.end();
    const auto mine =
        std::find_if(user.begin(), user.end(), [&](const auto& p) { return p.name == *a.name; });
    const bool inUser = mine != user.end();
    if (inFactory && inUser)
        return Error("fx.preset_ambiguous",
                     "both a factory and a user preset are named '" + *a.name + "'", "/source",
                     "add source: factory or source: user");
    if (!inFactory && !inUser) {
        const Error unknown =
            a.id ? Error("fx.unknown_preset", "no preset with the id '" + *a.id + "'", "/id",
                         "choose one from fx.preset.list {refresh: true}")
                 : Error("fx.unknown_preset", "no preset named '" + *a.name + "'", "/name",
                         "choose a name from fx.preset.list");
        if (!from("plugin")) return unknown;
        const auto info = withLibrary(app, fx);
        if (!info) return unknown;
        auto chosen = chosenOwn(ownPresets(app, id, fx, *info).rows, a);
        if (auto& search = app.plugins().presetSearch(*info); chosen && !*chosen && !search.found) {
            // An edit is one step to undo and can't wait for a job.
            take(search, host::findPresets(*info, searchOptions(app)));
            chosen = chosenOwn(ownPresets(app, id, fx, *info).rows, a);
        }
        if (!chosen) return std::move(chosen).error();
        if (!*chosen) return unknown;
        return loadOwnPreset(app, id, fx, *info, **chosen, ctx);
    }
    if (inFactory) {
        auto args = json::Value::object({{"fx", a.fx}, {"name", *a.name}});
        auto set = invokeCommand("fx.patch.set", std::move(args), ctx);
        if (!set) return std::move(set).error();
        return PresetLoadResult{*a.name, "factory"};
    }
    const PresetDocument& doc = mine->doc;
    if (doc.patch) {
        auto patch = app.fx().mergedPatch(fx, *doc.patch, true);
        if (!patch)
            return Error("fx.preset_invalid", mine->path.string() + ": " + patch.error().message,
                         "/name", "the plugin refused this preset; save it again or delete it");
        app.txn().modify<model::FxInstance>(id, [&](model::FxInstance& f) { f.patch = *patch; });
        recordPatch(ctx, before, id, *patch);
        return PresetLoadResult{*a.name, "user"};
    }
    auto info = app.plugins().find(fx.plugin.id);
    if (!info) return std::move(info).error();
    if (info->semantic)
        return Error("fx.preset_invalid",
                     mine->path.string() + " holds a plain state for a semantic plugin", "/name",
                     "save the preset again");
    auto bytes = base64Decode(*doc.state);
    if (!bytes)
        return Error("fx.preset_invalid", mine->path.string() + ": the state is not base64",
                     "/name", "save the preset again");
    // The plugin checks the state on a probe before the model changes.
    auto probe = app.plugins().make(*info);
    if (!probe) return std::move(probe).error();
    if (auto loaded = (*probe)->loadState(*bytes); !loaded)
        return Error("fx.preset_invalid", mine->path.string() + ": " + loaded.error().message,
                     "/name", "the plugin refused this preset; save it again or delete it");
    setState(app, id, std::move(*bytes));
    recordLoaded(ctx, before, id, **probe);
    return PresetLoadResult{*a.name, "user"};
}

const schema::Schema<PresetArgs>& presetLoadSchema() {
    static const auto value =
        schema::object<PresetArgs>("fx_preset_load_args")
            .field("fx", &PresetArgs::fx, schema::string().pattern("^fx_[0-9]+$", "fx id"))
            .field("name", &PresetArgs::name, schema::string().minLength(1))
            .field("source", &PresetArgs::source,
                   schema::string().pattern("^(factory|user|plugin)$", "factory, user or plugin"))
            .field("id", &PresetArgs::id,
                   schema::string().minLength(1).doc("Of a preset of source plugin."))
            .field("state", &PresetArgs::state,
                   schema::string()
                       .pattern("^sha256:[0-9a-f]{64}$", "a state hash")
                       .doc("Recorded in history: the state that the preset gave, which a merge "
                            "takes instead of the preset."))
            .field("patch", &PresetArgs::patch,
                   schema::any().doc("Recorded in history: the same for a semantic plugin."))
            .build();
    return value;
}

Result<PresetLoadResult> fxPresetLoad(const PresetArgs& a, cmd::Context& ctx) {
    auto& app = ctx.service<EngineApp>();
    const auto s = app.view();
    Id id;
    const auto* fx = presetFx(s, a.fx, id);
    if (!fx) return unknownFx(a.fx);
    if (a.state || a.patch) {
        SUPPLE_TRY(loadRecorded(app, id, *fx, a));
        return PresetLoadResult{a.name.value_or(""), a.source.value_or("")};
    }
    SUPPLE_TRY(app.history().unrecorded("the preset"));
    auto loaded = loadPreset(app, id, *fx, a, ctx);
    if (!loaded) return loaded;
    PresetArgs recorded = a;
    recorded.name = loaded->name;
    recorded.source = loaded->source;
    const auto now = app.txn().get<model::FxInstance>(id);
    if (now->patch)
        recorded.patch = now->patch;
    else
        recorded.state = now->state;
    ctx.setResolvedArgs(presetLoadSchema().encode(recorded));
    return loaded;
}

void addFxPresetLoad(cmd::Registry& registry) {
    cmd::Command<PresetArgs, PresetLoadResult> c("fx.preset.load", cmd::Kind::Edit);
    c.summary = "Apply a factory, user or plugin preset to a plugin instance in one undo step.";
    c.description =
        "name from fx.preset.list, or id for one of source plugin, whose names may repeat. "
        "source is needed only when a factory and a user preset have the name; one of source "
        "plugin is taken when neither has it. A factory preset or a semantic plugin's user "
        "preset replaces the whole patch (omitted parameters take defaults); any other gives "
        "the plugin's whole state, which the project keeps, so the preset may go afterwards. "
        "Options such as wet and bypass are not part of a preset. A value it changes that a drawn "
        "envelope plays is kept but not heard (warning automation.overrides); an envelope of one "
        "point follows the value.";
    c.tags = {"fx", "presets"};
    c.args = presetLoadSchema();
    c.result = schema::object<PresetLoadResult>("fx_preset_load_result")
                   .field("name", &PresetLoadResult::name)
                   .field("source", &PresetLoadResult::source)
                   .build();
    c.errors = {
        {"fx.unknown_preset", "no preset has that name", "choose a name from fx.preset.list"},
        {"fx.preset_ambiguous", "two presets share the name",
         "add source: factory or source: user, or give the id"},
        {"fx.preset_invalid", "the preset is not valid for this plugin", "save the preset again"},
        {"fx.state_missing", "no kept version holds the recorded state",
         "load the preset by its name or id"}};
    c.examples = {{"Load a saved preset", j(R"({"fx":"fx_2","name":"Quiet"})"),
                   j(R"({"name":"Quiet","source":"user"})"), "song_with_preset"}};
    c.sets = cmd::Sets::Together;
    c.run = fxPresetLoad;
    addChecked(registry, std::move(c));
}

Result<PathResult> fxPresetSave(const PresetSaveArgs& a, cmd::Context& ctx) {
    auto& app = ctx.service<EngineApp>();
    const auto s = app.view();
    Id id;
    const auto* fx = presetFx(s, a.fx, id);
    if (!fx) return unknownFx(a.fx);
    const PresetStore store = userStore(app, fx->plugin);
    SUPPLE_TRY(store.checkNewName(a.name));
    auto factory = factoryNames(app, id, *fx);
    if (!factory) return std::move(factory).error();
    if (std::find(factory->begin(), factory->end(), a.name) != factory->end())
        return Error("fx.preset_factory", "'" + a.name + "' is one of the plugin's own presets",
                     "/name", "choose another name; factory presets are read-only");
    PresetDocument doc;
    doc.schema = "supple.preset/1.0";
    doc.plugin = fx->plugin.id;
    doc.pluginName = fx->plugin.name;
    doc.name = a.name;
    doc.tags = std::vector<std::string>{};
    doc.notes = "";
    // The running plugin's settings when there is one, else the model's.
    model::FxInstance now = *fx;
    now.patch.reset();
    std::shared_ptr<const model::Blob> blob;
    SUPPLE_TRY(detail::captureLiveState(app, id, now, blob));
    if (!blob && !now.patch && fx->state)  // not running
        if (const auto kept = s.blobs.find(*fx->state); kept != s.blobs.end()) blob = kept->second;
    if (blob) {
        std::string why;
        doc.state = base64Encode(detail::settleState(app, now, std::move(blob), &why)->data);
        if (!now.displaced.empty())
            ctx.warn(
                "fx.state",
                fx->plugin.name +
                    ": the preset has what automation moves as it is now, not its own value (" +
                    why + ")",
                "/fx");
    } else if (now.patch) {
        doc.patch = *now.patch;
    } else {
        auto effects = detail::encodeEffects(app, s, {id});
        if (!effects) return std::move(effects).error();
        const json::Value& entry = effects->front();
        if (const auto* patch = entry.find("patch"))
            doc.patch = *patch;
        else
            doc.state = entry.find("state")->asString();
    }
    auto user = userPresets(app, *fx, ctx);
    if (!user) return std::move(user).error();
    const auto taken = [&](const UserPreset& p) { return p.name == a.name; };
    if (!a.replace && std::any_of(user->begin(), user->end(), taken))
        return Error("fx.preset_exists", "a user preset named '" + a.name + "' exists", "/name",
                     "choose another name or set replace: true");
    auto file = store.save(a.name, presetSchema().encode(doc), a.replace);
    if (!file) return std::move(file).error();
    std::error_code ec;
    // A copy of the same name in the older folder would come back.
    for (const auto& p : *user)
        if (p.legacy && taken(p)) fs::remove(p.path, ec);
    return PathResult{file->string()};
}

void addFxPresetSave(cmd::Registry& registry) {
    cmd::Command<PresetSaveArgs, PathResult> c("fx.preset.save", cmd::Kind::Action);
    c.summary = "Save a plugin instance's current settings as a named user preset.";
    c.description =
        "Saves what the running plugin has now (editor edits included): the patch of a "
        "semantic plugin, else its state. The preset is the user's, for every instance of "
        "this plugin in any project. A factory preset's name cannot be taken; replace: true "
        "overwrites a user preset of that name.";
    c.tags = {"fx", "presets"};
    c.args = schema::object<PresetSaveArgs>("fx_preset_save_args")
                 .field("fx", &PresetSaveArgs::fx, schema::string().pattern("^fx_[0-9]+$", "fx id"))
                 .field("name", &PresetSaveArgs::name, schema::string().minLength(1))
                 .field("replace", &PresetSaveArgs::replace)
                 .defaultValue(false)
                 .build();
    c.result = schema::object<PathResult>("fx_preset_save_result")
                   .field("path", &PathResult::path)
                   .build();
    c.errors = {{"fx.preset_name", "invalid preset name", "use a name without path separators"},
                {"fx.preset_factory", "a factory preset has the name",
                 "choose another name; factory presets are read-only"},
                {"fx.preset_exists", "a user preset has the name",
                 "choose another name or set replace: true"}};
    c.examples = {{"Save the gain's settings", j(R"({"fx":"fx_2","name":"Quiet"})"),
                   j(R"({"path":"<any>"})"), "song_with_fx"}};
    c.run = fxPresetSave;
    addChecked(registry, std::move(c));
}

Result<PathResult> fxPresetDelete(const PresetDeleteArgs& a, cmd::Context& ctx) {
    auto& app = ctx.service<EngineApp>();
    const auto s = app.view();
    Id id;
    const auto* fx = presetFx(s, a.fx, id);
    if (!fx) return unknownFx(a.fx);
    auto user = userPresets(app, *fx, ctx);
    if (!user) return std::move(user).error();
    // Every copy: one in the older folder would come back.
    std::optional<std::string> deleted;
    for (const auto& p : *user)
        if (p.name == a.name) {
            std::error_code ec;
            if (!fs::remove(p.path, ec) || ec)
                return Error("fx.preset_delete",
                             "cannot delete " + p.path.string() + ": " + ec.message(), "/name",
                             "check the presets folder's permissions");
            if (!deleted) deleted = p.path.string();
        }
    if (deleted) return PathResult{*deleted};
    auto factory = factoryNames(app, id, *fx);
    if (factory && std::find(factory->begin(), factory->end(), a.name) != factory->end())
        return Error("fx.preset_factory", "'" + a.name + "' is one of the plugin's own presets",
                     "/name", "factory presets cannot be deleted; delete only user presets");
    return Error("fx.unknown_preset", "no user preset named '" + a.name + "'", "/name",
                 "choose a user preset from fx.preset.list");
}

void addFxPresetDelete(cmd::Registry& registry) {
    cmd::Command<PresetDeleteArgs, PathResult> c("fx.preset.delete", cmd::Kind::Action);
    c.summary = "Delete one of the user's presets for a plugin; factory presets stay.";
    c.description =
        "Removes the user preset's file. Factory presets belong to the plugin and cannot be "
        "deleted. Instances that loaded the preset keep their settings.";
    c.tags = {"fx", "presets"};
    c.args =
        schema::object<PresetDeleteArgs>("fx_preset_delete_args")
            .field("fx", &PresetDeleteArgs::fx, schema::string().pattern("^fx_[0-9]+$", "fx id"))
            .field("name", &PresetDeleteArgs::name, schema::string().minLength(1))
            .build();
    c.result = schema::object<PathResult>("fx_preset_delete_result")
                   .field("path", &PathResult::path)
                   .build();
    c.errors = {{"fx.unknown_preset", "no user preset has that name",
                 "choose a user preset from fx.preset.list"},
                {"fx.preset_factory", "factory presets cannot be deleted",
                 "delete only presets whose source is user"}};
    c.examples = {{"Delete a saved preset", j(R"({"fx":"fx_2","name":"Quiet"})"),
                   j(R"({"path":"<any>"})"), "song_with_preset"}};
    c.run = fxPresetDelete;
    addChecked(registry, std::move(c));
}

}  // namespace

void registerFxPresetCommands(cmd::Registry& registry) {
    addFxPresetList(registry);
    addFxPresetLoad(registry);
    addFxPresetSave(registry);
    addFxPresetDelete(registry);
}

}  // namespace supple::engine
