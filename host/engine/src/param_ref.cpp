// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "param_ref.h"

#include <algorithm>
#include <charconv>
#include <optional>
#include <vector>

#include "supple/base/ascii.h"

namespace supple::engine::detail {
namespace {

bool digits(std::string_view s) {
    return !s.empty() && s.find_first_not_of("0123456789") == std::string_view::npos;
}

const json::Value* paramsOf(const json::Value* schema) {
    if (!schema || !schema->isObject()) return nullptr;
    const json::Value* ps = schema->find("params");
    return ps && ps->isObject() ? ps : nullptr;
}

std::optional<std::uint32_t> idOf(const json::Value& entry) {
    if (!entry.isObject()) return std::nullopt;
    const json::Value* v = entry.find("id");
    if (!v || !v->isNumber()) return std::nullopt;
    return static_cast<std::uint32_t>(v->asInt());
}

// A parameter named by id or name: stored as the semantic key describing it
// when one does (one spelling per parameter, so identity is equality of
// stored references), otherwise as its decimal id. `semantic` stays null:
// the values given with this spelling are plain.
ParamRef canonicalOf(const host::ParamInfo& info, const json::Value* params) {
    ParamRef r;
    r.info = &info;
    r.id = info.id;
    r.canonical = std::to_string(info.id);
    if (params)
        for (const auto& entry : params->asObject())
            if (idOf(entry.value) == info.id) {
                r.canonical = entry.key;
                r.described = &entry.value;
                break;
            }
    return r;
}

std::string quoted(std::string_view s) { return "\"" + std::string(s) + "\""; }

}  // namespace

Result<ParamRef> resolveParam(std::span<const host::ParamInfo> list, const json::Value* schema,
                              std::string_view ref, std::string_view plugin, Ambiguity ambiguity) {
    const json::Value* params = paramsOf(schema);
    // A semantic key, exactly (one may be all digits; it wins over an id).
    // Only one with an id: one without could not be found from the id or a
    // name, so it would be a second spelling (review round 79 J2; the host
    // refuses such a schema at load, Instance::semanticSchema).
    if (params)
        if (const json::Value* entry = params->find(ref);
            entry && entry->isObject() && idOf(*entry)) {
            ParamRef r;
            r.canonical = std::string(ref);
            r.semantic = r.described = entry;
            r.id = idOf(*entry);
            if (r.id)
                for (const host::ParamInfo& info : list)
                    if (info.id == *r.id) r.info = &info;
            return r;
        }
    if (digits(ref)) {
        if (ref.size() > 1 && ref.front() == '0') {
            const auto first = ref.find_first_not_of('0');
            const std::string canonical =
                first == std::string_view::npos ? "0" : std::string(ref.substr(first));
            return Error("param.id", "parameter ids have no leading zeros: " + quoted(ref), "",
                         "use the canonical parameter id " + canonical);
        }
        std::uint32_t number = 0;
        const auto [end, ec] = std::from_chars(ref.data(), ref.data() + ref.size(), number);
        if (ec == std::errc{} && end == ref.data() + ref.size())
            for (const host::ParamInfo& info : list)
                if (info.id == number) return canonicalOf(info, params);
        return Error("param.unknown", std::string(plugin) + " has no parameter " + quoted(ref), "",
                     "fx.describe lists its parameter keys, ids and names");
    }
    std::vector<const host::ParamInfo*> matches, exact;
    for (const host::ParamInfo& info : list)
        if (ascii::equalsIgnoreCase(info.name, ref)) {
            matches.push_back(&info);
            if (info.name == ref) exact.push_back(&info);
        }
    if (matches.empty())
        return Error("param.unknown", std::string(plugin) + " has no parameter " + quoted(ref), "",
                     "fx.describe lists its parameter keys, ids and names");
    if (matches.size() == 1) return canonicalOf(*matches.front(), params);
    if (exact.size() == 1) return canonicalOf(*exact.front(), params);
    if (ambiguity == Ambiguity::First)
        return canonicalOf(exact.empty() ? *matches.front() : *exact.front(), params);
    constexpr std::size_t kNamed = 8;
    std::string named;
    for (std::size_t i = 0; i < matches.size() && i < kNamed; ++i)
        named += (i ? ", " : "") + std::to_string(matches[i]->id) + " (" + matches[i]->name + ")";
    if (matches.size() > kNamed)
        named += " and " + std::to_string(matches.size() - kNamed) + " more";
    return Error("param.ambiguous",
                 quoted(ref) + " names " + std::to_string(matches.size()) + " parameters of " +
                     std::string(plugin),
                 "", "name one by its id: " + named);
}

Error recodeParamError(Error e, std::string code) {
    if (e.code != "param.unknown") e.code = std::move(code);
    return e;
}

// The CLAP parameter a cable into the plug-in's `key` moves: a semantic key
// (by `schema`, its semantic description), a parameter's id or its name. It
// must be modulatable; a VST3 plug-in takes no modulation.
Result<PluginModTarget> resolvePluginMod(std::span<const host::ParamInfo> list,
                                         const json::Value* schema, const std::string& key,
                                         bool vst3, bool allowEnvelope, Ambiguity ambiguity,
                                         std::string_view plugin) {
    if (vst3 && !allowEnvelope)
        return Error("rack.modulation", "VST3 plug-ins take no modulation", "",
                     "use a CLAP plug-in, or automate the parameter (env.add {fx})");
    // One resolver for every reference (session-model "Plug-in parameter
    // references"): a semantic key, a canonical decimal id, or a name.
    auto ref = resolveParam(list, schema, key, plugin, ambiguity);
    if (!ref && ref.error().code != "param.unknown")
        return recodeParamError(std::move(ref).error(), "rack.port");
    const host::ParamInfo* found = ref ? ref->info : nullptr;
    // What a route takes, as fx.describe marks it: directly (PARAM_MOD), or
    // through an active envelope when `allowEnvelope` (ADR-0096 step M4):
    // automatable and continuous; a VST3's never directly.
    const auto writable = [](const host::ParamInfo& info) {
        return (info.flags & (CLAP_PARAM_IS_READONLY | CLAP_PARAM_IS_BYPASS)) == 0;
    };
    const auto stepped = [](const host::ParamInfo& info) {
        return (info.flags & (CLAP_PARAM_IS_STEPPED | CLAP_PARAM_IS_ENUM)) != 0;
    };
    const auto direct = [&](const host::ParamInfo& info) {
        return !vst3 && (info.flags & CLAP_PARAM_IS_MODULATABLE) != 0 && writable(info);
    };
    const auto byEnvelope = [&](const host::ParamInfo& info) {
        return allowEnvelope && !direct(info) && writable(info) &&
               (info.flags & CLAP_PARAM_IS_AUTOMATABLE) != 0 && !stepped(info);
    };
    if (!found) {
        // Only the parameters a route can take: naming another would lead to
        // the next refusal. Those an envelope reaches are named as such.
        std::string routed, enveloped;
        std::size_t routedCount = 0, envelopedCount = 0;
        const auto add = [](std::string& to, const std::string& text) {
            to += (to.empty() ? "" : ", ") + text;
        };
        const auto sort = [&](std::uint32_t param, const std::string& text) {
            for (const host::ParamInfo& info : list)
                if (info.id == param) {
                    if (direct(info)) add(routed, text);
                    if (byEnvelope(info)) add(enveloped, text);
                }
        };
        if (schema && schema->isObject())
            if (const auto* ps = schema->find("params"); ps && ps->isObject())
                for (const auto& entry : ps->asObject())
                    if (entry.value.isObject())
                        if (const auto* v = entry.value.find("id"); v && v->isNumber())
                            sort(static_cast<std::uint32_t>(v->asInt()), entry.key);
        for (const auto& info : list) {
            sort(info.id, std::to_string(info.id));
            routedCount += direct(info) ? 1 : 0;
            envelopedCount += byEnvelope(info) ? 1 : 0;
        }
        const std::string message =
            (plugin.empty() ? std::string("the plug-in") : std::string(plugin)) +
            " has no parameter \"" + key + "\"";
        if (routedCount == 0 && envelopedCount == 0)
            return Error("rack.port", message, "",
                         allowEnvelope
                             ? "no parameter of this plug-in can take a route; automate it with "
                               "envelope points instead (env.add {fx, param, points})"
                             : "no parameter of this plug-in is modulatable; automate it instead "
                               "(env.add {fx})");
        // Past a few parameters a list is a wall an agent reads past (a drum
        // machine has a hundred): count them, and leave the names to
        // fx.describe, which marks each.
        constexpr std::size_t kNamed = 8;
        std::string hint;
        if (routedCount > kNamed)
            hint = std::to_string(routedCount) + " parameters are modulatable; ";
        else if (routedCount > 0)
            hint = "modulatable parameter keys and numeric ids: " + routed + "; ";
        if (envelopedCount > kNamed)
            hint += std::to_string(envelopedCount) +
                    " parameters take a route through an active envelope (modulate adds one); ";
        else if (envelopedCount > 0)
            hint += "through an active envelope (modulate adds one): " + enveloped + "; ";
        hint += "fx.describe marks them (" +
                std::string(routedCount == 0      ? "modulatable_by_envelope"
                            : envelopedCount == 0 ? "modulatable"
                                                  : "modulatable, modulatable_by_envelope") +
                ") and lists their ranges";
        return Error("rack.port", message, "", hint);
    }
    if (vst3 || !(found->flags & CLAP_PARAM_IS_MODULATABLE)) {
        // Read-only and bypass parameters are the caller's to refuse.
        if (allowEnvelope && (found->flags & CLAP_PARAM_IS_AUTOMATABLE) && !stepped(*found))
            return PluginModTarget{found->id, vst3 ? 1.0 : found->max - found->min, true,
                                   ref->canonical};
        // A stepped or choice parameter is left out: a sum would move it
        // between steps at every grid point (a latency choice restarts).
        if (allowEnvelope && (found->flags & CLAP_PARAM_IS_AUTOMATABLE) && stepped(*found))
            return Error("rack.modulation",
                         found->name + " is stepped (or a list), so a route cannot move it", "",
                         "automate it with envelope points instead (env.add {fx, param, "
                         "points}); routes take continuous parameters, which fx.describe marks "
                         "modulatable or modulatable_by_envelope");
        // Not automatable: no envelope reaches it either (review round 72 D4).
        if (allowEnvelope)
            return Error("rack.modulation",
                         found->name +
                             " is not automatable, so neither a route nor an envelope "
                             "can move it",
                         "", "set its value with fx.param.set {fx, values}");
        return Error("rack.modulation", found->name + " is not modulatable", "",
                     (found->flags & CLAP_PARAM_IS_AUTOMATABLE)
                         ? "automate it instead (env.add {fx, param, points})"
                         : "set its value with fx.param.set {fx, values}");
    }
    return PluginModTarget{found->id, found->max - found->min, false, ref->canonical};
}

}  // namespace supple::engine::detail
