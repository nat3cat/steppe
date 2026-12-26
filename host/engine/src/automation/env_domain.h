// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include <memory>
#include <optional>
#include <string>

#include "commands/param_ref.h"
#include "supple/engine/app.h"
#include "supple/params/params.h"
#include "supple/script_code.h"

namespace supple::engine {

// How an envelope's values are read: a mixer unit, a plugin's semantic
// parameter (physical units, text with units accepted), or a plain CLAP value.
struct EnvDomain {
    bool playrate = false;
    std::optional<units::Unit> mixer;
    std::optional<std::pair<double, double>> range;  // of a mixer value that has one
    std::unique_ptr<params::DescribedParam> semantic;
    std::optional<std::pair<double, double>> clapRange;
    std::optional<script::detail::ParamModel> knob;  // a rack module's (physical units)
    // A plug-in parameter (param_ref.h): its canonical reference, id and
    // display name.
    std::string canonical;
    std::optional<std::uint32_t> paramId;
    std::string paramName;
    // Spelled by id or name on a semantic plug-in: values given are plain
    // (`clapRange`), and the key `canonical` stores takes them as physical
    // through this description (env.add converts).
    std::unique_ptr<params::DescribedParam> storedAs;
};

// Fill a new mixer item with what is playing over its first source period.
Status captureMixer(const model::Session& s, model::AutomationItem& item);

Result<EnvDomain> envDomain(EngineApp& app, const model::Session& s, const model::EnvTarget& t,
                            const char* path,
                            detail::Ambiguity ambiguity = detail::Ambiguity::First);

// Refuses a parameter that the plug-in, in the state this instance has, does not let a host
// automate.
Status checkAutomatable(EngineApp& app, const model::Session& s, model::Id fx,
                        const EnvDomain& domain, const std::string& path);

Result<double> envValue(const EnvDomain& d, const json::Value& v, const std::string& path);

}  // namespace supple::engine
