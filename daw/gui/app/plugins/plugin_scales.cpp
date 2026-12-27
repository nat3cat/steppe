// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "plugins/plugin_scales.h"

#include "supple/host/catalogue.h"
#include "supple/rack/module_type.h"

namespace supple::gui {

namespace {

namespace sd = script::detail;

std::shared_ptr<const params::DescribedParam> describe(const sd::ParamModel& p) {
    using K = sd::ParamModel::Kind;
    auto d = json::Value::object(
        {{"id", static_cast<std::int64_t>(p.id)}, {"name", p.name}, {"group", p.group}});
    d["type"] = p.kind == K::Integer  ? "int"
                : p.kind == K::Toggle ? "bool"
                : p.kind == K::Choice ? "enum"
                                      : "float";
    if (const auto unit = p.unitName(); !unit.empty() && p.kind == K::Continuous)
        d["unit"] = std::string(unit);
    if (p.kind == K::Choice) {
        json::Value keys = json::Value::array();
        for (std::size_t k = 0; k < p.choices.size(); ++k) keys.push_back(sd::choiceKey(p, k));
        d["choices"] = std::move(keys);
    }
    d["min"] = p.min;
    d["max"] = p.max;
    d["default"] = p.def;
    if (p.kind == K::Continuous && p.curve == sd::ParamModel::Curve::Log)
        d["curve"] = "log";
    else if (p.kind == K::Continuous && p.curve == sd::ParamModel::Curve::Pow)
        d["curve"] = "pow:" + std::to_string(p.curveK);
    auto spec = params::fromDescription(p.key, d);
    if (!spec) return nullptr;
    return std::shared_ptr<const params::DescribedParam>(std::move(*spec));
}

}  // namespace

bool PluginScales::silent(model::Id fx, const model::PluginRef& plugin, const Moment& now) {
    const engine::EngineApp& app = commands_.app();
    if (!frozen_ || frozenAt_ != now) {
        frozen_.emplace(app.head());
        frozenAt_ = now;
    }
    return frozen_->owner(fx) || app.plugins().modeOf(plugin) == engine::LoadMode::Disable;
}

PluginScales::Described PluginScales::ask(const model::EnvTarget& target,
                                          const model::PluginRef& plugin, const Moment& now) {
    Described out{plugin, nullptr, {}};
    if (silent(target.object, plugin, now)) {
        out.silent = now;
        return out;
    }
    auto args = json::Value::object({{"fx", target.object.str()}, {"full", true}});
    const auto described = commands_.tryRun("fx.describe", std::move(args));
    // A semantic plug-in describes its parameters by key; another (a
    // VST3, an unmarked CLAP) as a list whose ids are the envelope's
    // param ("1").
    const json::Value* entry = nullptr;
    if (described)
        if (const json::Value* ps = described->find("params")) {
            if (ps->isObject()) entry = ps->find(target.param);
            if (ps->isArray())
                for (const json::Value& p : ps->asArray())
                    if (const json::Value* id = p.find("id");
                        id && id->isNumber() &&
                        std::to_string(static_cast<std::int64_t>(id->asDouble())) == target.param)
                        entry = &p;
        }
    if (entry)
        if (auto spec = params::fromDescription(target.param, *entry); spec)
            out.param = std::shared_ptr<const params::DescribedParam>(std::move(*spec));
    if (!out.param && !host::findPlugin(commands_.app().plugins().known(), plugin.id))
        out.silent = now;
    return out;
}

std::optional<views::EnvScale> PluginScales::operator()(const model::Envelope& env) {
    engine::EngineApp& app = commands_.app();
    if (env.target.object.kind == model::Kind::Module) {
        const model::RackModule* m = app.head().modules.find(env.target.object);
        const rack::Catalog::Entry* t = m && app.modules() ? app.modules()->find(m->type) : nullptr;
        if (!t) return std::nullopt;
        const int index = t->type->param(env.target.param);
        if (index < 0) return std::nullopt;
        const auto key = std::make_pair(env.target.object, env.target.param);
        auto it = moduleCache_.find(key);
        if (it == moduleCache_.end() || it->second.first != t->generation)
            it = moduleCache_
                     .insert_or_assign(
                         key, std::make_pair(
                                  t->generation,
                                  describe(t->type->params()[static_cast<std::size_t>(index)])))
                     .first;
        if (!it->second.second) return std::nullopt;
        views::EnvScale scale;
        scale.kind = views::EnvScale::Kind::Plugin;
        scale.param = it->second.second;
        scale.normalizedInterpolation = false;  // module envelopes move in the knob's unit
        return scale;
    }
    if (env.target.object.kind != model::Kind::Fx) return std::nullopt;
    if (model::hostControl(env.target)) return views::envScale(env);
    const auto key = std::make_pair(env.target.object, env.target.param);
    const model::FxInstance* fx = app.head().fx.find(env.target.object);
    static const model::PluginRef missing;
    const auto& plugin = fx ? fx->plugin : missing;
    const Moment now{app.projectGeneration(), app.head().version, app.plugins().overridesVersion()};
    auto it = cache_.find(key);
    if (it == cache_.end() || it->second.plugin != plugin ||
        (it->second.silent && *it->second.silent != now))
        it = cache_.insert_or_assign(key, ask(env.target, plugin, now)).first;
    if (!it->second.param) return std::nullopt;
    views::EnvScale scale;
    scale.kind = views::EnvScale::Kind::Plugin;
    scale.param = it->second.param;
    if (auto* instance = app.instanceOf(env.target.object))
        scale.normalizedInterpolation = instance->info().semantic || instance->paramsNormalized();
    return scale;
}

}  // namespace supple::gui
