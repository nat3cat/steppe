// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "rack_compile.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <set>

#include "param_ref.h"
#include "plan_compile.h"
#include "rack_pool.h"
#include "rack_process.h"
#include "supple/engine/instance_pool.h"
#include "supple/engine/racks.h"
#include "track_midi.h"

namespace supple::engine::detail {

namespace sd = script::detail;

Status compileRack(Plan& p, Node& n, const Session& s, Id rackId, InstancePool& plugins) {
    RackPool& pool = plugins.racks();
    auto r = std::make_shared<RackNode>();
    r->rack = rackId;
    r->origin = time::samplesAt(p.startSeconds, p.rate);
    r->clock.rack = r.get();  // its plan is set per block: plans move after compile
    rack::Patch patch;
    std::map<Id, int> index;
    struct Owner {
        std::size_t binding = 0;
        int module = 0;  // in the patch
    };
    std::map<Id, Owner> pluginOfFx;  // a plugin module's plug-in: its binding
    std::map<host::Instance*, std::optional<json::Value>> schemas;  // asked once a compile
    for (const auto& e : s.modules) {
        const model::RackModule& m = *e.value;
        if (m.rack != rackId) continue;
        rack::Instance::Setup setup;
        setup.sampleRate = p.rate;
        // Deterministic per module and project (rack.md §4.2).
        const std::uint64_t mix =
            (s.project->seed ^ (std::uint64_t{e.id.n} << 20)) * 0x9E3779B97F4A7C15ULL;
        setup.seed = static_cast<int>((mix >> 33) & 0x7fffffff);
        // A changed Notes input reaches the instance as a generation in its
        // feed: the audio thread then ends the device's notes, never the
        // timeline's, without the main thread touching executor state.
        std::optional<RackPool::NotesInput> notesInput;
        if (m.type == model::kNotesModule) {
            notesInput = RackPool::NotesInput{};
            const auto* home = s.racks.find(m.rack);
            notesInput->source = m.sourceOff
                                     ? model::kMaster
                                     : m.source.value_or(home ? home->track : model::kMaster);
            notesInput->device = m.device;
            if (const auto* track = s.tracks.find(notesInput->source);
                track && track->record.armed && track->record.monitor != model::Monitor::Off)
                if (const auto* route = model::midiInputRoute(s, notesInput->source)) {
                    notesInput->monitoring = true;
                    notesInput->tapeAuto = track->record.monitor == model::Monitor::Auto;
                    notesInput->sourceDevice = route->from.midiDevice;
                    notesInput->fromChannel = route->midi ? route->midi->fromChannel : 0;
                    notesInput->toChannel = route->midi ? route->midi->toChannel : 0;
                }
        }
        rack::Instance* in = pool.get(e.id, m, setup, notesInput);
        if (!in)
            p.warnings.push_back(e.id.str() + ": module type " + m.type +
                                 " is not installed; it is silent");
        index[e.id] = static_cast<int>(patch.modules.size());
        patch.modules.push_back({e.id.n, in, m.bypass, {}});
        r->modules.push_back(e.id);
        if (!in) continue;
        r->instances.push_back(in);
        p.modules.push_back(in);
        if (auto* out = dynamic_cast<rack::host::Out*>(in->host())) {
            r->outs.push_back(out);
            r->outIds.push_back(e.id);
        } else if (auto* inMod = dynamic_cast<rack::host::In*>(in->host())) {
            r->ins.push_back(inMod);
            r->inIds.push_back(e.id);
        } else if (auto* notes = dynamic_cast<rack::host::Notes*>(in->host())) {
            NotesFeed feed;
            feed.notes = notes;
            feed.id = e.id;
            if (!m.sourceOff) feed.source = notesInput->source;
            feed.liveGeneration = pool.liveGeneration(e.id);
            feed.device = m.device;
            if (notesInput->monitoring) {
                feed.sourceDevice = notesInput->sourceDevice;
                feed.fromChannel = notesInput->fromChannel;
                feed.toChannel = notesInput->toChannel;
                feed.sourceAuto = notesInput->tapeAuto;
            }
            r->notes.push_back(std::move(feed));
        } else if (auto* modOut = dynamic_cast<rack::host::ModOut*>(in->host())) {
            r->modOuts.push_back(modOut);
            r->modOutIds.push_back(e.id);
        } else if (auto* notesOut = dynamic_cast<rack::host::NotesOut*>(in->host())) {
            NotesOutBinding output;
            output.module = notesOut;
            output.id = e.id;
            output.events.resize(static_cast<std::size_t>(rack::kChannels) * (p.block + 1));
            r->notesOut.push_back(std::move(output));
        } else if (auto* plugin = dynamic_cast<PluginModule*>(in->host())) {
            // Its plug-in: a stage of the rack node, from the instance pool.
            PluginBinding binding;
            binding.module = plugin;
            const model::FxInstance* fx = m.fx ? s.fx.find(*m.fx) : nullptr;
            if (fx) {
                Stage st;
                st.fx = *m.fx;
                st.bypass = fx->bypass || fx->offline;
                st.wet = fx->wet / 100.0;
                st.autoBypassOnSilence = fx->autoBypassOnSilence;
                st.ownNoteIds = true;  // the module numbers its notes
                st.os = fx->oversampling == 2 || fx->oversampling == 4 || fx->oversampling == 8
                            ? fx->oversampling
                            : 1;
                if (!fx->offline) {
                    auto instance = plugins.get(*m.fx, *fx, s);
                    if (!instance)
                        p.warnings.push_back(m.fx->str() + " (" + fx->plugin.id +
                                             "): " + instance.error().message + "; it is silent");
                    else
                        st.instance = *instance;
                }
                binding.stage = static_cast<int>(n.rackStages.size());
                n.rackStages.push_back(std::move(st));
                pluginOfFx[*m.fx] = {r->plugins.size(), index[e.id]};
            }
            r->plugins.push_back(std::move(binding));
        }
    }
    for (const auto& e : s.cables) {
        const model::Cable& c = *e.value;
        auto from = index.find(c.from.object);
        if (from == index.end()) continue;  // another rack's
        const rack::Instance* src = patch.modules[static_cast<std::size_t>(from->second)].instance;
        if (c.to.object.kind != Kind::Module) {
            // Into a plugin module's plug-in: one of its modulation slots.
            auto owner = pluginOfFx.find(c.to.object);
            if (owner == pluginOfFx.end() || !src) continue;
            PluginBinding& b = r->plugins[owner->second.binding];
            const Stage& st = n.rackStages[static_cast<std::size_t>(b.stage)];
            if (!st.instance) continue;  // a plug-in that did not load: silent
            const int output = src->type().output(c.from.key);
            if (output < 0) {
                p.warnings.push_back(e.id.str() + ": " + c.from.str() + " is not an output of " +
                                     src->type().id() + "; the cable is ignored");
                continue;
            }
            auto schema = schemas.find(st.instance);
            if (schema == schemas.end()) {
                std::optional<json::Value> described;
                if (st.instance->info().semantic)
                    if (auto got = st.instance->semanticSchema()) described = std::move(*got);
                schema = schemas.emplace(st.instance, std::move(described)).first;
            }
            auto target =
                resolvePluginMod(st.instance->params(), schema->second ? &*schema->second : nullptr,
                                 c.to.key, st.instance->info().format == "vst3", false,
                                 Ambiguity::First, st.instance->info().name);
            if (!target) {
                p.warnings.push_back(e.id.str() + ": " + c.to.str() + ": " +
                                     target.error().message + "; the cable is not heard");
                continue;
            }
            if (b.modCount >= kPluginMods) {
                p.warnings.push_back(e.id.str() + ": " + c.to.object.str() + " takes at most " +
                                     std::to_string(kPluginMods) +
                                     " cables into its parameters; the cable is not heard");
                continue;
            }
            const int slot = b.modCount++;
            bool perNote = false;
            for (const host::ParamInfo& info : st.instance->params())
                if (info.id == target->param)
                    perNote = st.instance->info().format != "vst3" &&
                              (info.flags & CLAP_PARAM_IS_MODULATABLE_PER_NOTE_ID) != 0;
            b.mods[static_cast<std::size_t>(slot)] = {slot, target->param, target->scale, perNote};
            rack::Patch::Cable cable;
            cable.from = from->second;
            cable.output = output;
            cable.to = owner->second.module;
            cable.param = true;
            cable.index = slot;
            cable.amount = c.amount.value_or(0.5);
            patch.cables.push_back(cable);
            continue;
        }
        auto to = index.find(c.to.object);
        if (to == index.end()) continue;
        const rack::Instance* dst = patch.modules[static_cast<std::size_t>(to->second)].instance;
        if (!src || !dst) continue;  // a missing type: its cables carry nothing
        const int output = src->type().output(c.from.key);
        if (output < 0) {
            p.warnings.push_back(e.id.str() + ": " + c.from.str() + " is not an output of " +
                                 src->type().id() + "; the cable is ignored");
            continue;
        }
        rack::Patch::Cable cable;
        cable.from = from->second;
        cable.output = output;
        cable.to = to->second;
        if (const int input = dst->type().input(c.to.key); input >= 0) {
            cable.index = input;
        } else if (const int param = dst->type().param(c.to.key); param >= 0) {
            const sd::ParamModel& pm = dst->type().params()[static_cast<std::size_t>(param)];
            if (pm.kind == sd::ParamModel::Kind::Toggle || pm.output) {
                p.warnings.push_back(e.id.str() + ": " + c.to.str() +
                                     " is a switch or a meter, which cables do not move");
                continue;
            }
            cable.param = true;
            cable.index = param;
            cable.amount = c.amount.value_or(1.0);
        } else {
            p.warnings.push_back(e.id.str() + ": " + c.to.str() + " is not an input or a knob of " +
                                 dst->type().id() + "; the cable is ignored");
            continue;
        }
        patch.cables.push_back(cable);
    }
    // Module knob envelopes (rack.md §6): compiled here, positioned in prepareRack.
    const std::int64_t origin = r->origin;
    for (const auto& e : s.envelopes) {
        const model::Envelope& env = *e.value;
        auto at = index.find(env.target.object);
        if (at == index.end() || !env.active) continue;
        rack::Patch::Module& pm = patch.modules[static_cast<std::size_t>(at->second)];
        if (!pm.instance) continue;
        const int param = pm.instance->type().param(env.target.param);
        if (param < 0) {
            p.warnings.push_back(e.id.str() + ": " + env.target.object.str() + " has no knob " +
                                 env.target.param + "; its automation is not heard");
            continue;
        }
        const auto points = model::effectivePoints(s, e.id);
        if (points.empty()) continue;
        auto curve = std::make_unique<RackCurve>();
        curve->rack = r.get();
        for (const model::EnvPoint& pt : points) {
            const double sec =
                env.timebase == model::Timebase::Time ? pt.pos : s.timeMap->secondsAt(pt.pos);
            curve->curve.points.push_back(
                {time::samplesAt(sec, p.rate) - origin, pt.value, pt.shape, pt.tension});
        }
        pm.automation.emplace_back(param, curve.get());
        r->curves.push_back(std::move(curve));
    }
    std::string error;
    r->schedule = rack::Schedule::build(std::move(patch), &error);
    if (!r->schedule)
        return Error("rack.compile", rackId.str() + ": " + error, "/racks/" + rackId.str(),
                     "remove the cable or module the message names");
    n.rackOuts.assign(r->outs.size(), {});
    n.rackIns.assign(r->ins.size(), {});
    n.rack = std::move(r);
    return {};
}

void prepareRack(Plan& p, Node& n, const Session& s) {
    RackNode& r = *n.rack;
    // Plugin modules' stages: their input is the rack's, their automation
    // lines up with it; every grid block's notes and parameter events fit.
    for (Stage& st : n.rackStages) {
        st.inputLatency = n.timelineShift;
        std::size_t need = 4 * static_cast<std::size_t>(rack::kChannels) * rack::kGrid + 1 +
                           2 * static_cast<std::size_t>(kPluginMods);
        // Per voice (music-racks.md#play-a-voice-note-by-note): every voice's tuning, pressure and
        // amounts at a grid point and again at as many note-ons, and the
        // room sendVoice keeps for notes. Past that they wait for the grid.
        need += 2 * static_cast<std::size_t>(rack::kChannels) * (2 + kPluginMods) +
                2 * static_cast<std::size_t>(rack::kChannels) + 1;
        for (ParamLane& ln : st.lanes) {
            ln.curve.shift(n.timelineShift);
            need += rack::kGrid / kAutomationStep + 2 + ln.curve.points.size();
        }
        st.blockEvents.reserve(need);
    }
    for (PluginBinding& b : r.plugins) b.io.init(p.block);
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
    // A Notes module plays its source track's MIDI (its rack's home track
    // when unset), as that track's instrument would hear it.
    for (std::size_t k = 0, f = 0; k < r.modules.size() && f < r.notes.size(); ++k) {
        const model::RackModule* m = s.modules.find(r.modules[k]);
        if (!m || m->type != model::kNotesModule) continue;
        NotesFeed& feed = r.notes[f++];
        const model::Rack* home = s.racks.find(r.rack);
        const Id source = m->source.value_or(home ? home->track : model::kMaster);
        if (!m->sourceOff) feed.events = compileTrackEvents(s, source, p.startSeconds, p.rate);
        for (auto& ev : feed.events) ev.sample += n.timelineShift;
        const auto eventWindow = [&](std::int64_t frames) {
            std::size_t most = 0;
            for (std::size_t a = 0, b = 0; a < feed.events.size(); ++a) {
                if (b < a) b = a;
                while (b < feed.events.size() &&
                       feed.events[b].sample < feed.events[a].sample + frames)
                    ++b;
                most = std::max(most, b - a);
            }
            return most;
        };
        const std::size_t window = eventWindow(static_cast<std::int64_t>(p.block));
        // The playrate path (rackTimelineEvents): up to four blocks' events
        // and a release per held note, as a track's stream.
        const std::size_t voices = timelineVoiceBound(feed.events);
        const std::size_t rateWindow =
            p.rateEnabled ? eventWindow(4 * static_cast<std::int64_t>(p.block)) + voices + 1 : 0;
        feed.midiStage.blockEvents.reserve(rateWindow);
        feed.midiStage.voices.reserve(voices);
        feed.midiStage.pendingVoices.reserve(voices);
        feed.block.reserve(std::max(window, rateWindow) +
                           (feed.device || feed.sourceDevice ? kMaxMidiInputEvents : 0) + 1);
        compileFeedClips(p, feed, s);  // its source track's launches (ADR-0097)
        if (feed.follows && !n.launchUndos) n.launchUndos = std::make_unique<LaunchUndos>();
    }
    for (auto& curve : r.curves) curve->curve.cursor = 0;
}

}  // namespace supple::engine::detail
