// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Plan preparation (plan.h): instances activated, parameters and modulation
// bound, latencies solved and compensated, buffers, events and clips sized.
#include "plan_internal.h"

#include <algorithm>
#include <atomic>
#include <cassert>
#include <charconv>
#include <map>
#include <set>

#include "midi_turns.h"
#include "rack_runtime.h"
#include "supple/clap/semantic_params.h"
#include "supple/engine/music.h"

namespace supple::engine::detail {

namespace {
std::int64_t tapOffset(const Node& n, model::Tap tap) {
    return tap == model::Tap::PreFx ? 0 : n.latChain;
}
std::int64_t edgeTapOffset(const Node& source, const Edge& edge) {
    return edge.rackOut >= 0 || edge.rackNotes >= 0 ? edge.rackLatency + edge.rackPadding
                                                    : tapOffset(source, edge.tap);
}
}  // namespace

// Resolves an envelope's plugin parameter: a semantic key (physical values)
// or, for any plugin, a CLAP id ("12") or parameter name (CLAP values).
struct ResolvedLane {
    ParamLane lane;
    double lo = 0.0, hi = 1.0;
    double toLaneDomain(double v) const {
        if (lane.spec)
            return params::toNormalized(lane.spec->spec, params::clampPhysical(lane.spec->spec, v));
        return std::clamp(v, lo, hi);
    }
};

// A plain lane whose instance takes normalized parameter values (VST3): the
// envelope points move into the plugin's normalized domain, so the events the
// audio thread sends need no conversion there. An edit controller is called
// here, on the compile (main) thread, never on the audio thread.
bool toNormalizedDomain(host::Instance& in, ParamLane& lane) {
    for (auto& pt : lane.curve.points) {
        auto n = in.normalizedParam(lane.clapId, pt.value);
        if (!n) return false;
        pt.value = *n;
    }
    return true;
}

// Modulation routes into plug-ins (ADR-0096): each binds its target's CLAP
// parameter on its stage's instance, or is inert with a plan warning
// (modulation.target). Each stage gets a memo slot per parameter any plan
// has modulated on its FX, and the events they need per block.
void bindModulation(Plan& p, std::map<host::Instance*, json::Value>& schemas) {
    struct Bound {
        Stage* stage;
        std::uint32_t clapId;
        double range;
        std::uint32_t route;
    };
    std::vector<Bound> bound;
    std::vector<Stage*> stages;  // every stage a route reaches, and only once
    // Routes applied through an envelope lane (M4): the stage, the lane.
    struct LaneBound {
        Stage* stage;
        std::size_t lane;
        std::uint32_t route;
    };
    std::vector<LaneBound> laneBound;
    std::vector<Stage*> laneStages;
    // The routes into an FX, as text: what amendment M-d's disabling keeps.
    // The source is its module and input as the model names them, never a
    // position in the rack, which another module's removal shifts.
    const auto routesInto = [&](Id fx) {
        std::string text;
        for (const ModEdge& other : p.modEdges)
            if (other.target.object == fx) {
                char depth[32];
                const auto [end, ec] = std::to_chars(depth, depth + sizeof depth, other.depth);
                const RackNode* rack = p.nodes[other.from].rack.get();
                const std::string module =
                    rack && other.modOut >= 0
                        ? rack->modOutIds[static_cast<std::size_t>(other.modOut)].str()
                        : "?";
                text += other.route.str() + " " + module + ".in_" +
                        std::to_string(other.input + 1) + " " + other.target.param + " " +
                        std::string(depth, end) + (other.enabled ? " on;" : " off;");
            }
        return text;
    };
    for (Node& n : p.nodes) {
        n.mixMods.clear();
        n.modVolume = n.modPan = n.modWidth = -1;
    }
    for (Edge& e : p.edges) e.modVolume = -1;
    for (std::size_t mi = 0; mi < p.modEdges.size(); ++mi) {
        ModEdge& me = p.modEdges[mi];
        me.values.clear();
        me.viaLane = false;
        if (me.inert) continue;
        Node& n = p.nodes[me.to];
        if (n.freeze) {  // the print plays (ADR-0096 "Freeze")
            me.inert = true;
            continue;
        }
        // A mixer target (M-i): the node's volume, pan or width, or the
        // level of one of its sends; routes on one target sum.
        if (me.target.object.kind != Kind::Fx) {
            const std::string& param = me.target.param;
            int* slot = nullptr;
            if (me.target.object.kind == Kind::Track)
                slot = param == "volume"  ? &n.modVolume
                       : param == "pan"   ? &n.modPan
                       : param == "width" ? &n.modWidth
                                          : nullptr;
            else if (param == "volume")
                for (std::size_t ei : n.out)
                    if (p.edges[ei].route == me.target.object) slot = &p.edges[ei].modVolume;
            if (!slot) {
                me.inert = true;
                p.warnings.push_back(me.route.str() + ": " + me.target.object.str() + " " + param +
                                     ": the plan applies no such level; the modulation is "
                                     "inert (modulation.target)");
                continue;
            }
            if (*slot < 0) {
                *slot = static_cast<int>(n.mixMods.size());
                Node::MixMod mm;
                mm.object = me.target.object;
                mm.param = param;
                mm.offsets.assign(p.block, 0.0);
                n.mixMods.push_back(std::move(mm));
            }
            n.mixMods[static_cast<std::size_t>(*slot)].routes.push_back(
                static_cast<std::uint32_t>(mi));
            me.values.assign(p.block, 0.0);
            continue;
        }
        if (me.unplayed) {  // a take the plan does not play: nothing to bind (M5)
            me.inert = true;
            continue;
        }
        Stage* st = nullptr;
        if (me.takeChain >= 0)
            st = &n.takeChains[static_cast<std::size_t>(me.takeChain)]
                      .chain[static_cast<std::size_t>(me.takeStage)];
        else
            for (std::vector<Stage>* chain : {&n.chain, &n.inputChain})
                for (Stage& candidate : *chain)
                    if (candidate.fx == me.target.object) st = &candidate;
        const auto inert = [&](const std::string& why) {
            me.inert = true;
            p.warnings.push_back(me.route.str() + ": " + me.target.object.str() + " " +
                                 me.target.param + ": " + why +
                                 "; the modulation is inert (modulation.target)");
        };
        if (!st || !st->instance ||
            st->instance->processFault() != host::Instance::ProcessFault::None) {
            inert("the plug-in is not available");
            continue;
        }
        host::Instance& in = *st->instance;
        auto schema = schemas.find(&in);
        if (schema == schemas.end()) {
            json::Value described;
            if (in.info().semantic)
                if (auto got = in.semanticSchema()) described = std::move(*got);
            schema = schemas.emplace(&in, std::move(described)).first;
        }
        const auto params = in.params();
        const bool vst3 = in.info().format == "vst3";
        auto target =
            resolvePluginMod(params, schema->second.isObject() ? &schema->second : nullptr,
                             me.target.param, vst3, true, Ambiguity::First, in.info().name);
        if (!target) {
            inert(target.error().message);
            continue;
        }
        const auto info = std::find_if(params.begin(), params.end(),
                                       [&](const auto& pi) { return pi.id == target->param; });
        if (info->flags & (CLAP_PARAM_IS_READONLY | CLAP_PARAM_IS_BYPASS)) {
            inert(info->name + " is read-only or a bypass");
            continue;
        }
        if (p.pool && p.pool->modulationDisabled(st->fx, routesInto(st->fx))) {
            me.inert = true;
            p.warnings.push_back(me.route.str() + ": " + me.target.object.str() + " " +
                                 me.target.param +
                                 ": its plug-in changed its latency while modulated; the "
                                 "modulation is off until a route into it is edited "
                                 "(modulation.latency)");
            continue;
        }
        me.clapId = target->param;
        if (target->envelope) {
            // Through its envelope: the lane that plays the parameter adds
            // the routes' sum (M4). With no active envelope there is none.
            std::size_t lane = st->lanes.size();
            for (std::size_t k = 0; k < st->lanes.size(); ++k)
                if (st->lanes[k].clapId == target->param) lane = k;
            if (lane == st->lanes.size()) {
                inert(info->name +
                      " is not modulatable and has no active envelope to carry it (env.add, "
                      "or modulate, which adds one)");
                continue;
            }
            ParamLane& ln = st->lanes[lane];
            ln.modRange = target->scale;
            ln.lo = vst3 ? 0.0 : info->min;
            ln.hi = vst3 ? 1.0 : info->max;
            me.viaLane = true;
            me.values.assign(p.block, 0.0);
            laneBound.push_back({st, lane, static_cast<std::uint32_t>(mi)});
            if (std::find(laneStages.begin(), laneStages.end(), st) == laneStages.end())
                laneStages.push_back(st);
            continue;
        }
        me.values.assign(p.block, 0.0);
        bound.push_back({st, target->param, target->scale, static_cast<std::uint32_t>(mi)});
        if (std::find(stages.begin(), stages.end(), st) == stages.end()) stages.push_back(st);
    }
    // Stages with no route now but an earlier plan's slots: those slots
    // still owe their parameters a 0 (the memo carries into them).
    if (p.pool)
        for (Node& n : p.nodes) {
            const auto owed = [&](Stage& st) {
                if (st.instance &&
                    st.instance->processFault() == host::Instance::ProcessFault::None &&
                    std::find(stages.begin(), stages.end(), &st) == stages.end() &&
                    !p.pool->modulatedParams(st.fx, {}).empty())
                    stages.push_back(&st);
            };
            for (std::vector<Stage>* chain : {&n.chain, &n.inputChain})
                for (Stage& st : *chain) owed(st);
            for (TakeChain& tc : n.takeChains)  // ADR-0096 M5 (R1)
                for (Stage& st : tc.chain) owed(st);
        }
    std::stable_sort(bound.begin(), bound.end(), [](const Bound& a, const Bound& b) {
        return std::tie(a.stage, a.clapId) < std::tie(b.stage, b.clapId);
    });
    const std::size_t perParam = p.block / kAutomationStep + 2;
    for (Stage* st : stages) {
        st->mods.clear();
        st->modRoutes.clear();
        std::vector<std::uint32_t> now;
        for (const Bound& b : bound)
            if (b.stage == st && (now.empty() || now.back() != b.clapId)) now.push_back(b.clapId);
        const auto all = p.pool ? p.pool->modulatedParams(st->fx, now) : now;
        for (std::uint32_t id : all) {
            ModParam m;
            m.clapId = id;
            m.first = static_cast<std::uint32_t>(st->modRoutes.size());
            for (const Bound& b : bound)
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
    // Each lane's routes, in modEdges order (M4).
    for (Stage* st : laneStages) {
        st->laneModRoutes.clear();
        for (std::size_t k = 0; k < st->lanes.size(); ++k) {
            ParamLane& ln = st->lanes[k];
            ln.modFirst = static_cast<std::uint32_t>(st->laneModRoutes.size());
            for (const LaneBound& b : laneBound)
                if (b.stage == st && b.lane == k) st->laneModRoutes.push_back(b.route);
            ln.modCount = static_cast<std::uint32_t>(st->laneModRoutes.size()) - ln.modFirst;
        }
    }
    // Telemetry (M2): one slot per bound target, and each route's slot.
    int slots = 0;
    p.modOffsetOf.assign(p.modEdges.size(), -1);
    for (Stage* st : laneStages)
        for (ParamLane& ln : st->lanes) {
            ln.telemetry = ln.modCount ? slots++ : -1;
            for (std::uint32_t k = 0; k < ln.modCount; ++k)
                p.modOffsetOf[st->laneModRoutes[ln.modFirst + k]] = ln.telemetry;
        }
    for (Stage* st : stages)
        for (ModParam& m : st->mods) {
            m.telemetry = m.count ? slots++ : -1;
            for (std::uint32_t k = 0; k < m.count; ++k)
                p.modOffsetOf[st->modRoutes[m.first + k]] = m.telemetry;
        }
    for (Node& n : p.nodes)
        for (Node::MixMod& mm : n.mixMods) {
            mm.telemetry = slots++;
            for (const std::uint32_t mi : mm.routes) p.modOffsetOf[mi] = mm.telemetry;
        }
    p.modOffsets =
        std::make_unique<std::atomic<double>[]>(static_cast<std::size_t>(std::max(slots, 1)));
}

Result<ResolvedLane> paramLane(host::Instance& in, const std::string& param,
                               std::map<host::Instance*, json::Value>& schemas) {
    ResolvedLane r;
    const auto list = in.params();
    // The one resolver (session-model "Plug-in parameter references"); a
    // stored ambiguous name binds its first match, as it always did.
    json::Value* described = nullptr;
    if (in.info().semantic) {
        auto it = schemas.find(&in);
        if (it == schemas.end()) {
            auto schema = in.semanticSchema();
            it = schemas.emplace(&in, schema ? std::move(*schema) : json::Value()).first;
        }
        described = &it->second;
    }
    auto ref = resolveParam(list, described, param, in.info().name, Ambiguity::First);
    if (!ref)
        return Error("engine.automation", ref.error().message, {},
                     "choose a writable parameter from fx.describe or remove the obsolete "
                     "envelope with env.remove");
    if (ref->semantic) {
        auto d = params::fromDescription(ref->canonical, *ref->semantic);
        if (!d) return std::move(d).error();
        if ((*d)->spec.flags & params::kReadonly)
            return Error("engine.automation", param + " is read-only", {},
                         "choose a writable parameter from fx.describe or remove the obsolete "
                         "envelope with env.remove");
        if (std::none_of(list.begin(), list.end(),
                         [&](const auto& info) { return info.id == (*d)->spec.id; }))
            return Error("engine.automation", param + " is absent from the current parameter list",
                         {},
                         "choose a writable parameter from fx.describe or remove the obsolete "
                         "envelope with env.remove");
        r.lane.clapId = (*d)->spec.id;
        r.lane.spec = std::shared_ptr<const params::DescribedParam>(std::move(*d));
        return r;
    }
    const host::ParamInfo& pi = *ref->info;
    if (pi.flags & CLAP_PARAM_IS_READONLY)
        return Error("engine.automation", param + " is read-only", {},
                     "choose a writable parameter from fx.describe or remove the obsolete "
                     "envelope with env.remove");
    r.lane.clapId = pi.id;
    r.lo = pi.min;
    r.hi = pi.max;
    return r;
}

namespace {
// Parallel groups and compensated latency of one chain (stages prepared): a
// group's latency is its slowest branch's, the others delayed to match.
std::int64_t layoutChain(std::vector<Stage>& chain, bool allowParallel, std::size_t block) {
    std::int64_t total = 0;
    for (std::size_t k = 0; k < chain.size();) {
        std::size_t end = k + 1;
        if (allowParallel && !chain[k].pinned)
            while (end < chain.size() && chain[end].parallel && !chain[end].pinned) ++end;
        std::int64_t latency = 0;
        for (std::size_t j = k; j < end; ++j) latency = std::max(latency, compLatency(chain[j]));
        const bool grouped = end - k > 1;
        for (std::size_t j = k; j < end; ++j) {
            Stage& st = chain[j];
            st.before = total;
            st.group = grouped ? static_cast<int>(k) : -1;
            st.groupEnd = grouped && j + 1 == end;
            st.align.init(grouped ? latency - compLatency(st) : 0);
        }
        chain[k].groupIn.init(grouped ? block : 0);
        chain[k].groupOut.init(grouped ? block : 0);
        total += latency;
        k = end;
    }
    return total;
}

// Each node's stages, their plug-ins activated and latencies measured, its
// chains laid out and its buffers sized; then the record taps' buffers.
Status prepareStages(Plan& p, const Session& s) {
    const std::size_t block = p.block;
    // The main ports a stage hosts (ADR-0104): mono or stereo on each side
    // (an instrument has no input), or no audio at all for a notes-only
    // plug-in. Any other layout costs only its stage, never the plan: the
    // stage passes audio through, warned, as if the plug-in were missing.
    auto refuseLayout = [&](Stage& st) {
        host::Instance& in = *st.instance;
        const std::uint32_t ins = in.audioInputChannels(), outs = in.audioOutputChannels();
        const bool notesOnly = ins == 0 && outs == 0 && (in.acceptsNotes() || in.outputsNotes());
        if (notesOnly || (outs >= 1 && outs <= 2 && ins <= 2)) return false;
        p.warnings.push_back(st.fx.str() + ": engine.layout: " + in.info().name + " has " +
                             std::to_string(ins) + " main input and " + std::to_string(outs) +
                             " main output channels, and only mono or stereo main ports are "
                             "hosted; it passes audio through; choose a mono or stereo layout "
                             "of the plug-in, or replace it");
        if (in.active() && !in.processing()) in.deactivate();
        st.instance = nullptr;
        st.midiOnly = false;
        st.latency = 0;
        return true;
    };
    // A stage's plug-in: activated at the plan's rate and block.
    auto prepareInstance = [&](Stage& st) -> Status {
        {
            host::Instance& in = *st.instance;
            p.pool->service(st.fx);
            if (refuseLayout(st)) return {};
            // A plug-in without audio, only notes (an arpeggiator; ADR-0068):
            // it runs for the MIDI bus, the audio passes it, delayed by its
            // latency. Oversampling has nothing to resample.
            st.midiOnly = in.audioInputChannels() == 0 && in.audioOutputChannels() == 0 &&
                          (in.acceptsNotes() || in.outputsNotes());
            if (st.midiOnly) st.os = 1;
            const auto os = static_cast<std::uint32_t>(st.os);
            const bool keyChanged = in.sidechainActive() != (st.keyed && in.sidechainChannels());
            // Failed as the pool recorded it, or quarantined by an executor
            // since service() above (any time during this prepare: the fault
            // is sticky, so each step reads it again): never reactivated,
            // its latency the one remembered for its compensated dry.
            const auto failed = [&] {
                return p.pool->failure(st.fx) ||
                       in.processFault() != host::Instance::ProcessFault::None;
            };
            if (in.active() && !failed() &&
                (in.sampleRate() != p.rate * os || in.maxFrames() < block * os ||
                 (keyChanged && !in.processing())))
                in.deactivate();
            if (!in.active() && !failed()) {
                SUPPLE_TRY(in.setSidechainActive(st.keyed));
                // A quarantine landing during activation refuses it: the
                // stage passes through, as for a recorded failure.
                if (auto activated = in.activate(p.rate * os, 1, p.block * os);
                    !activated && !failed())
                    return activated;
            }
            if (refuseLayout(st)) return {};  // the widths a plug-in settled on
            st.keyChannels = std::min<std::uint32_t>(in.sidechainChannels(), 2);
            st.instrument = in.audioInputChannels() == 0 && !st.midiOnly;
            // One reading for the latency used and the latency remembered.
            const bool faulted = failed();
            if (faulted) {
                st.latency = p.pool->rememberedLatency(st.fx);
            } else if (os > 1) {
                // The resamplers' round trip (an instrument's output only its
                // downward half) plus the plug-in's own latency, at the high
                // rate, padded to a whole number of plan samples.
                st.osFilters.assign(4, {});
                for (auto& f : st.osFilters) f.prepare(st.os);
                const std::int64_t trip = st.osFilters[0].latency() * os;
                const std::int64_t high = in.latency() + (st.instrument ? trip / 2 : trip);
                const std::int64_t pad = (os - high % os) % os;
                st.osPad.init(pad);
                st.latency = (high + pad) / os;
                for (int c = 0; c < 2; ++c) {
                    zeroed(st.osIn[c], block * os);
                    zeroed(st.osOut[c], block * os);
                    zeroed(st.osKey[c], st.keyed ? block * os : 0);
                }
            } else {
                st.latency = in.latency();
            }
            if (in.active() && !faulted)
                p.pool->rememberLatency(st.fx, static_cast<std::uint32_t>(st.latency));
        }
        return {};
    };
    // One stage: its plug-in prepared, buffers sized.
    auto prepareStage = [&](Stage& st) -> Status {
        if (st.instance) SUPPLE_TRY(prepareInstance(st));
        if (const auto* failure = p.pool->failure(st.fx))
            p.warnings.push_back(st.fx.str() + ": " + failure->code + ": " + failure->message +
                                 "; compensated pass-through; use fx.restart");
        st.dry.init(st.latency);
        st.out.init(block);
        st.key.init(st.keyed ? block : 0);
        if (st.instance && st.instance->acceptsNotes()) {
            reservedVoices(st.voices, 4096);
            reservedVoices(st.pendingVoices, 4096);
        }
        // A note-output plug-in's events feed the MIDI bus (ADR-0068).
        sizedOutputs(st.outStorage,
                     st.instance && st.instance->outputsNotes() ? kBusOutputEvents : 256);
        st.outEvents.storage = st.outStorage;
        return {};
    };
    p.processedInputs.clear();
    for (Node& n : p.nodes) {
        for (Stage& st : n.rackStages) SUPPLE_TRY(prepareStage(st));
        for (Stage& st : n.inputChain) SUPPLE_TRY(prepareStage(st));
        n.inputLatency = layoutChain(n.inputChain, true, block);
        n.inputBuf.init(n.inputChain.empty() ? 0 : block);
        if (!n.inputChain.empty() && !n.recordInputs.empty())
            p.processedInputs.push_back(
                {n.id, {n.inputBuf.l.data(), n.inputBuf.r.data()}, n.inputLatency});
        for (TakeChain& tc : n.takeChains) {
            int stageIndex = 0;
            for (Stage& st : tc.chain) {
                SUPPLE_TRY(prepareStage(st));
                if (tc.noteTarget < 0 && st.instance && st.instance->acceptsNotes())
                    tc.noteTarget = stageIndex;
                ++stageIndex;
            }
            tc.latency = layoutChain(tc.chain, true, block);
            tc.buf.init(block);
        }
        // Clip chains run the node's launch lead ahead, each delayed back by
        // the rest (ADR-0097, amended 2026-11-20).
        n.launchLead = 0;
        for (const TakeChain& tc : n.takeChains)
            if (tc.clipChain) n.launchLead = std::max(n.launchLead, tc.latency);
        for (TakeChain& tc : n.takeChains)
            if (tc.clipChain) {
                tc.delay.init(static_cast<std::size_t>(n.launchLead - tc.latency));
                tc.delayAt = 0;
            }
        int stageIndex = 0;
        for (Stage& st : n.chain) {
            SUPPLE_TRY(prepareStage(st));
            if (n.noteTarget < 0 && st.instance && st.instance->acceptsNotes())
                n.noteTarget = stageIndex;
            if (n.midiBusOn && st.instance && st.instance->outputsNotes()) {
                st.busPart = static_cast<int>(n.midiBusStages.size());
                n.midiBusStages.push_back(stageIndex);
            }
            // Auxiliary outputs as far as the plug-in has them (ADR-0021).
            const std::size_t auxOuts = st.instance ? st.instance->auxOutputChannels() : 0;
            if (st.auxOutPin.size() > auxOuts) st.auxOutPin.resize(auxOuts);
            while (!st.auxOutPin.empty() && st.auxOutPin.back() < 0) st.auxOutPin.pop_back();
            st.auxOut.resize(st.auxOutPin.size());
            for (auto& buffer : st.auxOut) zeroed(buffer, block);
            st.auxOutPtr.clear();
            for (auto& buffer : st.auxOut) st.auxOutPtr.push_back(buffer.data());
            st.chanDelay.clear();
            if (st.pinned || n.auxCount > 0) {
                st.chanDelay.resize(static_cast<std::size_t>(2 + n.auxCount));
                for (MonoDelay& d : st.chanDelay) d.init(st.latency);
                st.pinBuf.init(block);
            }
            ++stageIndex;
        }
        n.latChain = n.freeze ? time::samplesAt(
                                    double(n.freeze->latencyFrames) / s.project->sampleRate, p.rate)
                              : layoutChain(n.chain, n.auxCount == 0, block);
        if (n.rack) prepareRackLatencies(n, s);
        n.aux.resize(static_cast<std::size_t>(n.auxCount));
        for (auto& buffer : n.aux) zeroed(buffer, block);
        n.sum.init(block);
        n.preFx.init(block);
        if (n.recordRack)
            p.processedInputs.push_back(
                {n.id, {n.preFx.l.data(), n.preFx.r.data()}, n.inputLatency});
        n.preFader.init(block);
        n.post.init(block);
        n.items.init(n.postItems ? block : 0);
        n.mix.init(n.postItems ? block : 0);
        if (!n.vcas.empty()) zeroed(n.auxPostGain, block);
        if (n.postKeyed) n.postKey.init(block);
    }
    for (RecordTap& tap : p.recordTaps) tap.pulled.init(block);
    return okStatus();
}

// Parameter topology may have changed during main-thread servicing or
// activation. Resolve from model points now, without touching a live plan.
void prepareLanes(Plan& p, const Session& s) {
    std::map<host::Instance*, json::Value> schemas;
    const auto laneOrigin = time::samplesAt(p.startSeconds, p.rate);
    for (Node& node : p.nodes)
        forEachStage(node, [&](Stage& st) {
            st.lanes.clear();
            if (!st.instance || st.instance->processFault() != host::Instance::ProcessFault::None)
                return;
            // On a clip's take FX its lanes are in clip time (ADR-0097,
            // amended 2026-11-20, C2): beats on a MIDI clip, seconds on an
            // audio one, from the clip's start.
            const model::Clip* clipOf = nullptr;
            for (const TakeChain& tc : node.takeChains)
                if (tc.clipChain && &st >= tc.chain.data() &&
                    &st < tc.chain.data() + tc.chain.size())
                    clipOf = s.clips.find(tc.item);
            for (const auto& entry : s.envelopes) {
                const auto& env = *entry.value;
                if (env.target.object != st.fx || !env.active) continue;
                // (Clip time takes no automation items: they sit on the timeline.)
                auto points = clipOf ? env.points : model::effectivePoints(s, entry.id);
                if (points.empty()) continue;
                auto resolved = paramLane(*st.instance, env.target.param, schemas);
                if (!resolved) {
                    p.warnings.push_back(st.fx.str() + ": orphaned automation parameter " +
                                         env.target.param + ": " + resolved.error().message);
                    continue;
                }
                if (p.pool->automationCleared(st.fx, resolved->lane.clapId)) {
                    p.warnings.push_back(st.fx.str() + ": automation cleared for parameter " +
                                         env.target.param +
                                         "; envelope retained until rescan/reload");
                    continue;
                }
                for (const auto& pt : points) {
                    const double sec = env.timebase == model::Timebase::Time
                                           ? pt.pos
                                           : s.timeMap->secondsAt(pt.pos);
                    std::int64_t at = time::samplesAt(sec, p.rate) - laneOrigin;
                    if (clipOf && clipOf->kind == model::ClipKind::Midi)
                        at = std::llround((env.timebase == model::Timebase::Time
                                               ? s.timeMap->beatAt(pt.pos)
                                               : pt.pos) *
                                          kClipBeatTicks);
                    else if (clipOf)
                        at = time::samplesAt(sec, p.rate);
                    resolved->lane.curve.points.push_back(
                        {at, resolved->toLaneDomain(pt.value), pt.shape, pt.tension});
                }
                resolved->lane.clipTime = clipOf != nullptr;
                if (!resolved->lane.spec && st.instance->paramsNormalized() &&
                    !toNormalizedDomain(*st.instance, resolved->lane)) {
                    p.warnings.push_back(st.fx.str() + ": " + env.target.param +
                                         " cannot be automated by this plugin");
                    continue;
                }
                // Plain plug-ins also remember the last value after a lane
                // goes away. A private audition must know when it cannot
                // safely capture the current opaque state as a base.
                p.pool->noteAutomation(st.fx, resolved->lane.clapId, env.target.param);
                resolved->lane.envelope = entry.id;
                resolved->lane.writes =
                    !clipOf && p.gestureHolds &&
                    (env.mode == model::EnvMode::Touch || env.mode == model::EnvMode::Latch ||
                     env.mode == model::EnvMode::LatchPreview || env.mode == model::EnvMode::Write);
                resolved->lane.latches = env.mode != model::EnvMode::Touch;
                st.lanes.push_back(std::move(resolved->lane));
            }
        });
    bindModulation(p, schemas);
}

// Whether `in` waits for a restart it asked for (`restartingNow`: the
// pool's restarting instances, sorted).
bool awaitsRestart(const std::vector<const host::Instance*>& restartingNow,
                   const host::Instance* in) {
    return std::binary_search(restartingNow.begin(), restartingNow.end(), in);
}

// Whether an executor may run `in`: active, not quarantined, and not waiting
// for a restart it asked for.
bool instanceRunnable(const host::Instance* in,
                      const std::vector<const host::Instance*>& restartingNow) {
    return in && in->active() && in->processFault() == host::Instance::ProcessFault::None &&
           !awaitsRestart(restartingNow, in);
}

// Each input constraint joins a source tap to a destination stage. Aux
// channels leave after the chain even when the main pair uses a pre-FX tap.
void solveLatencies(Plan& p) {
    const std::size_t block = p.block;
    for (auto& edge : p.edges) {
        const auto& source = p.nodes[edge.from];
        if (edge.rackOut >= 0)
            edge.rackLatency = source.rack->outLatencies[static_cast<std::size_t>(edge.rackOut)];
        else if (edge.rackNotes >= 0)
            edge.rackLatency =
                source.rack->notesOut[static_cast<std::size_t>(edge.rackNotes)].latency;
        else
            continue;
        edge.rackPadding = std::max<std::int64_t>(0, source.latChain - edge.rackLatency);
    }
    for (ModEdge& me : p.modEdges)
        if (me.modOut >= 0)
            me.tap = p.nodes[me.from].rack->modOutLatencies[static_cast<std::size_t>(me.modOut)];
    auto inputs = [&](std::size_t target, auto&& visit) {
        Node& n = p.nodes[target];
        for (std::size_t ei : n.in) {
            Edge& e = p.edges[ei];
            const Node& source = p.nodes[e.from];
            const auto before = e.stage < 0 ? 0 : n.chain[static_cast<std::size_t>(e.stage)].before;
            if (!e.auxOnly) visit(e.from, edgeTapOffset(source, e), before, e.delay);
            if (e.stage < 0)
                for (auto& link : e.auxLinks)
                    visit(e.from, tapOffset(source, link.from >= 2 ? model::Tap::PostFader : e.tap),
                          0, link.delay);
        }
        // A modulation edge, as a sidechain into its target stage (ADR-0096):
        // a chain stage's latency ahead of it; the input chain is outside
        // compensation; a mixer target follows the whole chain and reads one
        // grid interval ahead for its interpolation, so its value arrives
        // that much earlier. A frozen track's FX (no stage: the print plays)
        // is outside compensation too.
        // A take-chain stage (ADR-0096 M5) runs ahead of the track by its
        // chain's lead (an item's latency, a clip's launch lead), less its
        // place in the chain, from where the items play: negative for a
        // channel's items and clips, possibly positive for a master's items.
        // A take the plan does not play is outside compensation.
        for (std::size_t mi : n.modIn) {
            ModEdge& me = p.modEdges[mi];
            std::int64_t before = 0;
            if (me.stage >= 0) {
                before = n.chain[static_cast<std::size_t>(me.stage)].before;
            } else if (me.takeChain >= 0) {
                const TakeChain& tc = n.takeChains[static_cast<std::size_t>(me.takeChain)];
                const std::int64_t lead = tc.clipChain ? n.launchLead : tc.latency;
                before = (n.postItems ? n.latChain : 0) +
                         tc.chain[static_cast<std::size_t>(me.takeStage)].before - lead;
            } else if (me.inputStage < 0 && me.target.object.kind != Kind::Fx) {
                before = n.latChain - std::int64_t{kAutomationStep};
            }
            visit(me.from, me.tap, before, me.delay);
        }
    };
    // Retain the forward arrivals as diagnostics and the main output's startup
    // anchor. Actual source timing and edge padding come from the reverse solve.
    for (std::size_t i = 0; i < p.nodes.size(); ++i) {
        Node& n = p.nodes[i];
        n.latIn = 0;
        inputs(i, [&](std::size_t from, std::int64_t tap, std::int64_t before, auto&) {
            n.latIn = std::max(n.latIn, p.nodes[from].latIn + tap - before);
        });
        n.timelineShift = INT64_MAX;
    }
    // The anchors: the main master and every master the device plays
    // (ADR-0056). They share one output latency, the largest of theirs, so
    // their outputs reach the device in step; with only the main master this
    // is its own latency, as before.
    std::vector<std::size_t> anchors{p.mainMaster};
    for (const OutputTap& o : p.outputs)
        if (std::find(anchors.begin(), anchors.end(), o.node) == anchors.end())
            anchors.push_back(o.node);
    p.outputLatency = 0;
    for (std::size_t a : anchors)
        p.outputLatency = std::max(p.outputLatency, p.nodes[a].latIn + p.nodes[a].latChain);
    for (std::size_t a : anchors) p.nodes[a].timelineShift = p.outputLatency - p.nodes[a].latChain;
    // ADR-0051: S = outputLatency - downstreamLatency. Schedule every source
    // as late as its downstream paths permit, leaving padding only at splits.
    // Classification/monitoring never enters this solve. The main master is
    // the same anchor in offline and realtime plans (also for selected taps).
    for (std::size_t i = p.nodes.size(); i-- > 0;) {
        const Node& n = p.nodes[i];
        if (n.timelineShift == INT64_MAX) continue;
        inputs(i, [&](std::size_t from, std::int64_t tap, std::int64_t before, auto&) {
            auto& shift = p.nodes[from].timelineShift;
            shift = std::min(shift, n.timelineShift + before - tap);
        });
    }
    for (std::size_t i = 0; i < p.nodes.size(); ++i) {
        Node& n = p.nodes[i];
        // Nodes not upstream of main follow their already scheduled sources;
        // an unused master must not constrain the audible monitoring path.
        if (n.timelineShift == INT64_MAX) {
            n.timelineShift = n.latIn;
            inputs(i, [&](std::size_t from, std::int64_t tap, std::int64_t before, auto&) {
                n.timelineShift =
                    std::max(n.timelineShift, p.nodes[from].timelineShift + tap - before);
            });
        }
        assert(n.timelineShift >= n.latIn);
        inputs(i, [&](std::size_t from, std::int64_t tap, std::int64_t before, auto& line) {
            const auto delay = n.timelineShift + before - p.nodes[from].timelineShift - tap;
            assert(delay >= 0);
            line.init(delay);
        });
        for (std::size_t ei : n.in) {
            Edge& e = p.edges[ei];
            if (e.rackPadding) e.delay.init(e.delay.length + e.rackPadding);
            if (e.encode || e.rackSend) e.encoded.init(block);
            zeroed(e.auxTmp, e.auxLinks.empty() ? 0 : block);
        }
    }
    // A route into a take the plan does not play holds no delay (ADR-0096
    // M5): it sends nothing, and its edge only orders the nodes.
    for (ModEdge& me : p.modEdges)
        if (me.unplayed) me.delay.init(0);
    // A key route from one output master into another's path can pull the
    // first one earlier than the others (ADR-0056).
    for (const OutputTap& o : p.outputs) {
        const Node& m = p.nodes[o.node];
        if (const auto early = p.outputLatency - m.timelineShift - m.latChain; early > 0)
            p.warnings.push_back(m.id.str() + " reaches the device " + std::to_string(early) +
                                 " samples early: a key route from it feeds another master's "
                                 "path");
    }
}

// Automation lines up with the signal where it is applied: the fader sees
// the track's input and chain latency, a route's gain its target's input.
void alignAutomation(Plan& p) {
    for (Node& n : p.nodes) {
        const std::int64_t at = n.timelineShift + n.latChain;
        // Items play at the input on channels, after the chain on masters.
        n.itemShift = n.postItems ? at : n.timelineShift;
        for (Automation* a : {&n.autoVolume, &n.autoPan, &n.autoWidth, &n.autoPanLeft,
                              &n.autoPanRight, &n.autoPanBoost, &n.autoMute})
            a->shift(at);
        n.vcas.shift(at);
        for (std::size_t ei : n.in) {
            Edge& e = p.edges[ei];
            // A rack send's controls act at the rack, on its Out (ADR-0075).
            auto shift = e.rackSend ? p.nodes[e.from].timelineShift + e.rackLatency
                         : e.encode
                             ? (p.nodes[e.from].timelineShift + tapOffset(p.nodes[e.from], e.tap))
                             : n.timelineShift;
            if (e.stage >= 0) shift += n.chain[static_cast<std::size_t>(e.stage)].before;
            for (Automation* a :
                 {&e.autoVolume, &e.autoPan, &e.autoMute, &e.stripVolume, &e.stripWidth,
                  &e.stripPanLeft, &e.stripPanRight, &e.stripPanBoost, &e.stripPan, &e.stripMute})
                a->shift(shift);
            e.vcas.shift(shift);
        }
        // A plugin's parameters: its input is the track's, delayed by the
        // stages before it.
        for (Stage& st : n.chain) {
            st.inputLatency = n.timelineShift + st.before;
            for (ParamLane& ln : st.lanes) ln.curve.shift(st.inputLatency);
        }
        // A take chain's output lines up with the track's input; its stages
        // run its latency ahead of it.
        for (TakeChain& tc : n.takeChains) {
            // (A clip chain's are from the clip's start, as heard.)
            if (!tc.clipChain)
                for (Automation* a : {&tc.volume, &tc.pan, &tc.mute}) a->shift(n.itemShift);
            const std::int64_t ahead = n.itemShift - (tc.clipChain ? n.launchLead : tc.latency);
            for (Stage& st : tc.chain) {
                st.inputLatency = ahead + st.before;
                for (ParamLane& ln : st.lanes)
                    if (!ln.clipTime) ln.curve.shift(st.inputLatency);
            }
        }
    }
}

// Take chains: the item's span, gain, pan and fades (applied after the chain).
void prepareTakeSpans(Plan& p, const Session& s) {
    for (Node& n : p.nodes)
        for (TakeChain& tc : n.takeChains) {
            if (tc.clipChain) continue;  // compileClipPlayers: the clip's gain and pan
            const model::Item& it = *s.items.find(tc.item);
            const model::Take& take = *s.takes.find(tc.take);
            const model::ItemSpan span = model::itemSpan(s, it);
            const std::int64_t origin = time::samplesAt(p.startSeconds, p.rate);
            tc.start = time::samplesAt(span.startSec, p.rate) - origin + n.itemShift;
            tc.end = time::samplesAt(span.endSec, p.rate) - origin + n.itemShift;
            const double g =
                dbToGain(it.gainDb) * dbToGain(take.gainDb) * (take.phaseInvert ? -1.0 : 1.0);
            const auto [pl, pr] = balanceSides(take.pan / 100.0);  // ADR-0066 §4
            tc.gainL = g * pl;
            tc.gainR = g * pr;
            tc.fadeIn = time::samplesAt(it.fadeIn.length, p.rate);
            tc.fadeOut = time::samplesAt(it.fadeOut.length, p.rate);
            tc.fadeInShape = it.fadeIn.shape;
            tc.fadeOutShape = it.fadeOut.shape;
            tc.fadeInCurve = it.fadeIn.curve;
            tc.fadeOutCurve = it.fadeOut.curve;
        }
}

// Frozen preparation is localized here so a prepared-source service can own it later.
// Audio items and events share the track input's solved timeline shift.
Status prepareItemAudio(Plan& p, const Session& s) {
    for (Node& n : p.nodes) {
        if (n.freeze) {
            const auto* source = s.media.find(n.freeze->source);
            if (!source)
                return Error("freeze.media_missing", "frozen source is missing", "/track",
                             "restore the frozen media or use track.unfreeze");
            std::filesystem::path path = source->path;
            if (path.is_relative()) {
                const auto inMedia = p.projectDir / s.project->mediaDir / path;
                path = std::filesystem::exists(inMedia) ? inMedia : p.projectDir / path;
            }
            auto data = p.media->get(path, p.rate, {}, source->hash);
            if (!data) return data.error();
            if ((*data)->truncated || (*data)->channelCount() != std::size_t(2 + n.auxCount))
                return Error("freeze.media_missing",
                             "frozen media is truncated or has wrong channels", "/track",
                             "restore the frozen media or use track.unfreeze");
            n.frozenAudio = *data;
            continue;
        }
        for (const auto& e : s.items) {
            const model::Item& it = *e.value;
            if (it.track != n.id || it.mute || !it.activeTake || n.dropItems) continue;
            const model::Take* take = s.takes.find(*it.activeTake);
            if (!take || !take->source || take->source->kind != Kind::Media) continue;
            const model::MediaSource* src = s.media.find(*take->source);
            if (!src) continue;
            std::filesystem::path path = src->path;
            if (path.is_relative()) {
                const auto inMedia = p.projectDir / s.project->mediaDir / path;
                path = std::filesystem::exists(inMedia) ? inMedia : p.projectDir / path;
            }
            // The take's playback variant (session-model §1.5): resample
            // (varispeed, the pitch follows the rate) or a pitch-preserving
            // stretch. Built and kept once per combination (engine.md §4).
            MediaVariant variant;
            variant.playrate = take->playrate > 0.0 ? take->playrate : 1.0;
            variant.pitch = take->pitch;
            variant.preservePitch = take->preservePitch;
            variant.pitchMode = take->pitchMode;
            const auto& prepared = p.preparedSources;
            const auto found = prepared ? prepared->takes.find(*it.activeTake)
                                        : std::map<Id, PreparedSource>::const_iterator{};
            if (!prepared || found == prepared->takes.end() || !found->second.data) {
                p.warnings.push_back(
                    e.id.str() + ": " +
                    (prepared && found != prepared->takes.end() && found->second.error
                         ? found->second.error->message
                         : "source audio is not prepared"));
                continue;
            }
            const auto& data = found->second;
            // A resample cannot shift the pitch on its own; the stretch mode
            // can (the pitch follows the rate instead without one).
            if (!variant.stretch() && take->preservePitch && take->pitch != 0.0)
                p.warnings.push_back(e.id.str() + ": pitch " + std::to_string(take->pitch) +
                                     " st needs pitch_mode \"signalsmith\"; it is ignored and "
                                     "the take is resampled");
            if (!take->stretchMarkers.empty() && !data.itemLocal)
                p.warnings.push_back(e.id.str() +
                                     ": unsupported or invalid warp; scalar playback is active");
            const model::ItemSpan span = model::itemSpan(s, it);
            const std::int64_t origin = time::samplesAt(p.startSeconds, p.rate);
            Clip c;
            c.item = e.id;
            c.take = *it.activeTake;
            c.deviceShift = n.itemShift;
            c.data = data.data;
            c.start = time::samplesAt(span.startSec, p.rate) - origin + n.itemShift;
            c.length =
                time::samplesAt(span.endSec, p.rate) - time::samplesAt(span.startSec, p.rate);
            // The item's source offset is in source seconds; the variant is
            // read one frame per timeline sample, so `speed()` source seconds
            // pass per timeline second.
            c.offset =
                data.itemLocal ? 0 : time::samplesAt(take->startOffset, p.rate / variant.speed());
            c.loop = it.loop;
            c.mode = take->channelMode;
            const double g =
                dbToGain(it.gainDb) * dbToGain(take->gainDb) * (take->phaseInvert ? -1.0 : 1.0);
            const auto [pl, pr] = balanceSides(take->pan / 100.0);  // ADR-0066 §4
            c.gainL = g * pl;
            c.gainR = g * pr;
            c.fadeIn = time::samplesAt(it.fadeIn.length, p.rate);
            c.fadeOut = time::samplesAt(it.fadeOut.length, p.rate);
            c.fadeInShape = it.fadeIn.shape;
            c.fadeOutShape = it.fadeOut.shape;
            c.fadeInCurve = it.fadeIn.curve;
            c.fadeOutCurve = it.fadeOut.curve;
            for (std::size_t k = 0; k < n.takeChains.size(); ++k) {
                if (n.takeChains[k].item != e.id) continue;
                // Through its take chain: the raw source; gain, pan and fades after it.
                c.takeChain = static_cast<int>(k);
                c.gainL = c.gainR = 1.0;
                c.fadeIn = c.fadeOut = 0;
                n.takeChains[k].clip = static_cast<int>(n.clips.size());
            }
            n.clips.push_back(std::move(c));
        }
    }
    return okStatus();
}

// Events, shifted by each track's solved timeline shift so its own notes stay
// aligned with what arrives from upstream.
void prepareEvents(Plan& p, const Session& s) {
    const std::size_t block = p.block;
    for (Node& n : p.nodes) {
        if (n.rack) {
            prepareRack(p, n, s);
            continue;
        }
        // A MIDI take whose chain holds an instrument plays it there, not on the track's.
        std::vector<Id> ownInstrument;
        for (TakeChain& tc : n.takeChains) {
            if (tc.noteTarget >= 0) {
                ownInstrument.push_back(tc.item);
                tc.events = trackEvents(s, n.id, p.startSeconds, p.rate,
                                        [&](Id item) { return item == tc.item; });
                // Its input runs the chain's latency ahead. (Notes before the
                // song's start are due at once at the first frame: the locate
                // there takes them, locateTakes and rateEvents.)
                for (auto& ev : tc.events) ev.sample += n.itemShift - tc.latency;
            }
            // Reserve every block's events (processing never allocates): notes
            // and their releases for its instrument, parameter automation.
            for (std::size_t k = 0; k < tc.chain.size(); ++k) {
                Stage& st = tc.chain[k];
                std::size_t need = 1;
                if (static_cast<int>(k) == tc.noteTarget)
                    need +=
                        std::min<std::size_t>(tc.events.size(), 4 * block) + st.voices.capacity();
                for (const ParamLane& ln : st.lanes)
                    need += block / kAutomationStep + 2 + ln.curve.points.size();
                need += st.modEvents;  // its modulation (ADR-0096 M5, R2)
                st.blockEvents.reserve(need);
            }
        }
        n.events = trackEvents(s, n.id, p.startSeconds, p.rate);
        // Sends hear every MIDI item, including takes with instruments. Those
        // takes still play only their own instruments on this strip.
        for (auto& timed : n.events) {
            const bool own = std::any_of(ownInstrument.begin(), ownInstrument.end(),
                                         [&](Id id) { return id.n == timed.origin.item; });
            if (!own) continue;
            if (timed.event.noteId >= 0) {
                const auto id = static_cast<std::size_t>(timed.event.noteId);
                if (n.midiTakeSources.size() <= id) n.midiTakeSources.resize(id + 1);
                n.midiTakeSources[id] = true;
                timed.turned = false;  // its own take instrument binds the changes
            } else
                timed.event.noteId = -2;  // local take controller; sends still carry it
        }
        for (auto& ev : n.events) ev.sample += n.timelineShift;
        if (p.clipPlayers) compileClipPlayers(p, n, s);  // the clip launcher (ADR-0097)
        // A clip chain's instrument takes the clip's notes (clipChainMidi):
        // a block's window on each side of a loop fold, and what it held.
        for (TakeChain& tc : n.takeChains)
            if (tc.clipChain && tc.player >= 0 && tc.noteTarget >= 0) {
                Stage& st = tc.chain[static_cast<std::size_t>(tc.noteTarget)];
                st.blockEvents.reserve(st.blockEvents.capacity() + 2 * n.clipWindow +
                                       st.voices.capacity() + 2);
            }
        // Reserve the most events any block-long window holds (events are
        // sorted; after a seek, blocks start anywhere), so processBlock never
        // allocates.
        std::size_t windowMax = 0;
        for (std::size_t a = 0, b = 0; a < n.events.size(); ++a) {
            if (b < a) b = a;
            while (b < n.events.size() &&
                   n.events[b].sample < n.events[a].sample + static_cast<std::int64_t>(block) *
                                                                 (p.rateEnabled ? 4 : 1))
                ++b;
            windowMax = std::max(windowMax, b - a);
        }
        // Automation events: the grid plus the most points in a block window.
        const auto laneEvents = [&](const Stage& st) {
            std::size_t lanes = 0;
            for (const ParamLane& ln : st.lanes) {
                std::size_t pts = 0;
                for (std::size_t a = 0, b = 0; a < ln.curve.points.size(); ++a) {
                    if (b < a) b = a;
                    while (b < ln.curve.points.size() &&
                           ln.curve.points[b].sample <
                               ln.curve.points[a].sample + static_cast<std::int64_t>(block))
                        ++b;
                    pts = std::max(pts, b - a);
                }
                lanes += block / kAutomationStep + 2 + pts;
            }
            return lanes;
        };
        // Input FX take automation and modulation only (they hear no notes).
        for (Stage& st : n.inputChain) st.blockEvents.reserve(laneEvents(st) + st.modEvents);
        for (Stage& st : n.chain) {
            const std::size_t lanes = laneEvents(st) + st.modEvents;
            const bool noteTarget =
                n.noteTarget >= 0 && &st == &n.chain[static_cast<std::size_t>(n.noteTarget)];
            const std::size_t notes =
                noteTarget ? st.voices.capacity() : 0;  // releases at a wrap or route edit
            const std::size_t live = noteTarget && n.midiIn ? kMaxMidiInputEvents : 0;
            st.blockEvents.reserve(windowMax + n.clipWindow + 1 + lanes + notes + live);
        }
    }
}

// Clips past the memory budget (ADR-0097 "Memory"): named once.
void warnSkippedClips(Plan& p) {
    if (p.preparedSources && !p.preparedSources->clipsSkipped.empty()) {
        std::string names;
        for (const Id id : p.preparedSources->clipsSkipped)
            names += (names.empty() ? "" : ", ") + id.str();
        p.warnings.push_back("launch.memory: " + names +
                             " do not fit in the audio memory budget beside the arrangement and "
                             "cannot be launched; use shorter audio or fewer distinct files");
    }
}

// Only the matching generated instrument understands these offsets. A
// parameter with the same key can have a different name, range or meaning.
TurnParams polyKnobs(const Session& s, Stage* target) {
    if (!target || !target->instance) return {};
    const auto* fx = s.fx.find(target->fx);
    auto& in = *target->instance;
    if (!fx || !isMusicInstrument(fx->plugin) || in.info().id != fx->plugin.id ||
        !in.info().semantic)
        return {};
    const auto schema = in.semanticSchema();
    return schema ? turnParams(*schema, in.params()) : TurnParams{};
}

// Bind once per source row per target. Loop passes may share amounts but
// have distinct compiled note ids, then distinct running ids on the player.
void bindTurns(Plan& p, const Session& s, std::vector<Stage>& chain, int first, bool bus, Id owner,
               const std::vector<TimedEvent>& events, std::size_t count) {
    struct Strike {
        const midi::Note* note;
        std::size_t id;
    };
    std::vector<Strike> strikes;
    std::set<midi::Knob> missing;
    for (const auto& timed : events) {
        if (!timed.turned) continue;
        const auto* source =
            s.midi.find({Kind::Midi, static_cast<std::uint32_t>(timed.origin.source)});
        const auto& note = source->sequence.notes[timed.sourceRow - 1];
        strikes.push_back({&note, static_cast<std::size_t>(timed.event.noteId)});
        for (const auto& t : note.turns) missing.insert(*t.knob);
    }
    if (strikes.empty()) return;
    // A layer on the bus can still hear the original strike, including
    // when the first instrument is bypassed. A MIDI effect's newly
    // generated notes are independent and carry no such reference.
    bool original = true;
    for (std::size_t i = 0; i < chain.size(); ++i) {
        if (!bus && static_cast<int>(i) != first) continue;
        auto& stage = chain[i];
        const auto knobs = polyKnobs(s, &stage);
        if (!stage.bypass && original) {
            for (const auto& [knob, param] : knobs) missing.erase(knob);
            if (bus && stage.busPart >= 0 && !stage.busMerge) original = false;
        }
        if (knobs.empty()) continue;
        std::map<const midi::Note*, NoteTurns::Span> rows;
        auto& turns = stage.turns;
        for (const auto& strike : strikes) {
            auto [row, newRow] = rows.try_emplace(strike.note);
            auto& span = row->second;
            if (newRow) {
                for (const auto& turn : strike.note->turns) {
                    auto match = knobs.find(*turn.knob);
                    if (match == knobs.end()) continue;
                    if (turns.notes.empty()) turns.notes.resize(count);
                    if (!span.count) span.first = static_cast<std::uint32_t>(turns.values.size());
                    ++span.count;
                    turns.values.push_back({match->second.id, turn.amount / (turn.knob->maximum -
                                                                             turn.knob->minimum)});
                }
            }
            if (span.count) turns.notes[strike.id] = span;
        }
        if (!turns.values.empty()) stage.blockEvents.reserve(host::Instance::kBridgeBlockEvents);
    }
    if (!missing.empty())
        p.warnings.push_back(owner.str() +
                             ": some note turns have no matching active instrument on the original "
                             "notes. Those turns stay on the notes but won't sound.");
}

// Immutable musical origins let adoption rebind compiled ids after a
// MIDI edit or time-map change. Build the lookup here, never scan a model on audio.
// A note's ordinal counts the earlier note-ons with its origin, port,
// channel and key (a keyless note's written key, so a mapping that sends
// two written keys to one renumbers nothing): the note-ons, sorted by that
// address and then by arrival, are numbered along each run. The work lists
// are reused.
void prepareNoteSources(Plan& p, const Session& s) {
    p.sourceNotes = s.midi;
    using Address = decltype(NoteSource{}.addressWithoutOrdinal());
    std::vector<std::pair<Address, std::uint32_t>> arrivals;  // address, index in `ons`
    std::vector<std::uint32_t> ons, ordinals;                 // note-on events, their ordinals
    auto sources = [&](Stage& st, const std::vector<TimedEvent>& events) {
        ons.clear();
        arrivals.clear();
        for (std::size_t i = 0; i < events.size(); ++i) {
            const auto& event = events[i].event;
            if (event.noteId < 0) continue;
            if (st.noteSources.size() <= static_cast<std::size_t>(event.noteId))
                st.noteSources.resize(static_cast<std::size_t>(event.noteId) + 1);
            if (event.kind != host::Event::Kind::NoteOn) continue;
            arrivals.push_back({std::tuple_cat(events[i].origin.address(),
                                               std::tuple{event.port, event.channel,
                                                          events[i].origin.addressKey(event.key)}),
                                static_cast<std::uint32_t>(ons.size())});
            ons.push_back(static_cast<std::uint32_t>(i));
        }
        std::sort(arrivals.begin(), arrivals.end());
        ordinals.assign(ons.size(), 0);
        for (std::size_t k = 1; k < arrivals.size(); ++k)
            if (arrivals[k].first == arrivals[k - 1].first)
                ordinals[arrivals[k].second] = ordinals[arrivals[k - 1].second] + 1;
        std::uint64_t lastId = 0;
        const model::MidiSource* last = nullptr;
        for (std::size_t k = 0; k < ons.size(); ++k) {
            const auto& timed = events[ons[k]];
            const auto& event = timed.event;
            NoteSource source;
            source.origin = timed.origin;
            source.start = timed.sample;
            source.port = event.port;
            source.channel = event.channel;
            source.key = event.key;
            source.ordinal = ordinals[k];
            if (timed.sourceRow) {
                if (lastId != timed.origin.source) {
                    lastId = timed.origin.source;
                    last = s.midi.find({Kind::Midi, static_cast<std::uint32_t>(lastId)});
                }
                if (last) source.written = &last->sequence.notes[timed.sourceRow - 1];
            }
            source.id = event.noteId;
            st.noteSources[static_cast<std::size_t>(event.noteId)] = source;
        }
        for (const auto& timed : events)
            if (timed.event.kind == host::Event::Kind::NoteOff && timed.event.noteId >= 0 &&
                static_cast<std::size_t>(timed.event.noteId) < st.noteSources.size())
                st.noteSources[static_cast<std::size_t>(timed.event.noteId)].end = timed.sample;
        for (const auto& source : st.noteSources)
            if (source.id >= 0) st.noteSourceIndex.push_back(source);
        std::sort(st.noteSourceIndex.begin(), st.noteSourceIndex.end(),
                  [](const NoteSource& a, const NoteSource& b) {
                      if (a.addressWithoutOrdinal() != b.addressWithoutOrdinal())
                          return a.addressWithoutOrdinal() < b.addressWithoutOrdinal();
                      if (a.written && b.written && *a.written != *b.written)
                          return midi::NoteLess{}(*a.written, *b.written);
                      if (!a.written != !b.written) return !a.written;
                      return a.ordinal < b.ordinal;
                  });
        // Precompute the second order needed for gate-only edits. On a
        // swap both orders can be merged linearly without a sort on audio.
        auto& sorted = st.noteSourceIndex;
        for (std::size_t first = 0, end = 0; first < sorted.size(); first = end) {
            end = first + 1;
            while (end < sorted.size() &&
                   sorted[first].addressWithoutOrdinal() == sorted[end].addressWithoutOrdinal())
                ++end;
            const auto n = end - first;
            if (n == 1) continue;
            for (auto k = first; k < end; ++k)
                st.noteSources[static_cast<std::size_t>(sorted[k].id)].unison = true;
            if (n > NoteSource::kUnisonLimit) continue;
            std::array<std::uint8_t, NoteSource::kUnisonLimit> order;
            for (std::size_t i = 0; i < n; ++i) order[i] = static_cast<std::uint8_t>(i);
            std::sort(
                order.begin(), order.begin() + static_cast<std::ptrdiff_t>(n), [&](auto i, auto j) {
                    const auto &a = sorted[first + i], &b = sorted[first + j];
                    return NoteSource::touchLess(a, b) || (i < j && !NoteSource::touchLess(b, a));
                });
            for (std::size_t i = 0; i < n; ++i) sorted[first + i].touchOrder = order[i];
        }
    };
    std::vector<TimedEvent> withClips;
    // A clip's notes continue the timeline's ids (compileClipPlayers). They
    // have no place in the song, so their sources span all of it:
    // releaseVoices never ends one as outside its span.
    auto addClip = [&](const ClipPlayer& pl, bool bind) {
        for (const ClipEvent& e : pl.events)
            if (e.event.noteId >= 0)
                withClips.push_back({e.event.kind == host::Event::Kind::NoteOn
                                         ? std::numeric_limits<std::int64_t>::min()
                                         : std::numeric_limits<std::int64_t>::max(),
                                     e.event, e.origin, e.sourceRow, bind && e.turned});
    };
    for (Node& node : p.nodes) {
        withClips = node.events;
        for (const ClipPlayer& pl : node.players)
            addClip(pl, pl.chain < 0 ||
                            node.takeChains[static_cast<std::size_t>(pl.chain)].noteTarget < 0);
        sources(node.midiStage, withClips);
        if (node.noteTarget >= 0) {  // the same events: the same sources
            Stage& target = node.chain[static_cast<std::size_t>(node.noteTarget)];
            target.noteSources = node.midiStage.noteSources;
            target.noteSourceIndex = node.midiStage.noteSourceIndex;
        }
        bindTurns(p, s, node.chain, node.noteTarget, node.midiBusOn, node.id, withClips,
                  node.midiStage.noteSources.size());
        for (TakeChain& tc : node.takeChains) {
            if (tc.noteTarget < 0) continue;
            Stage& target = tc.chain[static_cast<std::size_t>(tc.noteTarget)];
            if (tc.clipChain && tc.player >= 0) {
                // A clip's chain plays its player's notes: their sources too,
                // so a plan swap carries them (review round 86 H4).
                withClips = tc.events;
                addClip(node.players[static_cast<std::size_t>(tc.player)], true);
                sources(target, withClips);
                bindTurns(p, s, tc.chain, tc.noteTarget, false, tc.item, withClips,
                          target.noteSources.size());
            } else {
                sources(target, tc.events);
                bindTurns(p, s, tc.chain, tc.noteTarget, false, tc.item, tc.events,
                          target.noteSources.size());
            }
        }
    }
}

// The node graph for the worker pool: a node waits for its edges' sources.
// The executors' shares follow, and the frontier's edges.
void buildGraphs(Plan& p, const std::vector<const host::Instance*>& restartingNow) {
    const std::size_t block = p.block;
    std::vector<std::vector<std::uint32_t>> deps(p.nodes.size());
    for (std::size_t i = 0; i < p.nodes.size(); ++i)
        for (std::size_t e : p.nodes[i].in)
            deps[i].push_back(static_cast<std::uint32_t>(p.edges[e].from));
    for (std::size_t i = 0; i < p.nodes.size(); ++i)
        for (std::size_t me : p.nodes[i].modIn) {
            assert(p.nodes[p.modEdges[me].from].live == p.nodes[i].live);
            deps[i].push_back(static_cast<std::uint32_t>(p.modEdges[me].from));
        }
    p.graph = std::make_unique<TaskGraph>();
    p.graph->build(deps);
    // The executors' shares (ADR-0014). Live propagates downstream, so a
    // renderer node never depends on a live one.
    std::vector<std::uint32_t> task(p.nodes.size(), 0);
    // As p.instances: an inactive, quarantined or restarting instance runs on neither.
    auto runs = [&](const host::Instance* in) { return instanceRunnable(in, restartingNow); };
    for (std::size_t i = 0; i < p.nodes.size(); ++i) {
        (p.nodes[i].live ? p.liveNodes : p.rendererNodes).push_back(i);
        task[i] = static_cast<std::uint32_t>(
            (p.nodes[i].live ? p.liveNodes : p.rendererNodes).size() - 1);
        forEachStage(p.nodes[i], [&](const Stage& st) {
            if (runs(st.instance))
                (p.nodes[i].live ? p.liveInstances : p.rendererInstances).push_back(st.instance);
        });
        if (const auto& rack = p.nodes[i].rack)
            for (auto* in : rack->instances)
                (p.nodes[i].live ? p.liveModules : p.rendererModules).push_back(in);
    }
    std::vector<std::vector<std::uint32_t>> rdeps;
    for (std::size_t i : p.rendererNodes) {
        rdeps.emplace_back();
        for (std::uint32_t d : deps[i]) rdeps.back().push_back(task[d]);
    }
    p.rendererGraph = std::make_unique<TaskGraph>();
    p.rendererGraph->build(rdeps);
    std::vector<std::vector<std::uint32_t>> ldeps;
    for (std::size_t i : p.liveNodes) {
        ldeps.emplace_back();
        for (std::uint32_t d : deps[i])
            if (p.nodes[d].live) ldeps.back().push_back(task[d]);
    }
    p.liveGraph = std::make_unique<TaskGraph>();
    p.liveGraph->build(ldeps);
    // The live pool's Auto weights (LiveDemand) for the tasks its helpers
    // share, [0, serialFrom): one for each stage and rack module, and
    // kInstrument more for each runnable instrument, whose voices cost far
    // more than an effect (an instrument strip with two inserts weighs 32
    // with its task, so about five seed a helper before any measurement);
    // and how many of those tasks have a runnable isolated (bridged)
    // plug-in. `nodes` maps a task to its node (nullptr: the task is the
    // node). The callback runs p.graph without the renderer, p.liveGraph
    // with it; the renderer's pool ignores them.
    auto weigh = [&](TaskGraph& g, const std::vector<std::size_t>* nodes) {
        constexpr std::uint64_t kInstrument = 28;
        const std::uint32_t end = std::min(g.serialFrom, g.size());
        std::uint64_t weight = 0;
        g.prefixBridged = 0;
        for (std::uint32_t t = 0; t < end; ++t) {
            const Node& n = p.nodes[nodes ? (*nodes)[t] : t];
            bool bridged = false;
            forEachStage(n, [&](const Stage& st) {
                const bool runnable = st.instance && runs(st.instance);
                weight += 1 + (runnable && st.instrument ? kInstrument : 0);
                bridged = bridged || (runnable && st.instance->isolated());
            });
            if (n.rack) weight += n.rack->instances.size();
            if (bridged) ++g.prefixBridged;
        }
        g.prefixWeight = static_cast<std::uint32_t>(std::min<std::uint64_t>(weight, UINT32_MAX));
    };
    weigh(*p.graph, nullptr);
    weigh(*p.liveGraph, &p.liveNodes);
    for (auto* list : {&p.rendererInstances, &p.liveInstances}) {
        std::sort(list->begin(), list->end());
        list->erase(std::unique(list->begin(), list->end()), list->end());
    }
    for (auto* list : {&p.rendererModules, &p.liveModules}) std::sort(list->begin(), list->end());
    for (std::size_t i : p.liveNodes)
        for (std::size_t e : p.nodes[i].in)
            if (!p.nodes[p.edges[e].from].live) {
                p.edges[e].frontier = true;
                p.edges[e].ring = p.frontier.size();
                p.edges[e].frontierBuf.init(block);
                p.frontier.push_back(e);
            }
}

// The master playrate's clocks (rate-enabled plans): the margins its
// timelines keep, and every lane and clip reading them.
Status prepareRate(Plan& p) {
    std::vector<RatePoint> points;
    for (const auto& pt : p.rateEnvelope.points)
        points.push_back({double(pt.sample), pt.value, pt.shape, pt.tension});
    // Timeline items read through stretch converters (the pitch preserved),
    // as launched audio does: Plan::rateStretch, which a plan compiled at 1.0
    // keeps from a glide still under way (Engine::loadNow).
    const bool preserve = p.rateStretch;
    p.rateDeviceMargin = p.outputLatency + p.rateBackendLatency;
    for (const auto& node : p.nodes) {
        p.rateDeviceMargin = std::max(p.rateDeviceMargin, node.timelineShift + node.latChain);
        p.rateSourceBehind =
            std::max(p.rateSourceBehind, node.hasItems() ? node.itemShift : node.timelineShift);
        for (const auto& take : node.takeChains) {
            p.rateDeviceMargin = std::max(p.rateDeviceMargin, take.latency + node.itemShift);
            p.rateSourceAhead = std::max(p.rateSourceAhead, take.latency - node.itemShift);
            p.rateSourceBehind = std::max(p.rateSourceBehind, node.itemShift - take.latency);
        }
        forEachStage(node, [&](const Stage& stage) {
            p.rateDeviceMargin = std::max(p.rateDeviceMargin, std::abs(stage.inputLatency));
        });
    }
    // Keep four seconds of additional past/future headroom even in a
    // zero-latency graph, so inserting ordinary latent FX can inherit the
    // existing trajectory. Larger jumps use a prepared seek instead.
    const auto capacity = static_cast<std::size_t>(
        2 * (2 * p.rateDeviceMargin + p.block + static_cast<std::int64_t>(p.rate * 4.5) + 256));
    if (capacity > (1u << 24))
        return Error("playrate.budget", "source clock history exceeds the render budget", {},
                     "reduce plugin latency or render high-latency chains to audio");
    for (auto& timeline : p.timelines)
        timeline =
            std::make_unique<PlayrateTimeline>(capacity, p.masterPlayrate.rate, points,
                                               double(time::samplesAt(p.startSeconds, p.rate)));
    for (auto& node : p.nodes) {
        auto* timeline = p.timelines[node.live ? 1 : 0].get();
        for (Automation* lane :
             {&node.autoVolume, &node.autoPan, &node.autoWidth, &node.autoPanLeft,
              &node.autoPanRight, &node.autoPanBoost, &node.autoMute})
            lane->timeline = timeline;
        node.vcas.timeline(timeline);
        // A clip-time lane and a clip chain's take envelopes read the
        // clip position, their only clock (C2; S3).
        forEachStage(node, [&](Stage& st) {
            st.rateLive = node.live;
            for (auto& lane : st.lanes)
                if (!lane.clipTime) lane.curve.timeline = timeline;
        });
        for (auto& take : node.takeChains)
            if (!take.clipChain)
                for (Automation* lane : {&take.volume, &take.pan, &take.mute})
                    lane->timeline = timeline;
        // Use the actual readers. A tape or MIDI-only plan needs no extra
        // lead, and a launch may prime its switch from launchWarm ahead.
        for (auto& clip : node.clips) {
            clip.rateState =
                std::make_unique<RateClipState>(clip.data->channelCount(), p.rate, preserve);
            if (auto& reader = clip.rateState->stretch)
                p.rateHorizon = std::max<std::int64_t>(p.rateHorizon, reader->lookahead());
        }
        if (node.launchWarm > 0) {
            const auto& reader = node.launchReaders[0].state->stretch;
            p.rateHorizon = std::max(p.rateHorizon, node.launchWarm + reader->lookahead());
        }
    }
    p.rateCrossHorizon = p.rateHorizon;
    for (auto& edge : p.edges) {
        // Source-owned send envelopes use the source's executor clock;
        // unencoded key edges use their target's (same trajectory).
        auto* timeline = p.timelines[p.nodes[edge.from].live ? 1 : 0].get();
        for (Automation* lane : {&edge.autoVolume, &edge.autoPan, &edge.autoMute, &edge.stripVolume,
                                 &edge.stripWidth, &edge.stripPanLeft, &edge.stripPanRight,
                                 &edge.stripPanBoost, &edge.stripPan, &edge.stripMute})
            lane->timeline = timeline;
        edge.vcas.timeline(timeline);
    }
    return okStatus();
}

// Wet and bypass slots (ADR-0093), once every stage list is final.
void fillStageSlots(Plan& p) {
    MixSlots& mix = *p.mix;
    mix.stageFx.clear();
    for (Node& n : p.nodes) {
        n.stageSlot = static_cast<std::uint32_t>(mix.stageFx.size());
        forEachStage(n, [&](const Stage& st) { mix.stageFx.push_back(st.fx); });
    }
    // Lane holds (ADR-0061, amended): none until a write pass publishes them.
    mix.laneEnvelopes.clear();
    for (Node& n : p.nodes)
        forEachStage(n, [&](Stage& st) {
            st.laneSlot = static_cast<std::uint32_t>(mix.laneEnvelopes.size());
            for (const ParamLane& ln : st.lanes) mix.laneEnvelopes.push_back(ln.envelope);
        });
    for (auto& bank : mix.banks) {
        bank.stages.assign(mix.stageFx.size(), {});
        bank.lanes.assign(mix.laneEnvelopes.size(), {});
    }
    MixSlots::Bank& bank = mix.current();
    for (const Node& n : p.nodes) {
        std::size_t k = n.stageSlot;
        forEachStage(n, [&](const Stage& st) {
            bank.stages[k].wet = st.wet;
            bank.stages[k].bypass = st.bypass;
            ++k;
            for (std::size_t j = 0; j < st.lanes.size(); ++j) {
                bank.lanes[st.laneSlot + j].held = st.lanes[j].held;
                bank.lanes[st.laneSlot + j].releaseGen = 0;
            }
        });
    }
}
}  // namespace

// Activates instances, measures latencies, sizes buffers and delays.
Status prepare(Plan& p, const Session& s) {
    // Buffers come from retired plans where the engine keeps a pool, each
    // cleared as a new one would be (step 3 of the compile profile).
    BufferPool::Scope buffers(p.buffers);
    if (!p.preparedSources && p.media) {
        auto prepared = p.media->prepareSources(s, p.projectDir, p.rate);
        if (!prepared) return prepared.error();
        p.preparedSources = *prepared;
    }
    SUPPLE_TRY(prepareStages(p, s));
    prepareLanes(p, s);
    // Inactive, quarantined, or waiting for a restart it asked for: no
    // executor runs it (the executors stop it on adopting this plan), so
    // deactivation or restart can happen on the main thread.
    const std::vector<const host::Instance*> restartingNow =
        p.pool ? p.pool->restartingInstances() : std::vector<const host::Instance*>{};
    std::erase_if(p.instances, [&](auto* in) { return !instanceRunnable(in, restartingNow); });
    solveLatencies(p);
    alignAutomation(p);
    prepareTakeSpans(p, s);
    SUPPLE_TRY(prepareItemAudio(p, s));
    prepareEvents(p, s);
    warnSkippedClips(p);
    prepareNoteSources(p, s);
    SUPPLE_TRY(prepareRackMidi(p));
    for (Node& node : p.nodes) {
        std::size_t maxStageEvents = 0;
        forEachStage(node, [&](Stage& st) {
            st.sourceIds.reserve(st.blockEvents.capacity());
            if (!st.turns.notes.empty() && node.midiBusOn)
                st.turns.bus.reserve(st.blockEvents.capacity());
            maxStageEvents = std::max(maxStageEvents, st.blockEvents.capacity());
        });
        if (maxStageEvents > kEventSortInlineLimit) {
            const std::size_t target = std::min(maxStageEvents, kMaxEventSortScratch);
            if (node.midiSortScratch.capacity() < target) node.midiSortScratch.reserve(target);
        }
    }
    buildGraphs(p, restartingNow);
    if (p.rateEnabled) SUPPLE_TRY(prepareRate(p));
    fillStageSlots(p);
    return okStatus();
}

}  // namespace supple::engine::detail
