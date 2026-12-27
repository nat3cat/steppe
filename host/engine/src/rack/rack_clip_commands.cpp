// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <algorithm>
#include <cmath>
#include <map>
#include <set>

#include "automation/modulation_target.h"
#include "commands/command_helpers.h"
#include "plugins/fx_presets.h"
#include "rack/plugin_cables.h"
#include "rack/rack_clip.h"
#include "rack/rack_commands.h"
#include "rack/rack_pool.h"

namespace supple::engine {
namespace {
using model::Id;
struct CopyArgs {
    std::vector<std::string> modules;
};
struct PasteArgs {
    std::string rack;
    std::optional<double> x, y;
};
auto idSchema(const char* prefix) {
    return schema::string().pattern(std::string("^") + prefix + "_[0-9]+$", "an object id");
}

Result<json::Value> moduleCopy(const CopyArgs& a, cmd::Context& ctx) {
    auto& app = ctx.service<EngineApp>();
    const auto s = app.view();
    auto clip = std::make_shared<RackClip>();
    std::set<Id> selected;
    model::EditTxn captured(s, 0);  // temporary snapshot, never installed in the app
    std::vector<Id> effects;
    double left = model::kMaxRackCoordinate, top = model::kMaxRackCoordinate;
    for (std::size_t i = 0; i < a.modules.size(); ++i) {
        const std::string path = "/modules/" + std::to_string(i);
        auto id = existing<model::RackModule>(s, a.modules[i], path);
        if (!id) return std::move(id).error();
        const auto* m = s.modules.find(*id);
        if (!selected.insert(*id).second)
            return Error("module.copy", "module selected twice", path, "select each module once");
        clip->modules.push_back({*id, *m});
        left = std::min(left, m->x);
        top = std::min(top, m->y);
        if (m->fx) {
            auto fx = *s.fx.find(*m->fx);
            std::shared_ptr<const model::Blob> blob;
            SUPPLE_TRY(detail::captureLiveState(app, *m->fx, fx, blob));
            captured.modify<model::FxInstance>(*m->fx, [&](auto& saved) { saved = fx; });
            if (blob) captured.putBlob(*fx.state, std::move(blob));
            effects.push_back(*m->fx);
            selected.insert(*m->fx);
        }
    }
    auto encoded = detail::encodeEffects(app, captured.preview(), effects);
    if (!encoded) return std::move(encoded).error();
    clip->effects = std::move(*encoded);
    for (auto& m : clip->modules) {
        m.module.x -= left;
        m.module.y -= top;
    }
    for (const auto& e : s.cables)
        if (selected.contains(e.value->from.object) && selected.contains(e.value->to.object)) {
            clip->cables.push_back(*e.value);
            if (const auto* carrier = carrierOf(app, s, *e.value);
                carrier && std::find(clip->carriers.begin(), clip->carriers.end(), *carrier) ==
                               clip->carriers.end())
                clip->carriers.push_back(*carrier);
        }
    auto result = json::Value::object({{"modules", static_cast<int>(clip->modules.size())},
                                       {"cables", static_cast<int>(clip->cables.size())}});
    app.setRackClipboard(std::move(clip));
    return result;
}

void addModuleCopy(cmd::Registry& registry) {
    auto c =
        rackCommand<CopyArgs>("module.copy", cmd::Kind::Action,
                              "Copy modules, their current plug-in settings and internal cables.");
    c.description =
        "Replace this engine's clipboard, independent of the project and undo. "
        "Module order is retained; cables to unselected modules are omitted.";
    c.args =
        schema::object<CopyArgs>("module_copy_args")
            .field("modules", &CopyArgs::modules,
                   schema::arrayOf(idSchema("mo")).minItems(1).maxItems(model::kMaxRackModules))
            .build();
    c.errors = {{"module.unknown", "a selected module no longer exists", "use rack.get ids"},
                {"module.copy", "a module occurs twice", "select each module once"}};
    c.examples = {{"Copy a VCA and its Out, with their cable", j(R"({"modules":["mo_3","mo_1"]})"),
                   j(R"({"modules":2,"cables":1})"), "song_with_rack"}};
    c.run = moduleCopy;
    registry.add(std::move(c));
}

Result<json::Value> rackPaste(const PasteArgs& a, cmd::Context& ctx) {
    auto& app = ctx.service<EngineApp>();
    const auto s = app.view();
    auto rack = existing<model::Rack>(s, a.rack, "/rack");
    if (!rack) return std::move(rack).error();
    SUPPLE_TRY(app.history().unrecorded("what was copied"));
    const auto clip = app.rackClipboard();
    if (!clip || clip->modules.empty())
        return Error("rack.clip_empty", "the module clipboard is empty", "/rack",
                     "copy modules with module.copy first");
    const auto& catalog = *app.instances().racks().catalog();
    std::size_t count = 0, ins = 0, outs = 0, cables = 0;
    double right = 0;
    for (const auto& m : s.modules)
        if (m.value->rack == *rack) {
            ++count;
            ins += m.value->type == model::kInModule;
            outs += m.value->type == model::kOutModule;
            const auto* type = catalog.find(m.value->type);
            right = std::max(right, m.value->x + (type ? type->type->layout().width : 120));
        }
    for (const auto& cb : s.cables) {
        const auto* from = s.modules.find(cb.value->from.object);
        if (from && from->rack == *rack) ++cables;
    }
    const double x = a.x.value_or(count ? right + 16 : 40), y = a.y.value_or(40);
    for (std::size_t i = 0; i < clip->modules.size(); ++i) {
        const auto& m = clip->modules[i].module;
        const std::string path = "/modules/" + std::to_string(i);
        if (!catalog.find(m.type))
            return Error("rack.unknown_type", "no module type " + m.type, path + "/type",
                         "restore this type or copy available modules again");
        if (m.source && !s.tracks.contains(*m.source))
            return Error("track.unknown", "no source track " + m.source->str(), path + "/source",
                         "restore the Notes source track or copy again");
        if (std::abs(x + m.x) > model::kMaxRackCoordinate ||
            std::abs(y + m.y) > model::kMaxRackCoordinate)
            return Error("rack.position", "the pasted clip exceeds the coordinate range", "/x",
                         "choose x/y closer to the origin");
        ins += m.type == model::kInModule;
        outs += m.type == model::kOutModule;
    }
    if (count + clip->modules.size() > model::kMaxRackModules ||
        cables + clip->cables.size() > model::kMaxRackCables || ins > model::kMaxRackIns ||
        outs > model::kMaxRackOuts)
        return Error("rack.limit", "the pasted clip exceeds the rack's limits", "/rack",
                     "remove modules or paste into another rack");
    std::map<Id, std::size_t> intoPlugin;  // a project saved before the limit can hold more
    for (const auto& cb : clip->cables)
        if (cb.to.object.kind == model::Kind::Fx)
            SUPPLE_TRY(detail::checkPluginCables(cb.to.object.str(), ++intoPlugin[cb.to.object],
                                                 "/cables/to"));
    // Validate every plug-in, patch and opaque state before creating anything.
    auto effects = detail::prepareEffects(app, clip->effects, "/modules/plugins");
    if (!effects) return std::move(effects).error();
    std::map<Id, Id> ids;
    auto result =
        json::Value::object({{"modules", json::Value::array()}, {"cables", json::Value::array()}});
    std::size_t fx = 0;
    auto& t = app.txn();
    for (const auto& original : clip->modules) {
        auto m = original.module;
        m.rack = *rack;
        m.x += x;
        m.y += y;
        if (m.fx) {
            const Id made = detail::installEffect(app, (*effects)[fx++]);
            ids[*m.fx] = made;
            m.fx = made;
        }
        const Id id = t.create(std::move(m));
        ids[original.original] = id;
        result["modules"].asArray().push_back(id.str());
    }
    const auto envelope = [&](Id id) {
        if (!result.find("envelopes")) result["envelopes"] = json::Value::array();
        result["envelopes"].push_back(id.str());
    };
    for (auto carrier : clip->carriers) {
        carrier.target.object = ids.at(carrier.target.object);
        envelope(t.create(std::move(carrier)));
    }
    const auto preview = t.preview();
    for (auto cb : clip->cables) {
        cb.from.object = ids.at(cb.from.object);
        cb.to.object = ids.at(cb.to.object);
        if (cb.to.object.kind == model::Kind::Fx) {
            const auto* pastedFx = preview.fx.find(cb.to.object);
            if (!pastedFx)
                return Error("rack.port", "pasted cable's plug-in is missing", "/cables/to",
                             "copy the plug-in module with its modulation cables");
            // Stored canonical, as a new cable is.
            FxQueries::ModTarget target;
            SUPPLE_TRY(app.fx().validateMod(cb.to.object, *pastedFx, cb.to.key, "/cables/to", {},
                                            nullptr, &target));
            cb.to.key = target.canonical;
            auto carrier = addCarrier(app, cb.to.object, target);
            if (!carrier) return std::move(carrier).error().at("/cables/to");
            if (*carrier) envelope(**carrier);
        }
        result["cables"].asArray().push_back(t.create(std::move(cb)).str());
    }
    return result;
}

void addRackPaste(cmd::Registry& registry) {
    auto c = rackCommand<PasteArgs>(
        "rack.paste", cmd::Kind::Edit,
        "Paste the module clipboard with its plug-in settings as one undo step.");
    c.description =
        "Place the clip's top-left at x/y; omitted coordinates use free space "
        "right of existing modules. No routes are copied, and of the automation only the "
        "envelopes that carry a cable into a plug-in's parameter (envelopes).";
    auto coordinate = schema::number().range(-model::kMaxRackCoordinate, model::kMaxRackCoordinate);
    c.args = schema::object<PasteArgs>("rack_paste_args")
                 .field("rack", &PasteArgs::rack, idSchema("rk"))
                 .field("x", &PasteArgs::x, coordinate)
                 .field("y", &PasteArgs::y, coordinate)
                 .build();
    c.errors = {
        {"rack.unknown", "no such destination rack", "use rack.list"},
        {"rack.clip_empty", "no modules have been copied", "call module.copy first"},
        {"rack.unknown_type", "a copied module type is unavailable", "restore the module type"},
        {"chain.plugin_missing", "a copied plug-in is unavailable", "install the copied plug-in"},
        {"track.unknown", "a copied Notes source was removed",
         "restore the source track or copy again"},
        {"rack.limit", "the destination would exceed its limits",
         "remove modules or paste into another rack"},
        {"rack.position", "the clip extends beyond the coordinate range",
         "choose a position closer to the origin"}};
    c.examples = {{"Paste the copied VCA and Out", j(R"({"rack":"rk_1","x":500,"y":40})"),
                   j(R"({"modules":["mo_4","mo_5"],"cables":["cb_2"]})"), "song_with_rack_clip"}};
    c.run = rackPaste;
    addChecked(registry, std::move(c));
}

}  // namespace

void registerRackClipCommands(cmd::Registry& registry) {
    addModuleCopy(registry);
    addRackPaste(registry);
}
}  // namespace supple::engine
