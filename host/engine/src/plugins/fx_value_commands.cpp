// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// An effect's values: fx.patch.*, fx.param.* and fx.meters.
#include <algorithm>
#include <utility>

#include "automation/env_domain.h"
#include "commands/command_helpers.h"
#include "commands/param_ref.h"
#include "plugins/plugin_inspect.h"
#include "supple/json/merge.h"
#include "supple/model/schemas.h"

namespace supple::engine {
namespace {
struct FxPatchArgs {
    std::string fx;
    json::Value patch;
};

struct FxParamSetArgs {
    std::string fx;
    json::Value values;
};

struct MergeResult {
    json::Value changed;
    std::string description;
    std::optional<std::vector<std::string>> inactive;
};

struct FxPatchGetArgs {
    std::string fx;
    bool changedOnly = false;
};

struct FxPatchResult {
    json::Value patch;
};

struct FxPatchSetArgs {
    std::string fx;
    std::optional<json::Value> patch;
    std::optional<std::string> name;
};

struct FxPatchListArgs {
    std::string fx;
};

struct FxPatchListResult {
    json::Value patches;
};

struct FxParamGetArgs {
    std::string fx, param;
};

struct FxParamResult {
    json::Value value;
};

enum class MetersFrom : std::uint8_t { Live, Render };

struct FxMetersArgs {
    std::string fx;
    MetersFrom from = MetersFrom::Live;
};

struct FxMetersResult {
    std::string source;
    json::Value meters;
};

// The values just set that the plug-in ignores with the patch `fx` now holds.
std::vector<std::string> inactiveParams(EngineApp& app, const model::FxInstance& fx,
                                        const json::Value& patch) {
    std::vector<std::string> out;
    const json::Value* set = patch.find("params");
    if (!set || !set->isObject()) return out;
    const auto schema = app.fx().schema(fx);
    const json::Value* known = schema ? schema->find("params") : nullptr;
    if (!known) return out;
    for (const auto& m : set->asObject()) {
        const json::Value* e = known->find(m.key);
        const json::Value* active = e ? e->find("active") : nullptr;
        if (active && active->isBool() && !active->asBool()) out.push_back(m.key);
    }
    return out;
}

Result<MergeResult> mergePatch(EngineApp& app, Id id, const json::Value& patch,
                               const char* patchPath) {
    const model::Session s = app.view();
    const model::FxInstance& fx = *s.fx.find(id);
    auto merged = app.fx().mergedPatch(fx, patch, false);
    if (!merged) return patchError(std::move(merged).error(), patchPath);
    // What the instance holds before: its saved patch, or for one never saved the defaults its
    // schema gives (an empty patch merged), so a first merge reports the members it changed, not
    // every default.
    json::Value before = json::Value::object();
    if (fx.patch)
        before = *fx.patch;
    else if (auto defaults = app.fx().mergedPatch(fx, json::Value::object(), false))
        before = std::move(*defaults);
    MergeResult r;
    auto changed = json::createMergePatch(before, *merged);
    r.changed = changed ? std::move(*changed) : json::Value::object();
    model::FxInstance next = fx;
    next.patch = std::move(*merged);
    if (auto text = app.fx().describe(next, true)) r.description = std::move(*text);
    if (auto inactive = inactiveParams(app, next, patch); !inactive.empty())
        r.inactive = std::move(inactive);
    app.txn().put<model::FxInstance>(id, std::move(next));
    return r;
}

schema::Schema<MergeResult> mergeResultSchema() {
    return schema::object<MergeResult>("merge_result")
        .field("changed", &MergeResult::changed)
        .field("description", &MergeResult::description)
        .field("inactive", &MergeResult::inactive,
               schema::arrayOf(schema::string())
                   .doc("Params set that do not apply with the new values: kept, and heard "
                        "once what fx.describe full's active_when names allows it"))
        .build();
}

// Tells the automation of the parameters just set.
void recordMoves(Context& ctx, Id id, const json::Value* values) {
    EngineApp& app = engine::app(ctx);
    const model::Session s = app.view();
    if (!values || !values->isObject() ||
        std::none_of(s.envelopes.begin(), s.envelopes.end(),
                     [&](const auto& e) { return e.value->target.object == id; }))
        return;
    for (const auto& m : values->asObject()) {
        const auto domain = envDomain(app, s, {id, m.key}, "");
        if (!domain) continue;
        if (const auto v = envValue(*domain, m.value, ""))
            recordMove(ctx, {id, domain->canonical}, *v);
    }
}

Result<MergeResult> fxPatchMerge(const FxPatchArgs& a, Context& ctx) {
    const auto id = existing<model::FxInstance>(app(ctx).view(), a.fx, "/fx");
    if (!id) return id.error();
    auto merged = mergePatch(app(ctx), *id, a.patch, "/patch");
    if (merged) recordMoves(ctx, *id, a.patch.find("params"));
    return merged;
}

void addFxPatchMerge(cmd::Registry& registry) {
    Command<FxPatchArgs, MergeResult> c("fx.patch.merge", Kind::Edit, cmd::Exposure::McpTool);
    c.summary = "Merge a partial patch into a plugin instance; returns the effective change.";
    c.description =
        "Semantic plugins only. Values in physical units: {\"params\": {\"gain\": \"-6 dB\"}}. "
        "changed holds only the members the merge changed: against the saved patch, or for an "
        "instance never saved against the plug-in's defaults (a value set to what it already "
        "is changes nothing).";
    c.tags = {"fx", "patch"};
    c.args = schema::object<FxPatchArgs>("fx_patch_args")
                 .field("fx", &FxPatchArgs::fx, idArg("fx", "Plugin instance"))
                 .field("patch", &FxPatchArgs::patch)
                 .build();
    c.result = mergeResultSchema();
    c.examples = {{"Turn the gain down",
                   j(R"({"fx": "fx_2", "patch": {"params": {"gain": "-6 dB"}}})"),
                   j(R"({"changed": "<any>", "description": "<any>"})"), "song_with_fx"}};
    c.sets = cmd::Sets::Together;
    c.run = fxPatchMerge;
    addChecked(registry, std::move(c));
}

// A plug-in without a semantic schema: values by parameter name or id. `touches`: the window's
// edits are the "last touched parameter" (ADR-0027).
Result<MergeResult> setPlain(EngineApp& app, Id id, const json::Value& values, bool touches) {
    auto changed = app.setPlainParams(id, values);
    if (!changed) return changed.error();
    if (touches && changed->isObject())
        if (const auto list = app.fx().params(*app.view().fx.find(id)))
            for (const auto& m : changed->asObject())
                if (const auto ref = detail::resolveParam(*list, nullptr, m.key, ""))
                    app.pluginEdits().touch(id, ref->canonical);
    return MergeResult{std::move(*changed), "Plugin parameters updated", std::nullopt};
}

Result<MergeResult> fxParamSet(const FxParamSetArgs& a, Context& ctx) {
    EngineApp& app = engine::app(ctx);
    const auto id = existing<model::FxInstance>(app.view(), a.fx, "/fx");
    if (!id) return id.error();
    const auto schema = app.fx().schema(*app.view().fx.find(*id));
    if (!schema) return schema.error();
    const bool touches = ctx.origin().type == cmd::Origin::Type::Ui;
    if (schema->isNull()) {
        auto set = setPlain(app, *id, a.values, touches);
        if (set) recordMoves(ctx, *id, &a.values);
        return set;
    }
    auto merged = mergePatch(app, *id, json::Value::object({{"params", a.values}}), "/values");
    if (!merged || !a.values.isObject()) return merged;
    if (touches)
        for (const auto& m : a.values.asObject()) app.pluginEdits().touch(*id, m.key);
    recordMoves(ctx, *id, &a.values);
    return merged;
}

void addFxParamSet(cmd::Registry& registry) {
    Command<FxParamSetArgs, MergeResult> c("fx.param.set", Kind::Edit);
    c.summary = "Set semantic parameters in units, or plain plugin parameters by name/id.";
    c.description =
        "Plain CLAP/VST3 values use the declared range or plugin text; read-only parameters "
        "refuse edits. One that a drawn envelope plays is kept but not heard (warning "
        "automation.overrides); an envelope of one point follows the value.";
    c.tags = {"fx", "params"};
    c.args = schema::object<FxParamSetArgs>("fx_param_set_args")
                 .field("fx", &FxParamSetArgs::fx, idArg("fx", "Plugin instance"))
                 .field("values", &FxParamSetArgs::values)
                 .build();
    c.result = mergeResultSchema();
    c.examples = {{"Set the gain", j(R"({"fx": "fx_2", "values": {"gain": -3}})"),
                   j(R"({"changed": "<any>", "description": "<any>"})"), "song_with_fx"}};
    c.sets = cmd::Sets::Together;
    c.run = fxParamSet;
    addChecked(registry, std::move(c));
}

Result<FxPatchResult> fxPatchGet(const FxPatchGetArgs& a, Context& ctx) {
    const auto s = app(ctx).view();
    auto id = existing<model::FxInstance>(s, a.fx, "/fx");
    if (!id) return id.error();
    const auto& fx = *s.fx.find(*id);
    auto effective = app(ctx).fx().mergedPatch(fx, json::Value::object(), false);
    if (!effective) return std::move(effective).error();
    if (a.changedOnly) {
        model::FxInstance defaults = fx;
        defaults.patch.reset();
        auto baseline = app(ctx).fx().mergedPatch(defaults, json::Value::object(), false);
        if (!baseline) return std::move(baseline).error();
        auto diff = json::createMergePatch(*baseline, *effective);
        if (!diff) return std::move(diff).error();
        return FxPatchResult{std::move(*diff)};
    }
    return FxPatchResult{std::move(*effective)};
}

void addFxPatchGet(cmd::Registry& registry) {
    Command<FxPatchGetArgs, FxPatchResult> c("fx.patch.get", Kind::Query, cmd::Exposure::McpTool);
    c.summary = "Read a semantic plugin's saved patch.";
    c.tags = {"fx", "patch"};
    c.args = schema::object<FxPatchGetArgs>("fx_patch_get_args")
                 .field("fx", &FxPatchGetArgs::fx, idArg("fx", "Plugin instance"))
                 .field("changed_only", &FxPatchGetArgs::changedOnly)
                 .defaultValue(false)
                 .build();
    c.result = schema::object<FxPatchResult>("fx_patch_result")
                   .field("patch", &FxPatchResult::patch)
                   .build();
    c.examples = {{"Read gain", j(R"({"fx":"fx_2"})"), j(R"({"patch":"<any>"})"), "song_with_fx"}};
    c.run = fxPatchGet;
    addChecked(registry, std::move(c));
}

Result<FxPatchListResult> fxPatchList(const FxPatchListArgs& a, Context& ctx) {
    const auto s = app(ctx).view();
    auto id = existing<model::FxInstance>(s, a.fx, "/fx");
    if (!id) return id.error();
    auto patches = app(ctx).fx().factoryPatches(*id, *s.fx.find(*id));
    if (!patches) return std::move(patches).error();
    return FxPatchListResult{std::move(*patches)};
}

void addFxPatchList(cmd::Registry& registry) {
    Command<FxPatchListArgs, FxPatchListResult> c("fx.patch.list", Kind::Query);
    c.summary = "List an instance's read-only factory patches, by name.";
    c.tags = {"fx", "patch"};
    c.args = schema::object<FxPatchListArgs>("fx_patch_list_args")
                 .field("fx", &FxPatchListArgs::fx, idArg("fx", "Plugin instance"))
                 .build();
    c.result = schema::object<FxPatchListResult>("fx_patch_list_result")
                   .field("patches", &FxPatchListResult::patches)
                   .build();
    c.examples = {
        {"List factory patches", j(R"({"fx":"fx_2"})"), j(R"({"patches":[]})"), "song_with_fx"}};
    c.run = fxPatchList;
    addChecked(registry, std::move(c));
}

Result<json::Value> factoryPatch(EngineApp& app, Id id, const std::string& name) {
    const auto patches = app.fx().factoryPatches(id, *app.view().fx.find(id));
    if (!patches) return patches.error();
    std::string names;
    for (const auto& candidate : patches->asArray()) {
        const auto& own = candidate.find("name")->asString();
        if (own == name) return candidate;
        names += (names.empty() ? "" : ", ") + own;
    }
    return Error("fx.unknown_factory_patch", "no factory patch named '" + name + "'", "/name",
                 names.empty() ? "this plugin has no factory patches; provide patch instead"
                               : "choose a name from fx.patch.list: " + names);
}

const schema::Schema<FxPatchSetArgs>& patchSetSchema() {
    static const auto value =
        schema::object<FxPatchSetArgs>("fx_patch_set_args")
            .field("fx", &FxPatchSetArgs::fx, idArg("fx", "Plugin instance"))
            .field("patch", &FxPatchSetArgs::patch)
            .field("name", &FxPatchSetArgs::name, schema::string().minLength(1).maxLength(64))
            .build();
    return value;
}

Result<FxPatchResult> fxPatchSet(const FxPatchSetArgs& a, Context& ctx) {
    if (a.patch.has_value() == a.name.has_value())
        return Error("fx.patch_args", "give exactly one of patch or name", "/patch",
                     "provide a complete patch, or a factory name from fx.patch.list");
    EngineApp& app = engine::app(ctx);
    const auto s = app.view();
    const auto id = existing<model::FxInstance>(s, a.fx, "/fx");
    if (!id) return id.error();
    if (a.name) SUPPLE_TRY(app.history().unrecorded("the patch"));
    const auto document = a.patch ? Result<json::Value>(*a.patch) : factoryPatch(app, *id, *a.name);
    if (!document) return document.error();
    auto patch = app.fx().mergedPatch(*s.fx.find(*id), *document, true);
    if (!patch) return patchError(std::move(patch).error());
    app.txn().modify<model::FxInstance>(*id, [&](model::FxInstance& fx) { fx.patch = *patch; });
    recordPatch(ctx, s, *id, *patch);
    // A plug-in, or the module it plays, may have another patch under the name when a branch is
    // merged.
    if (a.name) ctx.setResolvedArgs(patchSetSchema().encode({a.fx, *patch, {}}));
    return FxPatchResult{std::move(*patch)};
}

void addFxPatchSet(cmd::Registry& registry) {
    Command<FxPatchSetArgs, FxPatchResult> c("fx.patch.set", Kind::Edit);
    c.summary = "Replace a semantic patch, or apply a factory patch by name.";
    c.description =
        "Give exactly one of patch or name. Factory names come from fx.patch.list; omitted "
        "parameters take defaults. A value it changes that a drawn envelope plays is kept but not "
        "heard (warning automation.overrides); an envelope of one point follows the value.";
    c.tags = {"fx", "patch"};
    c.args = patchSetSchema();
    c.result = schema::object<FxPatchResult>("fx_patch_result")
                   .field("patch", &FxPatchResult::patch)
                   .build();
    c.examples = {
        {"Replace gain",
         j(R"({"fx":"fx_2","patch":{"schema":"supple.test-gain-patch/1.0","params":{"gain":-6}}})"),
         j(R"({"patch":"<any>"})"), "song_with_fx"}};
    c.sets = cmd::Sets::Together;
    c.run = fxPatchSet;
    addChecked(registry, std::move(c));
}

Result<FxParamResult> fxParamGet(const FxParamGetArgs& a, Context& ctx) {
    const auto s = app(ctx).view();
    auto id = existing<model::FxInstance>(s, a.fx, "/fx");
    if (!id) return id.error();
    const auto& fx = *s.fx.find(*id);
    auto effective = app(ctx).fx().mergedPatch(fx, json::Value::object(), false);
    if (!effective && effective.error().code != "fx.not_semantic")
        return std::move(effective).error();  // a broken patch is the cause
    const auto* params = effective ? effective->find("params") : nullptr;
    if (params && params->isObject())
        if (const auto* value = params->find(a.param)) return FxParamResult{*value};
    for (const auto& [key, value] : fx.params)
        if (std::to_string(key) == a.param) return FxParamResult{json::Value(value)};
    return Error("fx.param", "no saved parameter " + a.param, "/param",
                 "use fx.describe {full:true} for parameter names");
}

void addFxParamGet(cmd::Registry& registry) {
    Command<FxParamGetArgs, FxParamResult> c("fx.param.get", Kind::Query);
    c.summary = "Read one saved plugin parameter by semantic key or numeric CLAP id.";
    c.tags = {"fx", "params"};
    c.args = schema::object<FxParamGetArgs>("fx_param_get_args")
                 .field("fx", &FxParamGetArgs::fx, idArg("fx", "Plugin instance"))
                 .field("param", &FxParamGetArgs::param, schema::string().minLength(1))
                 .build();
    c.result = schema::object<FxParamResult>("fx_param_result")
                   .field("value", &FxParamResult::value)
                   .build();
    c.examples = {{"Read gain", j(R"({"fx":"fx_2","param":"gain"})"), j(R"({"value":"<any>"})"),
                   "song_with_fx"}};
    c.run = fxParamGet;
    addChecked(registry, std::move(c));
}

Result<FxMetersResult> fxMeters(const FxMetersArgs& a, Context& ctx) {
    const auto s = app(ctx).view();
    auto id = existing<model::FxInstance>(s, a.fx, "/fx");
    if (!id) return id.error();
    FxMetersResult r;
    r.source = "none";
    r.meters = json::Value::object();
    if (a.from == MetersFrom::Render) {
        if (const json::Value* rendered = app(ctx).renders().meters(*id)) {
            r.source = "render";
            r.meters = *rendered;
        }
        return r;
    }
    host::Instance* live = app(ctx).instanceOf(*id);
    if (!live || live->failed()) return r;
    auto readouts = instanceReadouts(*live);
    if (!readouts) return std::move(readouts).error();
    r.source = "live";
    r.meters = std::move(*readouts);
    return r;
}

void addFxMeters(cmd::Registry& registry) {
    Command<FxMetersArgs, FxMetersResult> c("fx.meters", Kind::Query);
    c.summary = "Read a plugin's meters and readouts, playing now or as a render ended.";
    c.description =
        "The read-only parameters of a plugin: a semantic plugin's by patch key in physical "
        "units (an analyzer's loudness, a reverb's RT60, a gate's suggested threshold), any "
        "other plugin's by name as CLAP values. from live (the default): the playing "
        "instance's, which move while it processes (playback, monitoring); source none "
        "while no instance runs (start the engine). from render: as the last render.mix "
        "ended, which renders through instances of its own; source none until a render.mix "
        "has included this plugin.";
    c.tags = {"fx", "params"};
    c.args = schema::object<FxMetersArgs>("fx_meters_args")
                 .field("fx", &FxMetersArgs::fx, idArg("fx", "Plugin instance"))
                 .field("from", &FxMetersArgs::from,
                        schema::enumeration<MetersFrom>(
                            {{MetersFrom::Live, "live"}, {MetersFrom::Render, "render"}})
                            .doc("live: the playing instance; render: the last render.mix"))
                 .defaultValue(MetersFrom::Live)
                 .build();
    c.result = schema::object<FxMetersResult>("fx_meters")
                   .field("source", &FxMetersResult::source,
                          schema::string().doc("live, render, or none (nothing to read yet)"))
                   .field("meters", &FxMetersResult::meters,
                          schema::any().doc("Read-only values by patch key (physical) or name"))
                   .build();
    c.examples = {{"Read meters", j(R"({"fx":"fx_2"})"),
                   j(R"({"source":"<any>","meters":"<any>"})"), "song_with_fx"}};
    c.run = fxMeters;
    addChecked(registry, std::move(c));
}

}  // namespace

void registerFxValueCommands(cmd::Registry& registry) {
    addFxPatchGet(registry);
    addFxPatchList(registry);
    addFxPatchSet(registry);
    addFxPatchMerge(registry);
    addFxParamGet(registry);
    addFxParamSet(registry);
    addFxMeters(registry);
}
}  // namespace supple::engine
