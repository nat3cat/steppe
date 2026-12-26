// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "rack/rack_modules.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

#include "rack/plugin_module.h"
#include "supple/engine/racks.h"
#include "supple/rack/host_modules.h"
#include "supple/rack/stock.h"

namespace supple::engine {

namespace sd = script::detail;

std::shared_ptr<const rack::ModuleType> pluginModuleType() {
    using Signal = sd::PortModel::Signal;
    static const auto t = [] {
        sd::InfoModel info;
        info.name = "Plugin";
        info.id = std::string(model::kPluginModule);
        info.vendor = "Supple Audio";
        info.description =
            "A plug-in in the patch: audio through it, a key (sidechain) for a ducker or a gate, "
            "notes from pitch and gate cables.";
        info.tags = {"io", "plugin"};
        std::vector<sd::PortModel> ports;
        auto port = [&](const char* key, const char* name, Signal signal, bool output,
                        const char* help, double normal = 0) {
            sd::PortModel p;
            p.key = key;
            p.member = key;
            p.name = name;
            p.signal = signal;
            p.output = output;
            p.description = help;
            p.normal = normal;
            ports.push_back(std::move(p));
        };
        port("in_l", "In L", Signal::Audio, false, "The plug-in's left input.");
        port("in_r", "In R", Signal::Audio, false,
             "Its right input; the left one while nothing is connected.");
        port("pitch", "Pitch", Signal::Pitch, false,
             "Each voice's note, in octaves from C4: a gate's rise plays it.");
        port("gate", "Gate", Signal::Gate, false, "A note per voice while high.");
        port("velocity", "Velocity", Signal::Unipolar, false,
             "Each voice's velocity at its gate's rise, 0 to 1.", 0.8);
        // music-racks.md#play-a-voice-note-by-note: each voice's finger pressure, 0 to 1.
        port("pressure", "Pressure", Signal::Unipolar, false,
             "Each voice's pressure while its gate is high, 0 to 1.");
        // From here on in the order of detail::kMoreInput and those after it.
        port("in_more", "In 3+", Signal::Audio, false,
             "The channels a surround plug-in hears past the pair, one voice each from the third "
             "on. Pack joins them.");
        port("key_l", "Key L", Signal::Audio, false,
             "What keys it: the left side of its sidechain input. While nothing is connected to "
             "any key input, it runs as one that nothing keys.");
        port("key_r", "Key R", Signal::Audio, false,
             "The key's right side; the left one while nothing is connected.");
        port("key_more", "Key 3+", Signal::Audio, false,
             "The channels a surround plug-in's key has past the pair, one voice each from the "
             "third on.");
        port("out_l", "Out L", Signal::Audio, true, "The plug-in's left output.");
        port("out_r", "Out R", Signal::Audio, true, "Its right output.");
        port("out_more", "Out 3+", Signal::Audio, true,
             "Its other channels, one voice each: a surround plug-in's from the third on, then its "
             "further outputs. Unpack separates them.");
        // Hidden: cables into the plug-in's parameters ride these (rack.md#plug-ins).
        std::vector<sd::ParamModel> params;
        for (int k = 1; k <= detail::kPluginMods; ++k) {
            sd::ParamModel p;
            p.key = "mod_" + std::to_string(k);
            p.member = p.key;
            p.id = static_cast<std::uint32_t>(k);
            p.name = "Mod " + std::to_string(k);
            p.min = -1;
            p.max = 1;
            p.def = 0;
            p.hidden = true;
            p.automatable = false;
            p.description = "A cable into the plug-in's parameters.";
            params.push_back(std::move(p));
        }
        // Hidden and off by default: a saved patch plays as it did. On, each
        // voice is its own CLAP note (music-racks.md#play-a-voice-note-by-note).
        {
            sd::ParamModel p;
            p.key = p.member = std::string(detail::kPerVoiceKey);
            p.id = static_cast<std::uint32_t>(detail::kPluginMods + 1);
            p.name = "Per voice";
            p.kind = sd::ParamModel::Kind::Toggle;
            p.min = 0;
            p.max = 1;
            p.def = 0;
            p.hidden = true;
            p.automatable = false;
            p.description = "Each voice its own note: pitch glides, pressure and cables per voice.";
            params.push_back(std::move(p));
        }
        return rack::ModuleType::host(std::move(info), std::move(params), std::move(ports));
    }();
    return t;
}

double moduleParamValue(const sd::ParamModel& param, const json::Value* value) {
    using K = sd::ParamModel::Kind;
    if (!value) return param.def;
    if (param.kind == K::Choice) {
        if (value->isString()) {
            const auto k = sd::findChoice(param, value->asString());
            return k ? static_cast<double>(*k) : param.def;
        }
        if (value->isNumber())
            return std::clamp(std::round(value->asDouble()), param.min, param.max);
        return param.def;
    }
    if (param.kind == K::Toggle) {
        if (value->isBool()) return value->asBool() ? 1.0 : 0.0;
        if (value->isNumber()) return value->asDouble() >= 0.5 ? 1.0 : 0.0;
        return param.def;
    }
    if (!value->isNumber() || !std::isfinite(value->asDouble())) return param.def;
    const double v = std::clamp(value->asDouble(), param.min, param.max);
    return param.kind == K::Integer ? std::round(v) : v;
}

std::optional<double> moduleKnobValue(const rack::Catalog& catalog, const model::RackModule& module,
                                      std::string_view key) {
    const auto* entry = catalog.find(module.type);
    const int index = entry ? entry->type->param(key) : -1;
    if (index < 0) return std::nullopt;
    return moduleParamValue(entry->type->params()[static_cast<std::size_t>(index)],
                            module.params.isObject() ? module.params.find(key) : nullptr);
}

json::Value moduleParamJson(const sd::ParamModel& param, double physical) {
    using K = sd::ParamModel::Kind;
    if (param.kind == K::Choice) {
        const auto k = static_cast<std::size_t>(
            std::clamp(std::lround(physical), 0L, static_cast<long>(param.choices.size()) - 1));
        return json::Value(sd::choiceKey(param, k));
    }
    if (param.kind == K::Toggle) return json::Value(physical >= 0.5);
    if (param.kind == K::Integer)
        return json::Value(static_cast<std::int64_t>(std::lround(physical)));
    return json::Value(physical);
}

}  // namespace supple::engine

namespace supple::engine::detail {

std::shared_ptr<const rack::Catalog> builtinModuleCatalog() {
    static const std::shared_ptr<const rack::Catalog> catalog = [] {
        auto c = std::make_shared<rack::Catalog>();
        for (auto type : {rack::host::outType(), rack::host::inType(), rack::host::notesType(),
                          rack::host::transportType(), rack::host::notesOutType(),
                          rack::host::modOutType(), pluginModuleType()})
            c->add(std::move(type));
        for (const rack::StockModule* m : rack::stockModules())
            c->add(
                rack::ModuleType::fromCode(m->code, rack::Origin::Stock, std::string(m->source)));
        return std::shared_ptr<const rack::Catalog>(std::move(c));
    }();
    return catalog;
}

}  // namespace supple::engine::detail
