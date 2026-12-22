// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Inspect a plug-in on the model thread before it is part of a song.
#include "plugin_inspect.h"

#include <supple/clap/semantic_params.h>
#include <supple/engine/music.h>
#include <algorithm>

#include "command_helpers.h"
#include "music_material.h"

namespace supple::engine {
namespace {
bool contains(std::string_view text, std::string_view filter) {
    auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : int(c); };
    return filter.empty() ||
           std::search(text.begin(), text.end(), filter.begin(), filter.end(),
                       [&](char a, char b) { return lower(a) == lower(b); }) != text.end();
}
}  // namespace

ParameterListing semanticParams(const json::Value& params, bool vst3, std::string_view filter,
                                std::size_t limit) {
    if (!params.isObject()) return {params};
    ParameterListing out{json::Value::object()};
    for (const auto& entry : params.asObject()) {
        auto matches = [&](const char* field) {
            const auto* text = entry.value.isObject() ? entry.value.find(field) : nullptr;
            return text && text->isString() && contains(text->asString(), filter);
        };
        if (!contains(entry.key, filter) && !matches("name") && !matches("group")) continue;
        if (static_cast<std::size_t>(out.total++) < limit) out.params[entry.key] = entry.value;
    }
    // Match the parameters accepted by the modulation commands (ADR-0096).
    if (!vst3)
        for (auto& entry : out.params.asObject()) {
            const json::Value* flags = entry.value.isObject() ? entry.value.find("flags") : nullptr;
            if (!flags || !flags->isArray()) continue;
            bool modulatable = false, automatable = false, excluded = false;
            for (const auto& f : flags->asArray()) {
                if (!f.isString()) continue;
                modulatable |= f.asString() == "modulatable";
                automatable |= f.asString() == "automatable";
                excluded |= f.asString() == "readonly" || f.asString() == "bypass";
            }
            const json::Value* type = entry.value.find("type");
            const bool continuous = type && type->isString() && type->asString() == "float";
            if (modulatable && !excluded) entry.value["modulatable"] = true;
            // Through its envelope (ADR-0096 step M4).
            if (!modulatable && automatable && continuous && !excluded)
                entry.value["modulatable_by_envelope"] = true;
        }

    return out;
}

ParameterListing plainParams(const model::FxInstance& fx, std::span<const host::ParamInfo> params,
                             std::string_view filter) {
    const bool vst3 = fx.plugin.format == "vst3";
    ParameterListing out{json::Value::array()};
    for (const host::ParamInfo& p : params) {
        if (p.flags & CLAP_PARAM_IS_HIDDEN) continue;
        if (!contains(p.name, filter)) continue;
        if (static_cast<std::size_t>(out.total++) >= kMaxListedParams) continue;
        auto e = json::Value::object({{"id", static_cast<double>(p.id)},
                                      {"name", p.name},
                                      {"min", p.min},
                                      {"max", p.max},
                                      {"default", p.def}});
        if (auto saved = fx.params.find(p.id); saved != fx.params.end()) e["value"] = saved->second;
        if (p.flags & (CLAP_PARAM_IS_STEPPED | CLAP_PARAM_IS_ENUM)) e["stepped"] = true;
        if (p.flags & CLAP_PARAM_IS_READONLY) e["read_only"] = true;
        const bool writable = !(p.flags & (CLAP_PARAM_IS_READONLY | CLAP_PARAM_IS_BYPASS));
        if (!vst3 && (p.flags & CLAP_PARAM_IS_MODULATABLE) && writable) e["modulatable"] = true;
        // Through its envelope (ADR-0096 step M4): automatable and
        // continuous, not modulatable (any VST3 parameter).
        else if (writable && (p.flags & CLAP_PARAM_IS_AUTOMATABLE) &&
                 !(p.flags & (CLAP_PARAM_IS_STEPPED | CLAP_PARAM_IS_ENUM)))
            e["modulatable_by_envelope"] = true;
        out.params.push_back(std::move(e));
    }

    return out;
}

Error patchError(Error error, std::string_view path) {
    const auto misplaced = [](const Error& e) {
        return (e.code == "patch.unknown_member" || e.code == "schema.unknown_member") &&
               e.path.starts_with('/') && e.path.find('/', 1) == std::string::npos;
    };
    if (path == "/patch" &&
        (misplaced(error) || std::any_of(error.details.begin(), error.details.end(), misplaced)))
        error.hint = error.hint.empty()
                         ? "Put knob values under patch.params."
                         : "Put knob values under patch.params (" + error.hint + ").";
    else if (error.hint.empty())
        error.hint = "Use plugin.describe without a patch to check the available settings.";
    auto prefix = [&](Error& e) {
        if (path == "/values" && e.path.starts_with("/params"))
            e.path = "/values" + e.path.substr(7);
        else
            e.path = std::string(path) + e.path;
    };
    prefix(error);
    for (auto& detail : error.details) prefix(detail);
    return error;
}

Result<json::Value> checkedPatch(host::Instance& in, const model::FxInstance& fx,
                                 const json::Value& patch, bool replace) {
    if (!in.info().semantic)
        return Error("fx.not_semantic", fx.plugin.id + " has no semantic patch", {},
                     "use fx.param.set with CLAP ids or names");
    // An explicit replacement recording must work even if the original
    // WAV has gone missing. Keep the rest of the saved values on merge.
    const auto* sample = music_code::materialLocation(patch);
    if (fx.patch && isMusicInstrument(fx.plugin) && (replace || sample)) {
        if (!replace) {
            auto base = *fx.patch;
            base["properties"]["material"] = *sample;
            SUPPLE_TRY(music_code::applyPlayerPatch(in, fx, base, CLAP_SUPPLE_SET_REPLACE));
        }
    } else if (fx.patch) {
        SUPPLE_TRY(music_code::applyPlayerPatch(in, fx, *fx.patch, CLAP_SUPPLE_SET_REPLACE));
    } else {
        auto schema = in.semanticSchema();
        if (!schema) return std::move(schema).error();
        json::Value defaults = json::Value::object();
        defaults["schema"] =
            schema->find("patch_type") ? *schema->find("patch_type") : json::Value("");
        SUPPLE_TRY(in.setPatch(json::writeCompact(defaults), CLAP_SUPPLE_SET_REPLACE));
    }
    SUPPLE_TRY(music_code::applyPlayerPatch(
        in, fx, patch, replace ? CLAP_SUPPLE_SET_REPLACE : CLAP_SUPPLE_SET_MERGE));
    return music_code::playerPatch(in, fx, &patch);
}

namespace {
struct InspectArgs {
    std::string plugin;
    std::optional<std::string> filter;
    std::optional<json::Value> patch;
};
struct Inspection {
    std::string plugin, name, format;
    bool semantic = false, instrument = false, acceptsNotes = false, outputsNotes = false;
    std::int64_t sidechainChannels = 0, paramsTotal = 0;
    json::Value params;
    std::optional<json::Value> patch;
    std::optional<bool> requiresMaterial;
    std::optional<std::string> materialHint;
};

Result<Inspection> inspectPlugin(const InspectArgs& a, Context& ctx) {
    auto& studio = app(ctx);
    auto info = studio.plugins().find(a.plugin);
    if (!info) return std::move(info).error().at("/plugin");
    auto made = studio.plugins().make(*info);
    if (!made) return std::move(made).error().at("/plugin");
    auto& probe = **made;
    model::FxInstance fx;
    fx.plugin = {info->format, info->id, info->name, info->vendor, info->version};
    Inspection out;
    out.plugin = info->id;
    out.name = info->name;
    out.format = info->format;
    out.instrument = info->instrument;
    out.semantic = probe.info().semantic;
    if (out.semantic || a.patch) {
        const auto empty = json::Value::object();
        auto patch = checkedPatch(probe, fx, a.patch ? *a.patch : empty, false);
        if (!patch) return patchError(std::move(patch).error());
        out.patch = std::move(*patch);
        if (isMusicInstrument(fx.plugin)) {
            if (const auto* recording = music_code::materialLocation(*out.patch)) {
                out.requiresMaterial = true;
                if (recording->isString() && recording->asString().empty())
                    out.materialHint =
                        "This sampler has no recording. Set patch.properties.material "
                        "to the sample_input returned by music.instrument.";
            }
        }
    }
    out.acceptsNotes = probe.acceptsNotes();
    out.outputsNotes = probe.outputsNotes();
    out.sidechainChannels = probe.sidechainChannels();
    const auto filter = a.filter.value_or("");
    ParameterListing list;
    if (out.semantic) {
        auto schema = probe.semanticSchema();
        if (!schema) return std::move(schema).error().at("/plugin");
        if (const auto* params = schema->find("params"))
            list = semanticParams(*params, info->format == "vst3", filter, kMaxListedParams);
        else
            list.params = json::Value::object();
    } else
        list = plainParams(fx, probe.params(), filter);
    out.paramsTotal = list.total;
    out.params = std::move(list.params);
    return out;
}
}  // namespace

void registerPluginDescribe(cmd::Registry& registry) {
    Command<InspectArgs, Inspection> c("plugin.describe", Kind::Query);
    c.summary = "Inspect controls and try an fx.add patch before adding a plug-in.";
    c.description =
        "Load a temporary instance with factory settings and this run's load override. "
        "Unless bridged, the plug-in runs in this process and a crash can close the app. "
        "The song, history and other instances stay untouched. For semantic plug-ins, pass the "
        "returned patch to fx.add or start with just the params you want to change. "
        "For plain plug-ins, set parameters with fx.param.set after adding.";
    c.tags = {"plugin", "fx"};
    c.args =
        schema::object<InspectArgs>("plugin_describe_args")
            .field("plugin", &InspectArgs::plugin,
                   schema::string().minLength(1).doc("ID or name from plugin.list."))
            .field("filter", &InspectArgs::filter,
                   schema::string().doc(
                       "Match part of a parameter name, key or group, ignoring case."))
            .field(
                "patch", &InspectArgs::patch,
                schema::any().doc("Try a partial semantic patch, e.g. {\"params\":{\"gain\":-6}}."))
            .build();
    c.result =
        schema::object<Inspection>("plugin_description")
            .field("plugin", &Inspection::plugin)
            .field("name", &Inspection::name)
            .field("format", &Inspection::format)
            .field("semantic", &Inspection::semantic)
            .field("instrument", &Inspection::instrument)
            .field("accepts_notes", &Inspection::acceptsNotes)
            .field("outputs_notes", &Inspection::outputsNotes)
            .field("sidechain_channels", &Inspection::sidechainChannels)
            .field("requires_material", &Inspection::requiresMaterial,
                   schema::boolean().doc("True for a sampler made with music.instrument."))
            .field("material_hint", &Inspection::materialHint,
                   schema::string().doc("How to supply a recording when the sampler has none."))
            .field("params_total", &Inspection::paramsTotal,
                   schema::integer().doc("Matching parameters before the limit of " +
                                         std::to_string(kMaxListedParams) + "."))
            .field("params", &Inspection::params,
                   schema::any().doc("As in fx.describe with full:true. Semantic parameters by "
                                     "key, plain parameters as a list."))
            .field(
                "patch", &Inspection::patch,
                schema::any().doc(
                    "Complete semantic patch, including defaults. The filter only affects params."))
            .build();
    c.examples = {
        {"Try a quieter gain", j(R"({"plugin":"Test Gain","patch":{"params":{"gain":-6}}})"),
         j(R"({"plugin":"com.suppleaudio.test.gain","name":"Test Gain","format":"clap","semantic":true,"instrument":false,"accepts_notes":"<any>","outputs_notes":"<any>","sidechain_channels":"<any>","params_total":"<any>","params":"<any>","patch":"<any>"})"),
         "empty"}};
    c.errors = {{"plugin.unknown", "unknown plug-in", "get names and IDs from plugin.list"},
                {"fx.not_semantic", "no semantic patch",
                 "inspect without patch and use fx.param.set once added"}};
    c.run = inspectPlugin;
    addChecked(registry, std::move(c));
}
}  // namespace supple::engine
