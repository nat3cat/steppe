// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Internal: one resolver for a reference to a plug-in parameter
// (session-model "Plug-in parameter references"), shared by envelopes,
// modulation routes, fx.param.set, cables into plugin modules and the plan.
#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "supple/base/result.h"
#include "supple/host/instance.h"
#include "supple/json/value.h"

namespace supple::engine::detail {

struct ParamRef {
    // The parameter in the list; null only for a semantic key whose id the
    // list lacks (the caller decides).
    const host::ParamInfo* info = nullptr;
    // What the model stores, one spelling per parameter: the semantic key
    // describing it (on a semantic plug-in, whatever the caller wrote),
    // otherwise the decimal id.
    std::string canonical;
    // The parameter's id: what identity compares (two spellings of one
    // parameter are one parameter). Absent only for a semantic key without one.
    std::optional<std::uint32_t> id;
    // The schema entry when the caller spelled the semantic key: the values
    // given with this reference are physical. Null for an id or a name,
    // whose values are plain (session-model "Plug-in parameter references").
    const json::Value* semantic = nullptr;
    // The schema entry of the key `canonical` names, however it was spelled
    // (null: no key describes the parameter).
    const json::Value* described = nullptr;
    // Spelled other than as stored: an id or name a key describes (the
    // caller's plain values convert to the key's physical ones).
    bool respelled() const { return described && !semantic; }
    std::string name() const { return info && !info->name.empty() ? info->name : canonical; }
};

// Commands refuse an ambiguous name; a reference already stored (an older
// file's display name) binds the first match, as it always did.
enum class Ambiguity { Refuse, First };

// Resolves `ref` against the instance's parameter `list` and its semantic
// `schema` (null or not an object: none). Accepts a semantic key exactly, a
// decimal id without leading zeros, or a display name ignoring case (a
// single exact-case match wins among several). Errors: `param.unknown`,
// `param.ambiguous` (the hint names the matches with their ids) and
// `param.id` (leading zeros; the hint gives the canonical id). `plugin` is
// the plug-in's display name, for the messages.
Result<ParamRef> resolveParam(std::span<const host::ParamInfo> list, const json::Value* schema,
                              std::string_view ref, std::string_view plugin,
                              Ambiguity ambiguity = Ambiguity::Refuse);

// `e` with its code replaced unless it is `param.unknown`, which callers
// explain with their own hints.
Error recodeParamError(Error e, std::string code);

struct PluginModTarget {
    std::uint32_t param = 0;
    double scale = 0;
    // Reached through its envelope (ADR-0096 step M4): automatable, not
    // modulatable (or a VST3's), so its lane sends the summed value. A
    // VST3's lane runs in the normalized domain: scale is then 1.
    bool envelope = false;
    // The canonical reference (param_ref.h): what the model stores.
    std::string canonical;
};
// Main-thread resolution shared by command validation and plan preparation.
// `allowEnvelope`: a modulation route may take an automatable parameter
// through its envelope; a rack cable into a plugin module may not.
// `ambiguity`: a command refuses an ambiguous name; the plan binds a stored
// one to its first match. `plugin` names the plug-in in messages.
Result<PluginModTarget> resolvePluginMod(std::span<const host::ParamInfo> params,
                                         const json::Value* schema, const std::string& key,
                                         bool vst3 = false, bool allowEnvelope = false,
                                         Ambiguity ambiguity = Ambiguity::Refuse,
                                         std::string_view plugin = "the plug-in");

}  // namespace supple::engine::detail
