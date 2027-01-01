// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Modular racks for the app (ADR-0062, rack.md): what a rack window needs
// beyond EngineApp::modules() (the catalog) and EngineApp::moduleInstance()
// (a running module, for its telemetry).
#pragma once

#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "supple/json/value.h"
#include "supple/model/objects.h"
#include "supple/rack/module_type.h"

namespace supple::engine {

// A module knob's value from its JSON in the session (a number, a choice's
// key, a bool; rack.md#in-the-project), in the physical units Instance::setParam
// takes; its default when absent or not one of its values.
double moduleParamValue(const script::detail::ParamModel& param, const json::Value* value);
// `key`'s value on `module`; nothing where the type or the knob is not known.
std::optional<double> moduleKnobValue(const rack::Catalog& catalog, const model::RackModule& module,
                                      std::string_view key);
// The JSON a physical value is written as (module.set takes it).
json::Value moduleParamJson(const script::detail::ParamModel& param, double physical);
// The plugin module's type (com.suppleaudio.rack.plugin): the plug-in's pair,
// key and further channels, and the notes of an instrument (rack.md#plug-ins).
// Its knobs are its plug-in's.
std::shared_ptr<const rack::ModuleType> pluginModuleType();
// Every built-in module type (host and stock) as a Markdown reference: ports,
// knobs with their ranges, units and defaults, factory presets. The engine
// CLI prints it (`modules --markdown`) into skill/generated/rack-modules.md.
std::string moduleReference();

}  // namespace supple::engine
