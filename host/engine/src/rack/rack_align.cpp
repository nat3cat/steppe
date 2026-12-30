// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "rack/rack_align.h"

#include <algorithm>
#include <cstdio>
#include <map>
#include <optional>

#include "commands/command_helpers.h"
#include "rack/module_catalog.h"
#include "rack/rack_commands.h"
#include "supple/engine/app.h"
#include "supple/engine/racks.h"

namespace supple::engine {

RackCosts rackCosts(const model::Session& s, Id rack, const rack::Catalog& catalog,
                    const InstancePool& pool, double rate, const AskLatency& ask) {
    RackCosts out;
    out.rate = rate;
    auto& costs = out.latencies;
    for (const auto& module : s.modules) {
        if (module.value->rack != rack) continue;
        if (!module.value->fx) {
            if (const auto* entry = catalog.find(module.value->type); entry && entry->type) {
                const auto perOut = entry->type->outputLatencies(rate);
                std::int64_t maxOut = 0;
                for (std::int64_t v : perOut) maxOut = std::max(maxOut, v);
                if (maxOut > 0) {
                    costs.raw[module.id] = maxOut;
                    if (!module.value->bypass) costs.outputs[module.id] = perOut;
                }
            }
            continue;
        }
        const Id id = *module.value->fx;
        const auto* fx = s.fx.find(id);
        if (!fx || fx->offline) costs.absent.insert(id);
        if (module.value->bypass || !fx || fx->offline) continue;
        const auto* instance = pool.find(id);
        const bool runs = instance && instance->active();
        if (fx->pdc == model::PdcMode::Ignore) {
            if (runs) costs.raw[module.id] = pool.rememberedLatency(id);
            costs.uniform[module.id] = 0;
        } else if (runs) {
            costs.raw[module.id] = costs.uniform[module.id] = pool.rememberedLatency(id);
        } else if (auto latency = ask(id, *fx)) {
            costs.raw[module.id] = costs.uniform[module.id] = latency->value_or(0);
            if (!*latency) costs.absent.insert(id);
        } else {
            out.known = false;
            out.problems.push_back(module.id.str() + ": " + latency.error().toString());
        }
    }
    return out;
}

RackCosts rackCosts(EngineApp& e, const model::Session& s, Id rack, ColdPlugins cold) {
    std::int64_t plugins = 1;
    for (const auto& module : s.modules) plugins += module.value->rack == rack && module.value->fx;
    // The running plan has a plug-in that could not be loaded silent.
    const bool prepared =
        e.engine() && e.engine()->rackLatencies(rack, e.head().version).has_value();
    const std::optional<std::int64_t> none;
    auto out = rackCosts(
        s, rack, moduleCatalog(e), e.instances(),
        e.engine() ? e.engine()->config().sampleRate : s.project->sampleRate,
        [&](Id id, const model::FxInstance& fx) -> Result<std::optional<std::int64_t>> {
            if (cold == ColdPlugins::Leave) return Error("rack.latency", "not asked");
            if (cold == ColdPlugins::Suppose) {
                // Another for each, so that two paths don't come out the same; within what a lane
                // of an Align module makes up for.
                std::uint64_t mixed = (std::uint64_t{id.n} + 1) * 0x9E3779B97F4A7C15ULL;
                mixed ^= mixed >> 29;
                return std::optional<std::int64_t>(
                    1 + std::int64_t(mixed % std::uint64_t(rack::host::kMaxAlignDelay / plugins)));
            }
            if (prepared && e.head().fx.contains(id)) return none;
            auto latency = e.fx().latencySamples(id, fx, true);
            if (latency) return std::optional<std::int64_t>(*latency);
            const auto& code = latency.error().code;
            if (code == "plugin.unknown" || code == "plugin.disabled") return none;
            return std::move(latency).error();
        });
    if (cold == ColdPlugins::Leave) out.problems.clear();
    out.latencies.absent.merge(absentPlugins(e, s, rack));
    return out;
}

std::set<Id> absentPlugins(const EngineApp& e, const model::Session& s, Id rack) {
    std::set<Id> absent;
    const auto known = e.plugins().known();
    // What the running plan has no instance of could not be loaded.
    const bool prepared =
        e.engine() && e.engine()->rackLatencies(rack, e.head().version).has_value();
    for (const auto& module : s.modules) {
        if (module.value->rack != rack || !module.value->fx) continue;
        const auto* fx = s.fx.find(*module.value->fx);
        if (!fx || fx->offline ||
            (prepared && e.head().fx.contains(*module.value->fx) &&
             !e.instanceOf(*module.value->fx)) ||
            (!known.empty() && (!host::findPlugin(known, fx->plugin.id) ||
                                e.plugins().modeOf(fx->plugin) == LoadMode::Disable)))
            absent.insert(*module.value->fx);
    }
    return absent;
}

RackLatencyInfo rackLatencies(EngineApp& e, const model::Session& s, Id rack,
                              const RackCosts& costs) {
    return detail::rackLatencies(s, rack, costs.latencies, &moduleCatalog(e), nullptr, costs.rate);
}

namespace {

std::string named(const rack::Catalog& catalog, const model::Session& s, Id module) {
    const auto& m = *s.modules.find(module);
    const auto* entry = catalog.find(m.type);
    const std::string name = !m.label.empty()       ? m.label
                             : entry && entry->type ? entry->type->info().name
                                                    : std::string();
    return module.str() + (name.empty() ? "" : " (" + name + ")");
}

const RackLatencyInfo::Apart* apartAt(const RackLatencyInfo& latencies, Id module) {
    const auto it = std::ranges::find(latencies.apart, module, &RackLatencyInfo::Apart::module);
    return it == latencies.apart.end() ? nullptr : &*it;
}

}  // namespace

std::string describeApart(const rack::Catalog& catalog, const model::Session& s,
                          const RackLatencyInfo::Apart& apart, double rate) {
    char ms[32];
    std::snprintf(ms, sizeof ms, "%.3g", 1000. * double(apart.samples) / rate);
    std::string late;
    int count = 0;
    std::int64_t first = INT64_MAX;
    for (const auto& [cable, at] : apart.arrivals) first = std::min(first, at);
    for (const auto& [cable, at] : apart.arrivals)
        if (at > first) late += (count++ ? ", " : "") + cable.str();
    return named(catalog, s, apart.module) + " hears signals that set out together " +
           std::to_string(apart.samples) + (apart.samples == 1 ? " sample (" : " samples (") + ms +
           " ms) apart: " + late + (count == 1 ? " comes" : " come") +
           " late. module.align {\"module\": \"" + apart.module.str() +
           "\"} puts an Align module before it, which delays the others";
}

void warnApart(Context& ctx, const model::Session& before, Id rack) {
    EngineApp& e = app(ctx);
    if (e.history().replaying()) return;  // it was told when the step was made
    const model::Session s = e.txn().preview();
    const auto news = [&](const RackCosts& costs, bool any) {
        auto apart = rackLatencies(e, s, rack, costs).apart;
        if (apart.empty()) return apart;
        const auto was = rackLatencies(e, before, rack, costs);
        std::erase_if(apart, [&](const auto& a) {
            const auto* old = apartAt(was, a.module);
            return old && (any ? old->arrivals == a.arrivals : old->samples == a.samples);
        });
        return apart;
    };
    // A plug-in is started only where its latency can tell.
    if (news(rackCosts(e, s, rack, ColdPlugins::Suppose), true).empty()) return;
    const auto costs = rackCosts(e, s, rack, ColdPlugins::Ask);
    if (!costs.known) return;
    for (const auto& apart : news(costs, false))
        ctx.warn("rack.apart", describeApart(moduleCatalog(e), s, apart, costs.rate));
}

namespace {

struct ModuleAlign {
    std::string module;
    std::optional<std::vector<std::string>> cables;
};

const schema::Schema<ModuleAlign>& alignSchema() {
    static const auto s =
        schema::object<ModuleAlign>("module_align_args")
            .field("module", &ModuleAlign::module, idOf("mo", "Module"))
            .field("cables", &ModuleAlign::cables, schema::arrayOf(idOf("cb", "Cable")).minItems(2))
            .build();
    return s;
}

// The cables that meet apart at `module`, the latest first.
Result<std::vector<std::string>> cablesApart(EngineApp& e, const model::Session& s, Id module) {
    const Id rack = s.modules.find(module)->rack;
    const auto costs = rackCosts(e, s, rack, ColdPlugins::Ask);
    if (!costs.known)
        return Error("rack.latency", "a plug-in's latency is not known: " + costs.problems.front(),
                     "/module", "name the cables, the one that comes last first");
    const auto latencies = rackLatencies(e, s, rack, costs);
    const auto* apart = apartAt(latencies, module);
    if (!apart)
        return Error("module.aligned",
                     "no signals that set out together meet apart at " + module.str(), "/module",
                     "rack.get lists where they do in apart; cables aligns any others");
    std::vector<std::pair<std::int64_t, Id>> order;
    for (const auto& [cable, at] : apart->arrivals) order.emplace_back(-at, cable);
    std::ranges::sort(order);
    std::vector<std::string> out;
    for (const auto& [at, cable] : order) out.push_back(cable.str());
    return out;
}

// Left of `module` if nothing is there, else where new modules go.
std::pair<double, double> placeBefore(EngineApp& e, const model::Session& s, Id module) {
    const auto& target = *s.modules.find(module);
    const auto align = moduleTypeOf(e, model::kAlignModule, "/module");
    const auto [w, h] = moduleSize(align ? align->get() : nullptr);
    const double x = target.x - w - 16, y = target.y;
    if (x < -model::kMaxRackCoordinate) return freeRackPlace(e, s, target.rack);
    for (const auto& m : s.modules) {
        if (m.value->rack != target.rack) continue;
        const auto [mw, mh] = moduleSize(typeOfModule(e, *m.value).get());
        if (m.value->x < x + w && x < m.value->x + mw && m.value->y < y + h && y < m.value->y + mh)
            return freeRackPlace(e, s, target.rack);
    }
    return {x, y};
}

Result<json::Value> moduleAlign(const ModuleAlign& a, Context& ctx) {
    EngineApp& e = app(ctx);
    const model::Session s = e.view();
    auto module = existing<model::RackModule>(s, a.module, "/module");
    if (!module) return std::move(module).error();
    ModuleAlign recorded = a;
    if (!a.cables) {
        auto found = cablesApart(e, s, *module);
        if (!found) return std::move(found).error();
        recorded.cables = std::move(*found);
    }
    ctx.setResolvedArgs(alignSchema().encode(recorded));

    // Cables from one output share a lane.
    std::vector<std::pair<model::CableEnd, std::vector<Id>>> lanes;
    for (std::size_t i = 0; i < recorded.cables->size(); ++i) {
        const std::string at = "/cables/" + std::to_string(i);
        auto cable = existing<model::Cable>(s, (*recorded.cables)[i], at);
        if (!cable) return std::move(cable).error();
        const auto& c = *s.cables.find(*cable);
        const auto& to = c.to.object;
        if (to != *module && s.modules.find(*module)->fx != to)
            return Error("module.align_cable", cable->str() + " does not lead to " + a.module, at,
                         "rack.get lists the cables");
        const auto lane = std::ranges::find(lanes, c.from, &decltype(lanes)::value_type::first);
        if (lane == lanes.end())
            lanes.push_back({c.from, {*cable}});
        else
            lane->second.push_back(*cable);
    }
    const auto corner = placeBefore(e, s, *module);
    const std::size_t room = rack::host::kAlignLanes;
    json::Value modules = json::Value::array(), cables = json::Value::array();
    // The latest signal leads each module that the others need.
    for (std::size_t next = 0; next < lanes.size();) {
        auto added = invokeCommand(
            "module.add",
            json::Value::object({{"rack", s.modules.find(*module)->rack.str()},
                                 {"type", std::string(model::kAlignModule)},
                                 {"x", corner.first},
                                 {"y", clampPlace(corner.second + 160. * double(modules.size()))}}),
            ctx);
        if (!added) return added;
        const std::string align = (*added)["module"].asString();
        const auto lead = [&](const model::CableEnd& from, std::size_t lane) -> Status {
            auto joined =
                invokeCommand("cable.add",
                              json::Value::object({{"from", from.str()},
                                                   {"to", align + ".in_" + std::to_string(lane)}}),
                              ctx);
            if (!joined) return std::move(joined).error();
            cables.push_back((*joined)["cable"]);
            return {};
        };
        std::size_t lane = 1;
        if (next > 0) SUPPLE_TRY(lead(lanes[0].first, lane++));
        for (; lane <= room && next < lanes.size(); ++lane, ++next) {
            for (const Id id : lanes[next].second)
                e.txn().modify<model::Cable>(id, [&](model::Cable& c) {
                    c.from = *model::CableEnd::parse(align + ".out_" + std::to_string(lane));
                });
            SUPPLE_TRY(lead(lanes[next].first, lane));
        }
        modules.push_back(align);
    }
    return json::Value::object({{"modules", std::move(modules)}, {"cables", std::move(cables)}});
}

}  // namespace

void registerRackAlign(cmd::Registry& registry) {
    auto c = rackCommand<ModuleAlign>(
        "module.align", Kind::Edit,
        "Align the signals that set out together and meet at a module at different times.");
    c.description =
        "A plug-in or a module with latency makes its path late beside another from the same "
        "source, or beside another that follows the song: they comb-filter or flam where they "
        "meet. rack.get lists such places in apart, and cable.add and rack.patch warn of them "
        "(rack.apart). This leads the cables that meet there through Align modules, which delay "
        "the early ones to the latest. The cables keep their ids, amounts and colours. cables: "
        "these instead, the latest first; needed only for signals of other sources. Returns the "
        "modules and the cables it adds.";
    c.args = alignSchema();
    c.examples = {{"A dry signal beside a late one", j(R"({"module": "mo_1"})"),
                   j(R"({"modules": ["mo_4"], "cables": ["cb_4", "cb_5"]})"),
                   "song_with_late_path"}};
    c.errors = {{"module.aligned", "what meets there arrives together", "rack.get shows apart"},
                {"module.align_cable", "a cable that leads elsewhere", "name the module's cables"},
                {"rack.latency", "a plug-in could not be asked for its latency",
                 "name the cables, the latest first"}};
    c.run = moduleAlign;
    addChecked(registry, std::move(c));
}

}  // namespace supple::engine
