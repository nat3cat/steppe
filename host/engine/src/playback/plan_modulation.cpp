// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Modulation routes bound to what they move (ADR-0096): a plug-in's CLAP
// parameter, the envelope lane that plays it, or a mixer target.
#include <algorithm>
#include <atomic>
#include <charconv>
#include <map>
#include <memory>
#include <set>
#include <span>
#include <string>

#include "commands/param_ref.h"
#include "playback/plan_internal.h"
#include "rack/rack_node.h"
#include "supple/engine/music.h"

namespace supple::engine::detail {

namespace {

// The lane of `st` that plays `param`, ready to add modulation to its curve's value within the
// parameter's range; null when no active envelope plays it. `range`: PluginModTarget::scale.
ParamLane* carryingLane(Stage& st, const host::ParamInfo& param, double range) {
    ParamLane* lane = nullptr;
    for (ParamLane& ln : st.lanes)
        if (ln.clapId == param.id) lane = &ln;
    if (!lane) return nullptr;
    const bool vst3 = st.instance->info().format == "vst3";
    lane->modRange = range;
    lane->lo = vst3 ? 0.0 : param.min;
    lane->hi = vst3 ? 1.0 : param.max;
    return lane;
}

std::string noCarrier(const host::ParamInfo& param) {
    return param.name + " is not modulatable and has no active envelope to carry it";
}

class ModulationBinder {
  public:
    ModulationBinder(Plan& plan, std::map<host::Instance*, json::Value>& schemas)
        : p_(plan), schemas_(schemas) {}

    void run() {
        for (Node& n : p_.nodes) {
            n.mixMods.clear();
            n.modVolume = n.modPan = n.modWidth = -1;
        }
        for (Edge& e : p_.edges) e.modVolume = -1;
        for (std::uint32_t i = 0; i < p_.modEdges.size(); ++i) {
            ModEdge& me = p_.modEdges[i];
            me.values.clear();
            me.viaLane = false;
            // A frozen track's print plays, and a take the plan does not play
            // has nothing to bind.
            if (!me.inert) me.inert = p_.nodes[me.to].freeze || (toPlugin(me) && me.unplayed);
            if (me.inert) continue;
            if (toPlugin(me) ? bindPlugin(me, i) : bindMixer(me, i))
                me.values.assign(p_.block, 0.0);
            else
                me.inert = true;
        }
        findOwed();
        layParams();
        layLanes();
        for (Node& n : p_.nodes)
            if (n.rack) bindRackCables(n);
        noteModulated();
        layTelemetry();
    }

  private:
    // A route on parameter `clapId` of `stage`, or on its lane `lane`.
    struct Bound {
        Stage* stage;
        std::uint32_t clapId;
        double range;
        std::uint32_t route;
        std::size_t lane = 0;
    };

    static bool toPlugin(const ModEdge& me) { return me.target.object.kind == Kind::Fx; }
    // Adds each stage a route reaches once.
    static void reach(std::vector<Stage*>& stages, Stage* st) {
        if (std::find(stages.begin(), stages.end(), st) == stages.end()) stages.push_back(st);
    }
    bool inert(const ModEdge& me, const std::string& why, const char* code = "modulation.target",
               const char* what = "; the modulation is inert") {
        p_.warnings.push_back(me.route.str() + ": " + me.target.object.str() + " " +
                              me.target.param + ": " + why + what + " (" + code + ")");
        return false;
    }

    bool bindMixer(ModEdge& me, std::uint32_t route);
    bool bindPlugin(ModEdge& me, std::uint32_t route);
    Stage* stageOf(const ModEdge& me);
    const json::Value& schemaOf(host::Instance& in);
    std::string routesInto(Id fx) const;
    void findOwed();
    void layParams();
    void layLanes();
    void bindRackCables(Node& node);
    void noteModulated();
    void layTelemetry();

    Plan& p_;
    std::map<host::Instance*, json::Value>& schemas_;
    std::vector<Bound> params_, lanes_;
    std::vector<std::pair<Id, ParamLane*>> cables_;  // rack cables, each with its lane
    std::vector<Stage*> stages_, laneStages_;
};

// A mixer target: the node's volume, pan or width, or the level of one of its
// sends; routes on one target sum.
bool ModulationBinder::bindMixer(ModEdge& me, std::uint32_t route) {
    Node& n = p_.nodes[me.to];
    const std::string& param = me.target.param;
    int* slot = nullptr;
    if (me.target.object.kind == Kind::Track)
        slot = param == "volume"  ? &n.modVolume
               : param == "pan"   ? &n.modPan
               : param == "width" ? &n.modWidth
                                  : nullptr;
    else if (param == "volume")
        for (std::size_t ei : n.out)
            if (p_.edges[ei].route == me.target.object) slot = &p_.edges[ei].modVolume;
    if (!slot) return inert(me, "the plan applies no such level");
    if (*slot < 0) {
        *slot = static_cast<int>(n.mixMods.size());
        Node::MixMod mm;
        mm.object = me.target.object;
        mm.param = param;
        mm.offsets.assign(p_.block, 0.0);
        n.mixMods.push_back(std::move(mm));
    }
    n.mixMods[static_cast<std::size_t>(*slot)].routes.push_back(route);
    return true;
}

bool ModulationBinder::bindPlugin(ModEdge& me, std::uint32_t route) {
    Stage* const st = stageOf(me);
    if (!st || !st->instance || st->instance->processFault() != host::Instance::ProcessFault::None)
        return inert(me, "the plug-in is not available");
    host::Instance& in = *st->instance;
    const json::Value& schema = schemaOf(in);
    const auto params = in.params();
    const bool vst3 = in.info().format == "vst3";
    auto target = resolvePluginMod(params, schema.isObject() ? &schema : nullptr, me.target.param,
                                   vst3, Ambiguity::First, in.info().name);
    if (!target) return inert(me, target.error().message);
    const auto info = std::find_if(params.begin(), params.end(),
                                   [&](const auto& pi) { return pi.id == target->param; });
    if (info->flags & (CLAP_PARAM_IS_READONLY | CLAP_PARAM_IS_BYPASS))
        return inert(me, info->name + " is read-only or a bypass");
    if (p_.pool && p_.pool->modulationDisabled(st->fx, routesInto(st->fx)))
        return inert(me, "its plug-in changed its latency while modulated", "modulation.latency",
                     "; the modulation is off until a route into it is edited");
    me.clapId = target->param;
    if (!target->envelope) {
        params_.push_back({st, target->param, target->scale, route});
        reach(stages_, st);
        return true;
    }
    // Through its envelope: the lane that plays the parameter adds the
    // routes' sum. With no active envelope there is none.
    const ParamLane* lane = carryingLane(*st, *info, target->scale);
    if (!lane) return inert(me, noCarrier(*info) + " (env.add, or modulate, which adds one)");
    me.viaLane = true;
    lanes_.push_back({st, target->param, target->scale, route,
                      static_cast<std::size_t>(lane - st->lanes.data())});
    reach(laneStages_, st);
    return true;
}

Stage* ModulationBinder::stageOf(const ModEdge& me) {
    Node& n = p_.nodes[me.to];
    if (me.takeChain >= 0)
        return &n.takeChains[static_cast<std::size_t>(me.takeChain)]
                    .chain[static_cast<std::size_t>(me.takeStage)];
    Stage* found = nullptr;
    for (std::vector<Stage>* chain : {&n.chain, &n.inputChain})
        for (Stage& st : *chain)
            if (st.fx == me.target.object) found = &st;
    return found;
}

const json::Value& ModulationBinder::schemaOf(host::Instance& in) {
    auto it = schemas_.find(&in);
    if (it == schemas_.end()) {
        json::Value described;
        if (in.info().semantic)
            if (auto got = in.semanticSchema()) described = std::move(*got);
        it = schemas_.emplace(&in, std::move(described)).first;
    }
    return it->second;
}

// The routes into an FX, as text: while it stays the same, a route disabled
// for the plug-in's latency stays off. The source is its module and input as
// the model names them, never a position in the rack, which another module's
// removal shifts.
std::string ModulationBinder::routesInto(Id fx) const {
    std::string text;
    for (const ModEdge& other : p_.modEdges)
        if (other.target.object == fx) {
            char depth[32];
            const auto [end, ec] = std::to_chars(depth, depth + sizeof depth, other.depth);
            const RackNode* rack = p_.nodes[other.from].rack.get();
            const std::string module =
                rack && other.modOut >= 0
                    ? rack->modOutIds[static_cast<std::size_t>(other.modOut)].str()
                    : "?";
            text += other.route.str() + " " + module + ".in_" + std::to_string(other.input + 1) +
                    " " + other.target.param + " " + std::string(depth, end) +
                    (other.enabled ? " on;" : " off;");
        }
    return text;
}

// Stages with no route now but an earlier plan's slots: those slots still owe
// their parameters a 0 (the memo carries into them).
void ModulationBinder::findOwed() {
    if (!p_.pool) return;
    const auto owed = [&](std::vector<Stage>& chain) {
        for (Stage& st : chain)
            if (st.instance && st.instance->processFault() == host::Instance::ProcessFault::None &&
                !p_.pool->modulatedParams(st.fx, {}).empty())
                reach(stages_, &st);
    };
    for (Node& n : p_.nodes) {
        owed(n.chain);
        owed(n.inputChain);
        for (TakeChain& tc : n.takeChains) owed(tc.chain);
    }
}

// Each stage's memo slots, one for every parameter any plan has modulated on
// its FX, their routes, and the events they need per block.
void ModulationBinder::layParams() {
    std::stable_sort(params_.begin(), params_.end(), [](const Bound& a, const Bound& b) {
        return std::tie(a.stage, a.clapId) < std::tie(b.stage, b.clapId);
    });
    const std::size_t perParam = p_.block / kAutomationStep + 2;
    for (Stage* st : stages_) {
        st->mods.clear();
        st->modRoutes.clear();
        std::vector<std::uint32_t> now;
        for (const Bound& b : params_)
            if (b.stage == st && (now.empty() || now.back() != b.clapId)) now.push_back(b.clapId);
        const auto all = p_.pool ? p_.pool->modulatedParams(st->fx, now) : now;
        for (std::uint32_t id : all) {
            ModParam m;
            m.clapId = id;
            m.first = static_cast<std::uint32_t>(st->modRoutes.size());
            for (const Bound& b : params_)
                if (b.stage == st && b.clapId == id) {
                    m.range = b.range;
                    st->modRoutes.push_back(b.route);
                }
            m.count = static_cast<std::uint32_t>(st->modRoutes.size()) - m.first;
            st->mods.push_back(m);
        }
        // A routed parameter's grid and a run's first frame, and one 0 for
        // each of the others.
        st->modEvents = perParam * now.size() + (all.size() - now.size());
    }
}

// Each lane's routes, in modEdges order.
void ModulationBinder::layLanes() {
    for (Stage* st : laneStages_) {
        st->laneModRoutes.clear();
        for (std::size_t k = 0; k < st->lanes.size(); ++k) {
            ParamLane& ln = st->lanes[k];
            ln.modFirst = static_cast<std::uint32_t>(st->laneModRoutes.size());
            for (const Bound& b : lanes_)
                if (b.stage == st && b.lane == k) st->laneModRoutes.push_back(b.route);
            ln.modCount = static_cast<std::uint32_t>(st->laneModRoutes.size()) - ln.modFirst;
        }
    }
}

// Telemetry: one slot per bound target, and each route's slot.
void ModulationBinder::layTelemetry() {
    int slots = 0;
    p_.modOffsetOf.assign(p_.modEdges.size(), -1);
    const auto slot = [&](const std::vector<std::uint32_t>& routes, std::size_t first,
                          std::size_t count) {
        if (count == 0) return -1;
        for (std::size_t k = 0; k < count; ++k) p_.modOffsetOf[routes[first + k]] = slots;
        return slots++;
    };
    for (Stage* st : laneStages_)
        for (ParamLane& ln : st->lanes)
            ln.telemetry = slot(st->laneModRoutes, ln.modFirst, ln.modCount);
    for (Stage* st : stages_)
        for (ModParam& m : st->mods) m.telemetry = slot(st->modRoutes, m.first, m.count);
    for (Node& n : p_.nodes)
        for (Node::MixMod& mm : n.mixMods) mm.telemetry = slot(mm.routes, 0, mm.routes.size());
    p_.cableOffsetOf.clear();
    for (const auto& [cable, lane] : cables_) {
        if (lane->telemetry < 0) lane->telemetry = slots++;
        p_.cableOffsetOf.emplace_back(cable, lane->telemetry);
    }
    p_.modOffsets =
        std::make_unique<std::atomic<double>[]>(static_cast<std::size_t>(std::max(slots, 1)));
}

// Rack cables into the parameters of plugin modules' plug-ins, where only an envelope moves them:
// the lane that plays each (PluginModule::moveLanes).
void ModulationBinder::bindRackCables(Node& node) {
    for (PluginBinding& b : node.rack->plugins) {
        if (b.stage < 0) continue;
        Stage& st = node.rackStages[static_cast<std::size_t>(b.stage)];
        if (!st.instance) continue;
        if (b.modCount > 0 && p_.pool &&
            p_.pool->modulationDisabled(st.fx, routesInto(st.fx) + b.cables)) {
            for (const PluginMod& m : std::span(b.mods).first(static_cast<std::size_t>(b.modCount)))
                p_.warnings.push_back(
                    m.cable.str() + ": " + st.fx.str() +
                    " changed its latency while modulated; the cables into its "
                    "parameters are off until one is edited (modulation.latency)");
            b.modCount = 0;
            continue;
        }
        const auto params = st.instance->params();
        for (PluginMod& m : std::span(b.mods).first(static_cast<std::size_t>(b.modCount))) {
            const auto info = std::find_if(params.begin(), params.end(),
                                           [&](const auto& pi) { return pi.id == m.param; });
            if (!m.envelope || info == params.end()) continue;
            ParamLane* lane = carryingLane(st, *info, m.scale);
            if (!lane) {
                p_.warnings.push_back(m.cable.str() + ": " + noCarrier(*info) +
                                      " (env.add); the cable is not heard");
                continue;
            }
            m.lane = static_cast<int>(lane - st.lanes.data());
            cables_.emplace_back(m.cable, lane);
        }
    }
}

// Which plug-ins this plan modulates (InstancePool::modulationDisabled).
void ModulationBinder::noteModulated() {
    if (!p_.pool) return;
    const auto bound = [](const std::vector<Bound>& to, const Stage& st) {
        return std::any_of(to.begin(), to.end(), [&](const Bound& b) { return b.stage == &st; });
    };
    for (Node& n : p_.nodes) {
        std::set<const Stage*> cabled;
        if (n.rack)
            for (const PluginBinding& b : n.rack->plugins)
                if (b.stage >= 0 &&
                    std::any_of(b.mods.begin(), b.mods.begin() + b.modCount,
                                [](const PluginMod& m) { return !m.envelope || m.lane >= 0; }))
                    cabled.insert(&n.rackStages[static_cast<std::size_t>(b.stage)]);
        forEachStage(n, [&](Stage& st) {
            if (st.instance)
                p_.pool->noteModulated(
                    st.fx, bound(params_, st) || bound(lanes_, st) || cabled.contains(&st));
        });
    }
}

}  // namespace

void bindModulation(Plan& p, std::map<host::Instance*, json::Value>& schemas) {
    ModulationBinder(p, schemas).run();
}

}  // namespace supple::engine::detail
