// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Loading a rack preset: everything is checked before the session changes.
#include <algorithm>
#include <map>

#include "automation/modulation_target.h"
#include "plugins/fx_presets.h"
#include "rack/module_catalog.h"
#include "rack/module_library.h"
#include "rack/module_params.h"
#include "rack/plugin_cables.h"
#include "rack/rack_preset.h"
#include "supple/engine/app.h"
#include "supple/engine/racks.h"
#include "supple/json/pointer.h"
#include "supple/model/schemas.h"

namespace supple::engine {
namespace {

using model::Id;

double clampPlace(double v) {
    return std::clamp(v, -model::kMaxRackCoordinate, model::kMaxRackCoordinate);
}

class Loader {
  public:
    Loader(EngineApp& app, const RackPresetLoad& load, RackPreset* record)
        : app_(app), load_(load), preset_(load.preset), record_(record), s_(app.view()) {}

    Result<json::Value> run() {
        SUPPLE_TRY(checkSources());
        SUPPLE_TRY(installSources());
        for (const auto& m : s_.modules)
            if (m.value->rack == load_.rack) {
                ++held_;
                if (m.value->type == model::kOutModule) ownOuts_.push_back(m.id);
                if (m.value->type == model::kInModule) ownIns_.push_back(m.id);
            }
        SUPPLE_TRY(planModules());
        SUPPLE_TRY(checkLimits());
        placeModules();
        SUPPLE_TRY(planCables());
        if (record_) record();
        return apply();
    }

  private:
    // A cable of the preset, and which parameter of its plug-in it reaches.
    struct PlannedCable : RackPreset::Cable {
        FxQueries::ModTarget target;
    };
    // A module of the preset: one of the rack's own (joined), or a new one.
    struct Slot {
        std::shared_ptr<const rack::ModuleType> type;
        std::optional<Id> own;
        model::RackModule module;
        std::optional<detail::PreparedFx> plugin;
    };

    void warn(const char* code, const std::string& message, const std::string& at) {
        warnings_.push_back(
            json::Value::object({{"code", code}, {"message", message}, {"path", at}}));
    }

    // Every source is checked before any is installed, copies of installed
    // types too: each must declare its key.
    Status checkSources() const {
        for (const auto& [id, source] : preset_.sources) {
            const std::string at = json::pointerJoin("/sources", id);
            const auto compiled = detail::compileModule(source.source, rack::Origin::Library);
            if (!compiled.type) {
                const auto error =
                    std::find_if(compiled.diagnostics.begin(), compiled.diagnostics.end(),
                                 [](const auto& d) { return d.severity == "error"; });
                return Error("rack.preset_module",
                             "the preset's " + id + " does not compile here" +
                                 (error == compiled.diagnostics.end() ? "" : ": " + error->message),
                             at,
                             "fix the embedded source; module.check {source: ...} "
                             "shows its diagnostics");
            }
            if (compiled.type->id() != id)
                return Error("rack.preset_module",
                             "the source for " + id + " declares " + compiled.type->id(), at,
                             "set ModuleInfo.id to " + id +
                                 ", or correct the preset's sources key and module types");
        }
        return {};
    }

    // The user's modules the preset brings, where the library lacks them.
    Status installSources() {
        for (const auto& [id, source] : preset_.sources) {
            const std::string at = json::pointerJoin("/sources", id);
            if (const auto* entry = moduleCatalog(app_).find(id)) {
                if (entry->type->source() != source.source)
                    warn("rack.preset_module",
                         "the installed " + id +
                             " differs from the preset's copy; the installed one plays",
                         at);
                continue;
            }
            // A replayed step changes the project only (ADR-0008).
            if (app_.history().replaying())
                return Error("rack.preset_module",
                             "a replayed step does not install " + id + " into the module library",
                             at, "install it (module.write) and merge again");
            auto name = detail::availableModuleName(app_.moduleDir(), source.name);
            if (!name) return std::move(name).error();
            SUPPLE_TRY(saveLibraryModule(app_, *name, source.source, at.c_str()));
            installed_.push_back(*name);
        }
        return {};
    }

    Status planModules() {
        slots_.resize(preset_.modules.size());
        for (std::size_t k = 0; k < slots_.size(); ++k) {
            const RackPreset::Module& in = preset_.modules[k];
            Slot& slot = slots_[k];
            const std::string at = "/modules/" + std::to_string(k);
            const auto* entry = moduleCatalog(app_).find(in.type);
            if (!entry)
                return Error("rack.unknown_type",
                             "the preset needs module type " + in.type +
                                 (in.version.empty() ? "" : " " + in.version) +
                                 ", which is not installed",
                             at + "/type",
                             "write it into the module library (module.write), or load "
                             "another preset; module.list shows what is installed");
            slot.type = entry->type;
            for (auto [type, own, used] : {std::tuple{model::kOutModule, &ownOuts_, &outs_},
                                           std::tuple{model::kInModule, &ownIns_, &ins_}})
                if (in.type == type) {
                    if (load_.join && *used < own->size()) slot.own = (*own)[*used];
                    ++*used;
                }
            if (slot.own) continue;
            ++added_;
            model::RackModule& m = slot.module;
            m.rack = load_.rack;
            m.type = in.type;
            m.version = entry->type->info().version;
            m.label = in.label;
            m.bypass = in.bypass;
            m.device = in.device;
            if (in.fx) {
                const auto prepare =
                    load_.recorded ? detail::recordedEffects : detail::prepareEffects;
                auto ready = prepare(app_, {*in.fx}, at + "/fx");
                if (!ready) return std::move(ready).error();
                slot.plugin = std::move(ready->front());
                m.version = "1.0.0";
            }
            if (in.params) m.params = knobs(slot, *in.params, k, at + "/params");
        }
        return {};
    }

    // Knob by knob: one the type no longer has is left at its default.
    json::Value knobs(const Slot& slot, const json::Value& params, std::size_t k,
                      const std::string& at) {
        json::Value merged = json::Value::object();
        const std::string label =
            "module " + std::to_string(k) +
            (slot.plugin ? std::string() : " (" + slot.type->info().name + ")") + ": ";
        for (const auto& p : params.asObject()) {
            auto one = json::Value::object({{p.key, p.value}});
            auto next = slot.plugin ? pluginModuleParams(merged, one, at, {})
                                    : mergeParams(*slot.type, merged, one, at);
            if (next)
                merged = std::move(*next);
            else
                warn("rack.preset_knob", label + next.error().message + "; left at its default",
                     json::pointerJoin(at, p.key));
        }
        return merged;
    }

    Status checkLimits() const {
        if (held_ + added_ > model::kMaxRackModules)
            return Error("rack.limit", "a rack holds at most 512 modules", "/rack",
                         "the preset adds " + std::to_string(added_) + " to " +
                             std::to_string(held_) + "; remove modules or use another rack");
        const auto total = [&](std::size_t used, std::size_t own) {
            return load_.join ? std::max(used, own) : used + own;
        };
        if (total(outs_, ownOuts_.size()) > model::kMaxRackOuts)
            return Error("rack.limit", "a rack holds at most 32 Out modules", "/io",
                         "use io: join, or another rack");
        if (total(ins_, ownIns_.size()) > model::kMaxRackIns)
            return Error("rack.limit", "a rack holds at most 32 In modules", "/io",
                         "use io: join, or another rack");
        return {};
    }

    // A rack that holds only its Outs and Ins takes the whole patch in its own
    // layout, from those modules' corner; the joined ones move too.
    void placeModules() {
        fresh_ = load_.join && held_ == ownOuts_.size() + ownIns_.size();
        auto corner = freeRackPlace(app_, s_, load_.rack);
        if (fresh_ && held_ > 0) {
            corner = {model::kMaxRackCoordinate, model::kMaxRackCoordinate};
            for (const auto& m : s_.modules)
                if (m.value->rack == load_.rack)
                    corner = {std::min(corner.first, m.value->x),
                              std::min(corner.second, m.value->y)};
        }
        for (std::size_t k = 0; k < slots_.size(); ++k) {
            Slot& slot = slots_[k];
            if (slot.own) slot.module = *s_.modules.find(*slot.own);
            if (slot.own && !fresh_) continue;
            slot.module.x = clampPlace(load_.x.value_or(corner.first) + preset_.modules[k].x);
            slot.module.y = clampPlace(load_.y.value_or(corner.second) + preset_.modules[k].y);
        }
    }

    // The cables whose ends the types still have.
    Status planCables() {
        std::size_t held = 0;
        for (const auto& c : s_.cables) held += model::rackOfEnd(s_, c.value->from) == load_.rack;
        FxQueries::ModValidation validation{s_, {}};
        std::map<std::size_t, std::size_t> intoPlugin;  // by module: its plug-in's cables
        for (std::size_t k = 0; k < preset_.cables.size(); ++k) {
            PlannedCable cable{preset_.cables[k], {}};
            const std::string at = "/cables/" + std::to_string(k);
            Status fits = checkCable(cable, at, validation);
            if (fits && joinedAlready(cable)) continue;
            if (fits && cable.to.plugin)
                fits = detail::checkPluginCables("module " + std::to_string(cable.to.module),
                                                 ++intoPlugin[cable.to.module], at + "/to");
            if (!fits) {
                const Error& why = fits.error();
                warn("rack.preset_cable",
                     "cable " + std::to_string(k) + ": " + why.message +
                         (cable.to.plugin && !why.hint.empty() ? ". " + why.hint : "") +
                         "; left out",
                     at);
                continue;
            }
            if (!cable.color.empty() && !model::validTrackColor(cable.color)) cable.color.clear();
            cables_.push_back(std::move(cable));
        }
        if (held + cables_.size() > model::kMaxRackCables)
            return Error("rack.limit", "a rack holds at most 4096 cables", "/rack",
                         "remove cables first, or use another rack");
        return {};
    }

    // Also settles the amount: a modulation cable has one, a signal's none.
    Status checkCable(PlannedCable& cable, const std::string& at,
                      FxQueries::ModValidation& validation) {
        const Slot &from = slots_[cable.from.module], &to = slots_[cable.to.module];
        if (from.type->output(cable.from.port) < 0)
            return Error("rack.port", from.type->info().name + " has no output " + cable.from.port);
        if (cable.to.plugin) {
            if (!to.plugin)
                return Error("rack.port", "module " + std::to_string(cable.to.module) +
                                              " is not a plugin module");
            SUPPLE_TRY(app_.fx().validateMod({}, to.plugin->fx, cable.to.port, at + "/to/port",
                                             to.plugin->blob, &validation, &cable.target));
            cable.amount = cable.amount.value_or(kPluginCableAmount);
        } else if (to.type->input(cable.to.port) >= 0) {
            cable.amount.reset();
        } else {
            auto amount =
                knobCableAmount(*to.type, to.type->info().name, cable.to.port, cable.amount);
            if (!amount) return std::move(amount).error();
            cable.amount = *amount;
        }
        return {};
    }

    // Planned before, or in the rack already between two of its own modules.
    bool joinedAlready(const RackPreset::Cable& cable) const {
        if (std::any_of(cables_.begin(), cables_.end(), [&](const auto& other) {
                return other.from == cable.from && other.to == cable.to;
            }))
            return true;
        const Slot &from = slots_[cable.from.module], &to = slots_[cable.to.module];
        return from.own && to.own &&
               std::any_of(s_.cables.begin(), s_.cables.end(), [&](const auto& c) {
                   return c.value->from == model::CableEnd{*from.own, cable.from.port} &&
                          c.value->to == model::CableEnd{*to.own, cable.to.port};
               });
    }

    void record() const {
        *record_ = preset_;
        record_->sources.clear();
        for (std::size_t k = 0; k < slots_.size(); ++k)
            if (const auto& plugin = slots_[k].plugin)
                record_->modules[k].fx = detail::recordEffects({*plugin}).front();
    }

    Result<json::Value> apply() {
        model::EditTxn& t = app_.txn();
        // A patch with plug-ins that fills the rack brings how its paths meet:
        // one made without alignment may hold a delay that does it by hand.
        if (fresh_ && std::any_of(preset_.modules.begin(), preset_.modules.end(),
                                  [](const auto& m) { return m.fx.has_value(); }))
            t.modify<model::Rack>(load_.rack, [&](model::Rack& r) { r.align = preset_.align; });
        json::Value modules = json::Value::array(), cables = json::Value::array();
        std::vector<Id> ids;
        for (Slot& slot : slots_) {
            if (slot.own) {
                if (fresh_) t.put(*slot.own, slot.module);
                ids.push_back(*slot.own);
                continue;
            }
            if (slot.plugin) slot.module.fx = detail::installEffect(app_, *slot.plugin);
            ids.push_back(t.create(slot.module));
            modules.push_back(ids.back().str());
        }
        json::Value envelopes = json::Value::array();
        for (const PlannedCable& c : cables_) {
            model::Cable cable;
            cable.from = {ids[c.from.module], c.from.port};
            cable.to = {c.to.plugin ? *slots_[c.to.module].module.fx : ids[c.to.module], c.to.port};
            cable.amount = c.amount;
            cable.color = c.color;
            cables.push_back(t.create(cable).str());
            auto carrier = addCarrier(app_, cable.to.object, c.target, c.base);
            if (!carrier) return std::move(carrier).error();
            if (*carrier) envelopes.push_back((*carrier)->str());
        }
        auto out =
            json::Value::object({{"modules", std::move(modules)}, {"cables", std::move(cables)}});
        if (envelopes.size() > 0) out["envelopes"] = std::move(envelopes);
        if (!installed_.asArray().empty()) out["installed"] = std::move(installed_);
        if (!warnings_.asArray().empty()) out["warnings"] = std::move(warnings_);
        return out;
    }

    EngineApp& app_;
    const RackPresetLoad& load_;
    const RackPreset& preset_;
    RackPreset* record_;
    const model::Session s_;
    std::vector<Slot> slots_;           // as preset_.modules
    std::vector<PlannedCable> cables_;  // the ones to make
    std::vector<Id> ownOuts_, ownIns_;  // the rack's, in order
    std::size_t held_ = 0, added_ = 0;  // modules in the rack, and new
    std::size_t outs_ = 0, ins_ = 0;    // the preset's
    bool fresh_ = false;
    json::Value installed_ = json::Value::array(), warnings_ = json::Value::array();
};

}  // namespace

Result<json::Value> loadRackPreset(EngineApp& app, const RackPresetLoad& load, RackPreset* record) {
    return Loader(app, load, record).run();
}

}  // namespace supple::engine
