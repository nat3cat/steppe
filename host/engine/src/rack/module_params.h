// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Knob values as commands give them, checked against a module's type.
#pragma once

#include <optional>
#include <string>

#include "supple/base/result.h"
#include "supple/json/value.h"
#include "supple/rack/module_type.h"

namespace supple::engine {

// `given` merged over `base`, canonical: only values that differ from the
// defaults. A value outside a knob's range is refused, never clamped.
Result<json::Value> mergeParams(const rack::ModuleType& t, const json::Value& base,
                                const json::Value& given, const std::string& path);
// The same for a plugin module, whose one knob of its own is the switch
// per_voice (music-racks.md#play-a-voice-note-by-note). `fx` names its plug-in in the hint.
Result<json::Value> pluginModuleParams(const json::Value& base, const json::Value& given,
                                       const std::string& path, const std::string& fx);
// A factory preset's knobs: its values, the others at their defaults.
Result<json::Value> presetParams(const rack::ModuleType& t, const std::string& name,
                                 const char* path);
// The same of a preset whose values a step recorded. A knob the type no longer has is left out.
json::Value recordedPresetParams(const rack::ModuleType& t, const json::Value& values);

// A modulation cable into a plug-in's parameter moves it by half its range.
inline constexpr double kPluginCableAmount = 0.5;
// The movement of a modulation cable into the knob `key` of `module`, by
// default an octave for a frequency and half the range for anything else
// (rack.md#in-the-project). An error when it is no knob, or one cables cannot move.
Result<double> knobCableAmount(const rack::ModuleType& t, const std::string& module,
                               const std::string& key, std::optional<double> amount);

}  // namespace supple::engine
