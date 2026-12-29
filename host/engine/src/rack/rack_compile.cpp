// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "rack/rack_compile.h"

#include <algorithm>
#include <bit>
#include <charconv>
#include <cmath>
#include <map>
#include <numeric>
#include <optional>
#include <set>
#include <tuple>

#include "commands/param_ref.h"
#include "midi/track_midi.h"
#include "playback/plan_compile.h"
#include "playback/plan_events.h"
#include "playback/plan_internal.h"
#include "rack/rack_listeners.h"
#include "rack/rack_pool.h"
#include "rack/rack_process.h"
#include "supple/engine/instance_pool.h"
#include "supple/engine/racks.h"

namespace supple::engine::detail {

namespace sd = script::detail;

namespace {

class RackCompiler {
  public:
    RackCompiler(Plan& plan, Node& node, const Session& session, Id rack, InstancePool& plugins)
        : p_(plan), n_(node), s_(session), plugins_(plugins) {
        r_->rack = rack;
        r_->origin = time::samplesAt(p_.startSeconds, p_.rate);
        r_->clock.rack = r_.get();  // its plan is set per block: plans move after compile
    }

    Status compile() {
        for (const auto& e : s_.modules)
            if (e.value->rack == r_->rack) addModule(e.id, *e.value);
        for (const auto& e : s_.cables) addCable(e.id, *e.value);
        pinPlugins();
        for (const auto& e : s_.envelopes) addEnvelope(e.id, *e.value);
        for (const Id out : r_->outIds) {
            const std::vector<bool> heard = heardBy(modules_.at(out));
            r_->outPatches.push_back(patchOf(heard));
            std::vector<int>& stages = r_->outStages.emplace_back();
            for (const auto& [fx, plugin] : pluginOfFx_)
                if (heard[static_cast<std::size_t>(plugin.module)])
                    stages.push_back(r_->plugins[plugin.binding].stage);
        }
        std::string error;
        r_->schedule = rack::Schedule::build(std::move(patch_), &error);
        if (!r_->schedule)
            return Error("rack.compile", r_->rack.str() + ": " + error, "/racks/" + r_->rack.str(),
                         "remove the cable or module the message names");
        n_.rackOuts.assign(r_->outs.size(), {});
        r_->outSteps.assign(r_->outs.size(), {});
        n_.rackIns.assign(r_->ins.size(), {});
        n_.rack = std::move(r_);
        return {};
    }

  private:
    void warn(Id id, const std::string& text) { p_.warnings.push_back(id.str() + ": " + text); }
    rack::Patch::Module& at(int module) { return patch_.modules[static_cast<std::size_t>(module)]; }

    void addModule(Id id, const model::RackModule& m);
    void bindNotes(Id id, const model::RackModule& m, rack::host::Notes& notes,
                   const RackPool::NotesInput& input);
    void bindPlugin(const model::RackModule& m, PluginModule& module, int index);
    void addCable(Id id, const model::Cable& c);
    void addPluginCable(Id id, const model::Cable& c, int from);
    void pinPlugins();
    std::optional<int> outputOf(Id cable, const model::Cable& c, int from);
    std::vector<bool> heardBy(int module) const;
    std::uint64_t patchOf(const std::vector<bool>& heard) const;
    const json::Value* semanticSchema(host::Instance& plugin);
    void addEnvelope(Id id, const model::Envelope& env);

    Plan& p_;
    Node& n_;
    const Session& s_;
    InstancePool& plugins_;
    std::shared_ptr<RackNode> r_ = std::make_shared<RackNode>();
    rack::Patch patch_;
    std::map<Id, int> modules_;  // each module's index in the patch
    struct Owner {
        std::size_t binding = 0;
        int module = 0;  // in the patch
    };
    std::map<Id, Owner> pluginOfFx_;                                 // a plug-in's module
    std::map<host::Instance*, std::optional<json::Value>> schemas_;  // asked once a compile
};

// What a Notes module hears of a device: its own, and its source track's while
// that monitors. A change reaches the instance as a generation in its feed: the
// audio thread then ends the device's notes, never the timeline's, without the
// main thread touching executor state.
RackPool::NotesInput notesInput(const Session& s, const model::RackModule& m) {
    RackPool::NotesInput input;
    const auto* home = s.racks.find(m.rack);
    input.source =
        m.sourceOff ? model::kMaster : m.source.value_or(home ? home->track : model::kMaster);
    input.device = m.device;
    const auto* track = s.tracks.find(input.source);
    if (!track || !track->record.armed || track->record.monitor == model::Monitor::Off)
        return input;
    if (const auto* route = model::midiInputRoute(s, input.source)) {
        input.monitoring = true;
        input.tapeAuto = track->record.monitor == model::Monitor::Auto;
        input.sourceDevice = route->from.midiDevice;
        input.fromChannel = route->midi ? route->midi->fromChannel : 0;
        input.toChannel = route->midi ? route->midi->toChannel : 0;
    }
    return input;
}

// Deterministic per module and project (rack.md#running).
int moduleSeed(const Session& s, Id module) {
    const std::uint64_t mix =
        (s.project->seed ^ (std::uint64_t{module.n} << 20)) * 0x9E3779B97F4A7C15ULL;
    return static_cast<int>((mix >> 33) & 0x7fffffff);
}

void RackCompiler::addModule(Id id, const model::RackModule& m) {
    rack::Instance::Setup setup;
    setup.sampleRate = p_.rate;
    setup.seed = moduleSeed(s_, id);
    setup.offline = plugins_.renderMode() == host::RenderMode::Offline;
    std::optional<RackPool::NotesInput> input;
    if (m.type == model::kNotesModule) input = notesInput(s_, m);
    rack::Instance* in = plugins_.racks().get(id, m, setup, input);
    if (!in) warn(id, "module type " + m.type + " is not installed; it is silent");
    const int index = static_cast<int>(patch_.modules.size());
    modules_[id] = index;
    patch_.modules.push_back({id.n, in, m.bypass, {}});
    r_->modules.push_back(id);
    if (!in) return;
    r_->instances.push_back(in);
    p_.modules.push_back(in);
    if (auto* out = dynamic_cast<rack::host::Out*>(in->host())) {
        r_->outs.push_back(out);
        r_->outIds.push_back(id);
    } else if (auto* inMod = dynamic_cast<rack::host::In*>(in->host())) {
        r_->ins.push_back(inMod);
        r_->inIds.push_back(id);
    } else if (auto* notes = dynamic_cast<rack::host::Notes*>(in->host())) {
        bindNotes(id, m, *notes, *input);
    } else if (auto* modOut = dynamic_cast<rack::host::ModOut*>(in->host())) {
        r_->modOuts.push_back(modOut);
        r_->modOutIds.push_back(id);
    } else if (auto* notesOut = dynamic_cast<rack::host::NotesOut*>(in->host())) {
        NotesOutBinding output;
        output.module = notesOut;
        output.id = id;
        output.events.resize(static_cast<std::size_t>(rack::kChannels) * (p_.block + 1));
        r_->notesOut.push_back(std::move(output));
    } else if (auto* align = dynamic_cast<rack::host::Align*>(in->host())) {
        AlignBinding binding;
        binding.id = id;
        binding.module = align;
        r_->aligns.push_back(std::move(binding));
    } else if (auto* plugin = dynamic_cast<PluginModule*>(in->host())) {
        bindPlugin(m, *plugin, index);
    }
}

void RackCompiler::bindNotes(Id id, const model::RackModule& m, rack::host::Notes& notes,
                             const RackPool::NotesInput& input) {
    NotesFeed feed;
    feed.notes = &notes;
    feed.id = id;
    if (!m.sourceOff) feed.source = input.source;
    feed.liveGeneration = plugins_.racks().liveGeneration(id);
    feed.device = m.device;
    if (input.monitoring) {
        feed.sourceDevice = input.sourceDevice;
        feed.fromChannel = input.fromChannel;
        feed.toChannel = input.toChannel;
        feed.sourceAuto = input.tapeAuto;
    }
    r_->notes.push_back(std::move(feed));
}

// A plugin module's plug-in: a stage of the rack node, from the instance pool.
void RackCompiler::bindPlugin(const model::RackModule& m, PluginModule& module, int index) {
    PluginBinding binding;
    binding.module = &module;
    if (const model::FxInstance* fx = m.fx ? s_.fx.find(*m.fx) : nullptr) {
        Stage st;
        st.fx = *m.fx;
        st.bypass = fx->bypass || fx->offline;
        st.wet = fx->wet / 100.0;
        st.autoBypassOnSilence = fx->autoBypassOnSilence;
        st.pdcIgnore = fx->pdc == model::PdcMode::Ignore;
        st.ownNoteIds = true;  // the module numbers its notes
        st.unpinnedHint = "cables at its in_more, out_more and key_more ports connect the others";
        st.os = fx->oversampling == 2 || fx->oversampling == 4 || fx->oversampling == 8
                    ? fx->oversampling
                    : 1;
        if (!fx->offline) {
            if (auto instance = plugins_.get(*m.fx, *fx, s_))
                st.instance = *instance;
            else
                p_.warnings.push_back(m.fx->str() + " (" + fx->plugin.id +
                                      "): " + instance.error().message + "; it is silent");
        }
        binding.stage = static_cast<int>(n_.rackStages.size());
        n_.rackStages.push_back(std::move(st));
        pluginOfFx_[*m.fx] = {r_->plugins.size(), index};
    }
    r_->plugins.push_back(std::move(binding));
}

// The output a cable leaves; warns when its module has none of that name.
std::optional<int> RackCompiler::outputOf(Id cable, const model::Cable& c, int from) {
    const rack::ModuleType& type = at(from).instance->type();
    const int output = type.output(c.from.key);
    if (output >= 0) return output;
    warn(cable, c.from.str() + " is not an output of " + type.id() + "; the cable is ignored");
    return std::nullopt;
}

void RackCompiler::addCable(Id id, const model::Cable& c) {
    const auto from = modules_.find(c.from.object);
    if (from == modules_.end()) return;      // another rack's
    if (!at(from->second).instance) return;  // a missing type: its cables carry nothing
    if (c.to.object.kind != Kind::Module) return addPluginCable(id, c, from->second);
    const auto to = modules_.find(c.to.object);
    if (to == modules_.end() || !at(to->second).instance) return;
    const auto output = outputOf(id, c, from->second);
    if (!output) return;
    const rack::ModuleType& type = at(to->second).instance->type();
    rack::Patch::Cable cable;
    cable.id = id.n;
    cable.from = from->second;
    cable.output = *output;
    cable.to = to->second;
    if (const int input = type.input(c.to.key); input >= 0) {
        cable.index = input;
    } else if (const int param = type.param(c.to.key); param >= 0) {
        const sd::ParamModel& pm = type.params()[static_cast<std::size_t>(param)];
        if (pm.kind == sd::ParamModel::Kind::Toggle || pm.output)
            return warn(id, c.to.str() + " is a switch or a meter, which cables do not move");
        cable.param = true;
        cable.index = param;
        cable.amount = c.amount.value_or(1.0);
    } else {
        return warn(id, c.to.str() + " is not an input or a knob of " + type.id() +
                            "; the cable is ignored");
    }
    patch_.cables.push_back(cable);
}

// Where a cable is at a plugin module's port for further channels, its plug-in's channels past the
// pair are pinned to that cable's voices, as many as the plug-in has (prepareRackStages). One at a
// key port keys it.
void RackCompiler::pinPlugins() {
    std::vector<int> voices(static_cast<std::size_t>(rack::kChannels));
    std::iota(voices.begin(), voices.end(), 2);
    for (const auto& [fx, owner] : pluginOfFx_) {
        const int module = owner.module;
        const auto cableAt = [&](int input) {
            return std::ranges::any_of(patch_.cables, [&](const auto& c) {
                return c.to == module && !c.param && !c.own && c.index == input;
            });
        };
        const bool in = cableAt(kMoreInput);
        const bool out = std::ranges::any_of(patch_.cables, [&](const auto& c) {
            return c.from == module && c.output == kMoreOutput;
        });
        Stage& st = n_.rackStages[static_cast<std::size_t>(r_->plugins[owner.binding].stage)];
        const std::uint32_t keyable = st.instance ? st.instance->sidechainChannels() : 0;
        for (const auto& [input, port, needs] : {std::tuple{kKeyLeft, "key_l", 1u},
                                                 {kKeyRight, "key_r", 1u},
                                                 {kMoreKey, "key_more", 3u}}) {
            if (!st.instance || !cableAt(input)) continue;
            if (keyable >= needs) {
                st.keyed = true;
                if (input == kMoreKey) st.keyMore.resize(voices.size());
            } else {
                warn(fx, st.instance->info().name + " has no key " +
                             (keyable == 0 ? "input" : "channels past the first two") +
                             "; the cable at " + port + " carries nothing");
            }
        }
        if (in) {
            st.inMore = voices;
            st.inPins = 2 + voices.size();
            st.pinned = true;
        }
        if (out) {
            st.auxOutPin = voices;
            st.outPins = 2 + voices.size();
        }
    }
}

// The modules that `module` plays from, and itself.
std::vector<bool> RackCompiler::heardBy(int module) const {
    std::vector<bool> heard(patch_.modules.size());
    heard[static_cast<std::size_t>(module)] = true;
    for (bool more = true; more;) {
        more = false;
        for (const rack::Patch::Cable& c : patch_.cables)
            if (heard[static_cast<std::size_t>(c.to)] && !heard[static_cast<std::size_t>(c.from)])
                heard[static_cast<std::size_t>(c.from)] = more = true;
    }
    return heard;
}

// Those modules and their cables as one number: another one, for a patch that is edited there
// (RackNode::outPatches).
std::uint64_t RackCompiler::patchOf(const std::vector<bool>& heard) const {
    std::uint64_t number = 0xcbf29ce484222325ULL;
    const auto add = [&](std::uint64_t x) {
        number = (number ^ x) * 0x100000001b3ULL;
        number ^= number >> 29;
    };
    for (std::size_t m = 0; m < heard.size(); ++m)
        if (heard[m]) {
            const rack::Patch::Module& at = patch_.modules[m];
            add(at.id);
            add(at.bypass);
            add(std::uint64_t{reinterpret_cast<std::uintptr_t>(at.instance)});
        }
    for (const rack::Patch::Cable& c : patch_.cables)
        if (heard[static_cast<std::size_t>(c.to)]) {
            for (const int x : {c.from, c.to}) add(patch_.modules[static_cast<std::size_t>(x)].id);
            for (const int x : {c.output, c.index, int{c.param}, int{c.own}})
                add(static_cast<std::uint64_t>(x));
            add(std::bit_cast<std::uint64_t>(double(c.amount)));
        }
    return number;
}

const json::Value* RackCompiler::semanticSchema(host::Instance& plugin) {
    const auto [at, added] = schemas_.try_emplace(&plugin);
    if (added && plugin.info().semantic)
        if (auto got = plugin.semanticSchema()) at->second = std::move(*got);
    return at->second ? &*at->second : nullptr;
}

// Into a parameter of a plugin module's plug-in, which the module moves itself.
void RackCompiler::addPluginCable(Id id, const model::Cable& c, int from) {
    const auto owner = pluginOfFx_.find(c.to.object);
    if (owner == pluginOfFx_.end()) return;
    PluginBinding& b = r_->plugins[owner->second.binding];
    host::Instance* plugin = n_.rackStages[static_cast<std::size_t>(b.stage)].instance;
    if (!plugin) return;  // it did not load: silent
    const auto output = outputOf(id, c, from);
    if (!output) return;
    const bool vst3 = plugin->info().format == "vst3";
    const auto target = resolvePluginMod(plugin->params(), semanticSchema(*plugin), c.to.key, vst3,
                                         Ambiguity::First, plugin->info().name);
    if (!target)
        return warn(id, c.to.str() + ": " + target.error().message + "; the cable is not heard");
    if (b.mods.size() >= kPluginCables)
        return warn(id, c.to.object.str() + " takes at most " + std::to_string(kPluginCables) +
                            " cables into its parameters; the cable is not heard");
    if (!b.targets) b.module->giveTargets(*plugin, b);
    const auto& ids = b.targets->ids;
    const auto at = std::lower_bound(ids.begin(), ids.end(), target->param);
    if (at == ids.end() || *at != target->param) return;  // it was one of the plug-in's
    const int place = static_cast<int>(at - ids.begin());
    const auto& params = plugin->params();
    const bool perNote =
        !target->envelope &&
        std::any_of(params.begin(), params.end(), [&](const host::ParamInfo& info) {
            return info.id == target->param &&
                   (info.flags & CLAP_PARAM_IS_MODULATABLE_PER_NOTE_ID) != 0;
        });
    // Its lane is there once the plan is prepared (bindModulation).
    if (!target->envelope && std::ranges::find(b.order, place) == b.order.end()) {
        b.order.push_back(place);
        b.perNote += perNote;
    }
    const double amount = c.amount.value_or(0.5);
    char digits[32];
    const auto [end, ec] = std::to_chars(digits, digits + sizeof digits, amount);
    b.cables +=
        id.str() + " " + c.from.str() + " " + c.to.key + " " + std::string(digits, end) + ";";
    rack::Patch::Cable cable;
    cable.id = id.n;
    cable.from = from;
    cable.output = *output;
    cable.to = owner->second.module;
    cable.own = true;
    cable.index = static_cast<int>(b.mods.size());
    cable.amount = amount;
    patch_.cables.push_back(cable);
    b.mods.push_back({target->param, place, target->scale, perNote, target->envelope, id});
}

// A module knob's envelope (rack.md#in-the-mixer), positioned in prepareRack.
void RackCompiler::addEnvelope(Id id, const model::Envelope& env) {
    const auto module = modules_.find(env.target.object);
    if (module == modules_.end() || !env.active) return;
    rack::Patch::Module& pm = at(module->second);
    if (!pm.instance) return;
    const int param = pm.instance->type().param(env.target.param);
    if (param < 0)
        return warn(id, env.target.object.str() + " has no knob " + env.target.param +
                            "; its automation is not heard");
    std::vector<model::EnvelopeCut> cuts;
    const auto points = model::effectivePoints(s_, id, &cuts);
    if (points.empty()) return;
    auto curve = std::make_unique<RackCurve>();
    curve->envelope = id;
    curve->rack = r_.get();
    const auto anchor = [&](const model::EnvPoint& pt) {
        const double sec =
            env.timebase == model::Timebase::Time ? pt.pos : s_.timeMap->secondsAt(pt.pos);
        return Curve::Pt{time::samplesAt(sec, p_.rate) - r_->origin, pt.value, pt.shape,
                         pt.tension};
    };
    Curve made;
    for (const model::EnvPoint& pt : points) made.points.push_back(anchor(pt));
    made.cut(cuts, anchor);
    curve->curve.draw(std::move(made));
    pm.automation.emplace_back(param, curve.get());
    r_->curves.push_back(std::move(curve));
}

}  // namespace

Status compileRack(Plan& p, Node& n, const Session& s, Id rack, InstancePool& plugins) {
    return RackCompiler(p, n, s, rack, plugins).compile();
}

namespace {

// Room for every grid block's notes and parameter events of a plugin module.
// Past what is counted here, voices' values wait for the next grid point.
std::size_t moduleEventRoom(const Plan& p, const PluginBinding& b, const Stage& stage) {
    constexpr std::size_t channels = rack::kChannels;
    // Per voice (music-racks.md#play-a-voice-note-by-note): every voice's tuning, pressure and
    // amounts at a grid point and again at as many note-ons, and the room
    // PluginModule::sendVoice keeps for notes and for the whole plug-in's amounts.
    const std::size_t values =
        3 * b.order.size() + 2 * channels * (2 + b.perNote) + 2 * channels + 1;
    std::size_t need = 4 * channels * rack::kGrid + 1 +
                       std::min<std::size_t>(values, host::Instance::kBridgeBlockEvents);
    for (const ParamLane& lane : stage.lanes) need += laneEventRoom(p, lane, rack::kGrid);
    return need;
}

// A Notes module plays its source track's MIDI, as that track's instrument
// would hear it, and room is kept for all of a block's.
void prepareFeed(const Plan& p, const Node& n, NotesFeed& feed, const Session& s) {
    if (feed.source)
        feed.events = compileTrackEvents(s, *feed.source, p.startSeconds, p.rate, p.silenced);
    NoteNames names;
    for (auto& ev : feed.events) names.name(ev.event, ev.origin);
    for (auto& ev : feed.events) ev.sample += n.timelineShift;
    feed.chase = chaseIndexOf(feed.events);
    feed.next = streamOf(feed).cursorAt(0);
    const std::size_t starts = reserveStarts(feed.chasing, feed.chase);
    feed.past.reserve(feed.chase.most());
    feed.heldNotes.reserve(feed.chase.most());
    const auto block = static_cast<std::int64_t>(p.block);
    // The playrate path (rackTimelineEvents): up to four blocks' events and a
    // release per held note, as a track's stream.
    const std::size_t voices = timelineVoiceBound(feed.events);
    const std::size_t rateWindow =
        p.rateEnabled ? mostEventsWithin(feed.events, 4 * block) + voices + 1 + starts : 0;
    feed.midiStage.blockEvents.reserve(rateWindow);
    feed.midiStage.voices.reserve(voices);
    feed.midiStage.pendingVoices.reserve(voices);
    feed.block.reserve(std::max(mostEventsWithin(feed.events, block) + starts, rateWindow) +
                       (feed.device || feed.sourceDevice ? kMaxMidiInputEvents : 0) + 1);
}

}  // namespace

void prepareRack(Plan& p, Node& n, const Session& s) {
    RackNode& r = *n.rack;
    // Plugin modules' stages: their input is the rack's, delayed by the
    // upstream signal latency arriving at the module (`st.before`).
    for (Stage& st : n.rackStages) {
        st.inputLatency = n.timelineShift + st.before;
        for (ParamLane& lane : st.lanes) lane.curve.shift(st.inputLatency);
        st.levels.eachCurve([&](Automation& a) { a.shift(st.inputLatency + st.latency); });
    }
    for (const PluginBinding& b : r.plugins)
        if (b.stage >= 0) {
            Stage& st = n.rackStages[static_cast<std::size_t>(b.stage)];
            st.blockEvents.reserve(moduleEventRoom(p, b, st));
        }
    // The Mod Out inputs a modulation route reads (ADR-0096).
    r.modValues.assign(r.modOuts.size() * rack::host::kModOutInputs, {});
    r.modHeld.assign(r.modValues.size(), 0.0);
    for (const ModEdge& me : p.modEdges)
        if (p.nodes[me.from].rack.get() == &r && me.modOut >= 0)
            r.modValues[static_cast<std::size_t>(me.modOut * rack::host::kModOutInputs + me.input)]
                .assign(p.block, 0.0);
    for (Stereo& out : n.rackOuts) out.init(p.block);
    for (Stereo& in : n.rackIns) in.init(p.block);
    r.live = n.live;
    for (NotesFeed& feed : r.notes) {
        prepareFeed(p, n, feed, s);
        compileFeedClips(p, feed, s);  // its source track's launches (ADR-0097)
        if (feed.follows && !n.launchUndos) n.launchUndos = std::make_unique<LaunchUndos>();
    }
    r.captureTail = 0;
    if (r.schedule) {
        const auto& patchModules = r.schedule->patch().modules;
        for (std::size_t i = 0; i < patchModules.size() && i < r.modules.size(); ++i) {
            auto* inst = patchModules[i].instance;
            auto* const host = inst ? inst->host() : nullptr;
            auto* capture = dynamic_cast<CaptureModule*>(host);
            auto* probe = dynamic_cast<ProbeModule*>(host);
            if (!capture && !probe) continue;
            const auto arrived = r.latencyInfo.moduleInputArrivals.find(r.modules[i]);
            const std::int64_t arrival =
                arrived == r.latencyInfo.moduleInputArrivals.end() ? 0 : arrived->second;
            const std::int64_t offset = n.timelineShift + arrival;
            (capture ? capture->latencyOffset : probe->latencyOffset) = offset;
            r.captureTail = std::max(r.captureTail, offset);
        }
    }
    for (auto& curve : r.curves) curve->curve.cursor = 0;
}

}  // namespace supple::engine::detail
