// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Plan compilation (plan.h): the session model turned into nodes, edges,
// stages, envelopes and the live region, before any plug-in is touched.
#include "plan_internal.h"

#include <algorithm>
#include <atomic>
#include <functional>
#include <map>
#include <set>

#include "hardware_midi.h"
#include "rack_runtime.h"
#include "supple/model/follow.h"
#include "supple/model/freeze.h"
#include "supple/model/groups.h"
#include "supple/model/source_mapping.h"

namespace supple::engine::detail {

namespace {
// A strip's pan controls (ADR-0066); a master's pan is a balance.
PanSettings stripPan(const model::Project& project, const model::Track& t) {
    if (t.type == model::StripType::Master) return {model::PanMode::Pan, t.pan, 100, -100, 100, {}};
    return {t.panMode, t.pan, t.width, t.panLeft, t.panRight, model::panLawOf(project, t)};
}
}  // namespace

std::vector<TimedEvent> trackEvents(const Session& s, Id track, double startSeconds, double rate,
                                    const std::function<bool(Id item)>& include) {
    std::vector<std::pair<int, TimedEvent>> items;  // rank (0 off, 1 ctl, 2 on), event
    const time::TimeMap& tm = *s.timeMap;
    const std::int64_t origin = time::samplesAt(startSeconds, rate);
    std::int32_t noteId = 0;
    for (const auto& e : s.items) {
        const model::Item& it = *e.value;
        if (it.track != track || it.mute || !it.activeTake) continue;
        if (include && !include(e.id)) continue;
        const model::Take* take = s.takes.find(*it.activeTake);
        if (!take || !take->source || take->source->kind != Kind::Midi) continue;
        const model::MidiSource* src = s.midi.find(*take->source);
        if (!src) continue;
        const midi::Sequence& seq = src->sequence;
        const model::ItemSpan span = model::itemSpan(s, it);
        const double startBeat = span.startBeat, endSec = span.endSec;
        const double rateScale = take->playrate > 0 ? take->playrate : 1.0;
        const double loopBeats = seq.ppq > 0 ? static_cast<double>(seq.length) / seq.ppq : 0.0;
        const bool looping = it.loop && loopBeats > 0;
        const model::SourceBeatMapping mapping{take->startOffset, rateScale, loopBeats};
        const double sourceOffset = mapping.sourceOffset(looping);
        // A following take (ADR-0098 amended, X4c): each note-on sounds as
        // model::soundingKey says at the place of its start, which
        // model::notePlace gives from its unwrapped source beat, as
        // model::soundingNotes walks the same passes; its note-off ends that key.
        const bool follows = take->follow != model::ClipFollow::None;
        const double wholeCycles = take->startOffset - sourceOffset;
        auto toSample = [&](double contentBeat, double pass) -> std::optional<std::int64_t> {
            const double itemBeat = mapping.itemBeat(contentBeat, pass, looping);
            if (itemBeat < 0) return std::nullopt;
            const double sec = tm.secondsAt(startBeat + itemBeat);
            return time::samplesAt(std::min(sec, endSec), rate) - origin;
        };
        const std::int64_t endSample = time::samplesAt(endSec, rate) - origin;
        const int reps =
            looping
                ? 1 + static_cast<int>(std::floor(
                          ((tm.beatAt(endSec) - startBeat) * rateScale + sourceOffset) / loopBeats))
                : 1;
        // Include the previous cycle so a note-off that spans the source
        // boundary can end the voice retriggered at the item's start.
        for (int k = looping ? -1 : 0; k < reps; ++k) {
            const double offset = k * loopBeats;
            for (const midi::Note& n : seq.notes) {
                if (looping && n.start >= seq.length) continue;
                const double b0 = static_cast<double>(n.start) / seq.ppq;
                auto on = toSample(b0, k);
                // A take can start in the middle of a note (for example after
                // item.split). Retrigger the held note at the item's boundary.
                if (!on) {
                    if (static_cast<double>(n.start + n.length) / seq.ppq + offset <= sourceOffset)
                        continue;
                    on = time::samplesAt(tm.secondsAt(startBeat), rate) - origin;
                }
                if (*on >= endSample) continue;
                auto off = toSample(static_cast<double>(n.start + n.length) / seq.ppq, k);
                const std::int64_t offS = std::max(*on + 1, off ? *off : *on + 1);
                TimedEvent a;
                a.sample = *on;
                a.origin = {e.id.n,
                            it.activeTake->n,
                            take->source->n,
                            n.start,
                            k,
                            false,
                            static_cast<std::int16_t>(n.pitch)};
                a.turned = !n.turns.empty();
                a.sourceRow = static_cast<std::uint32_t>(&n - seq.notes.data()) + 1;
                a.event.kind = host::Event::Kind::NoteOn;
                a.event.channel = n.channel;
                a.event.key = n.pitch;
                if (follows) {
                    const model::NotePlace place = model::notePlace(
                        *take, startBeat, b0 + static_cast<double>(k) * loopBeats + wholeCycles);
                    a.event.key = static_cast<std::int16_t>(
                        model::soundingKey(take->context, take->follow, *s.contextView,
                                           place.contextBeat, place.songBeat, n.channel, n.pitch)
                            .pitch);
                    a.origin.followed = true;
                }
                a.event.noteId = noteId;
                a.event.velocity = n.velocity / 127.0;
                items.push_back({2, a});
                TimedEvent b = a;
                b.sourceRow = 0;
                b.turned = false;
                b.sample = offS;
                b.event.kind = host::Event::Kind::NoteOff;
                b.event.velocity = n.offVelocity / 127.0;
                items.push_back({0, b});
                ++noteId;
            }
            for (const midi::Control& c : seq.controls) {
                auto at = toSample(static_cast<double>(c.tick) / seq.ppq, k);
                if (!at || *at >= endSample) continue;
                TimedEvent ev;
                ev.sample = *at;
                ev.event.kind = host::Event::Kind::Midi;
                const auto ch = static_cast<std::uint8_t>(c.channel & 0x0f);
                auto b7 = [](std::int32_t v) {
                    return static_cast<std::uint8_t>(std::clamp(v, 0, 127));
                };
                switch (c.kind) {
                    case midi::ControlKind::CC:
                        ev.event.midi[0] = static_cast<std::uint8_t>(0xb0 | ch);
                        ev.event.midi[1] = b7(c.number);
                        ev.event.midi[2] = b7(c.value);
                        break;
                    case midi::ControlKind::ProgramChange:
                        ev.event.midi[0] = static_cast<std::uint8_t>(0xc0 | ch);
                        ev.event.midi[1] = b7(c.value);
                        break;
                    case midi::ControlKind::ChannelPressure:
                        ev.event.midi[0] = static_cast<std::uint8_t>(0xd0 | ch);
                        ev.event.midi[1] = b7(c.value);
                        break;
                    case midi::ControlKind::PolyPressure:
                        ev.event.midi[0] = static_cast<std::uint8_t>(0xa0 | ch);
                        ev.event.midi[1] = b7(c.number);
                        ev.event.midi[2] = b7(c.value);
                        break;
                    case midi::ControlKind::PitchBend: {
                        const std::int32_t v = std::clamp(c.value, -8192, 8191) + 8192;
                        ev.event.midi[0] = static_cast<std::uint8_t>(0xe0 | ch);
                        ev.event.midi[1] = static_cast<std::uint8_t>(v & 0x7f);
                        ev.event.midi[2] = static_cast<std::uint8_t>((v >> 7) & 0x7f);
                        break;
                    }
                }
                items.push_back({1, ev});
            }
        }
    }
    std::stable_sort(items.begin(), items.end(), [](const auto& a, const auto& b) {
        if (a.second.sample != b.second.sample) return a.second.sample < b.second.sample;
        return a.first < b.first;
    });
    std::vector<TimedEvent> out;
    out.reserve(items.size());
    for (auto& [rank, ev] : items)
        if (ev.sample >= 0) out.push_back(ev);  // no chasing of notes before the start (yet)
    return out;
}

namespace {
// Topological order: every track after the tracks feeding it; ties by ID.
Result<std::vector<Id>> topoOrder(const Session& s) {
    std::map<Id, std::set<Id>> feeds;  // source -> targets
    std::map<Id, int> indeg;
    for (const auto& e : s.tracks) indeg[e.id];
    for (const auto& e : s.racks) indeg[e.id];  // racks are nodes too (ADR-0062)
    auto link = [&](Id a, Id b) {
        if (feeds[a].insert(b).second) ++indeg[b];
    };
    for (const auto& e : s.tracks)
        if (e.value->parent && e.value->parentSend.enabled) link(e.id, *e.value->parent);
    for (const auto& e : s.routes) {
        const model::Route& r = *e.value;
        std::optional<Id> from = r.from.track;
        std::optional<Id> to = r.to.fx ? model::trackOfFx(s, *r.to.fx) : r.to.track;
        if (r.from.module)
            if (const model::RackModule* m = s.modules.find(*r.from.module)) from = m->rack;
        if (r.to.module)
            if (const model::RackModule* m = s.modules.find(*r.to.module)) to = m->rack;
        if (from && to) link(*from, *to);
        if (from && r.midi && r.to.track)
            for (Id module : model::midiFollowers(s, *r.to.track, from))
                link(*from, s.modules.find(module)->rack);
    }
    // Modulation routes (ADR-0096): the source rack before the target's node.
    for (const auto& e : s.modulations) {
        const model::RackModule* m = s.modules.find(e.value->source.module);
        const auto to = model::modulationTargetNode(s, e.value->target);
        if (m && to) link(m->rack, *to);
    }
    std::set<Id> ready;
    for (const auto& [id, d] : indeg)
        if (d == 0) ready.insert(id);
    std::vector<Id> order;
    while (!ready.empty()) {
        const Id id = *ready.begin();
        ready.erase(ready.begin());
        order.push_back(id);
        for (Id t : feeds[id])
            if (--indeg[t] == 0) ready.insert(t);
    }
    if (order.size() != s.tracks.size() + s.racks.size())
        return Error("engine.cycle", "routing cycle", {},
                     "remove a route that feeds back to its source, or change its destination to "
                     "break the cycle");
    return order;
}

}  // namespace

std::vector<TimedEvent> compileTrackEvents(const Session& s, Id track, double startSeconds,
                                           double rate) {
    return trackEvents(s, track, startSeconds, rate);
}

namespace {
// The plan's nodes, in topological order: each track's strip and its stages
// (its chain, input chain and take chains) or a rack (compileRack); then the
// instances and modules the plan holds, sorted.
Status compileNodes(Plan& p, const Session& s, InstancePool& pool, const std::vector<Id>& order,
                    double startSeconds, std::span<const RecordingMaster> recording) {
    p.nodes.resize(order.size());
    for (std::size_t i = 0; i < order.size(); ++i) {
        Node& n = p.nodes[i];
        n.id = order[i];
        if (n.id.kind == Kind::Rack) {
            SUPPLE_TRY(compileRack(p, n, s, n.id, pool));
            continue;
        }
        const model::Track& t = *s.tracks.find(n.id);
        n.volumeDb = t.volumeDb;
        n.pan = t.pan;
        n.panSettings = stripPan(*s.project, t);
        n.type = t.type;
        n.master = t.type == model::StripType::Master;
        n.decodeInput = t.type != model::StripType::Channel;
        n.postItems = n.master;  // a master's items join after its plain stage (ADR-0057)
        // A recorded master (armed, or still recording) and its items while it
        // records: silent in the punch range, else everywhere (ADR-0057).
        const auto recorded =
            std::find_if(recording.begin(), recording.end(),
                         [&](const RecordingMaster& r) { return r.master == n.id; });
        if (n.master && (t.record.armed || recorded != recording.end()))
            p.recordTaps.push_back({i, -1, {}});
        n.dropItems =
            n.master && (t.laneMute || (recorded != recording.end() && recorded->everywhere));
        if (n.master && recorded != recording.end() && !recorded->everywhere) {
            const auto origin = time::samplesAt(startSeconds, p.rate);
            n.silentFrom = time::samplesAt(recorded->startSeconds, p.rate) - origin;
            n.silentTo = time::samplesAt(recorded->endSeconds, p.rate) - origin;
        }
        n.staticGain = stripGain(n.master, t.volumeDb);
        n.encoder.init(console9::seedsFor(s.project->seed, (n.id.n << 3) | 1), p.consoleEncode);
        n.keyEncoder.init(console9::seedsFor(s.project->seed, (n.id.n << 3) | 1), p.consoleEncode);
        n.decoder.init(console9::seedsFor(s.project->seed, (n.id.n << 3) | 2), p.consoleDecode);
        n.mute = t.mute;
        n.phaseInvert = t.phaseInvert;
        n.mono = t.mono;
        auto makeStage = [&](Id fxId) {
            const model::FxInstance& fx = *s.fx.find(fxId);
            Stage st;
            st.fx = fxId;
            st.bypass = fx.bypass || fx.offline;
            st.wet = fx.wet / 100.0;
            st.autoBypassOnSilence = fx.autoBypassOnSilence;
            st.pdcIgnore = fx.pdc == model::PdcMode::Ignore;
            st.busMerge = fx.midiOutput == model::MidiOutputMode::Merge;
            st.parallel = fx.parallel;
            st.os = fx.oversampling == 2 || fx.oversampling == 4 || fx.oversampling == 8
                        ? fx.oversampling
                        : 1;
            if (!fx.offline) {
                auto inst = pool.get(fxId, fx, s);
                if (!inst) {
                    p.warnings.push_back(fxId.str() + " (" + fx.plugin.id +
                                         "): " + inst.error().message + "; passing audio through");
                } else {
                    st.instance = *inst;
                }
            }
            return st;
        };
        n.auxCount = std::clamp(t.channels - 2, 0, model::kMaxTrackChannels - 2);
        n.midiBusOn = t.chainMidi == model::ChainMidi::Bus;
        n.freeze = t.freeze;
        if (n.freeze) continue;  // Original objects remain in the model, not this plan.
        const int channels = 2 + n.auxCount;
        for (Id fxId : t.chain) {
            Stage st = makeStage(fxId);
            // Pins (ADR-0020): which track channels the plug-in reads, writes
            // and keys from.
            const model::PinMap& pins = s.fx.find(fxId)->pins;
            auto valid = [&](const std::vector<int>& list, const char* what) {
                for (int c : list)
                    if (c < 1 || c > channels) {
                        p.warnings.push_back(fxId.str() + ": " + what + " pin " +
                                             std::to_string(c) + " is beyond the track's " +
                                             std::to_string(channels) + " channels; ignored");
                        return false;
                    }
                return !list.empty();
            };
            if (valid(pins.in, "input")) {
                st.inPin[0] = pins.in[0] - 1;
                st.inPin[1] = pins.in[pins.in.size() > 1 ? 1 : 0] - 1;
            }
            // out: the main pair, then the auxiliary outputs' channels (ADR-0021).
            const std::vector<int> mainOut(
                pins.out.begin(),
                pins.out.begin() +
                    static_cast<std::ptrdiff_t>(std::min<std::size_t>(2, pins.out.size())));
            if (valid(mainOut, "output")) {
                st.outPin[0] = mainOut[0] - 1;
                st.outPin[1] = mainOut.size() > 1 ? mainOut[1] - 1 : -1;
            }
            for (std::size_t k = 2; k < pins.out.size(); ++k) {
                int c = pins.out[k];
                if (c < 0 || c > channels) {
                    p.warnings.push_back(fxId.str() + ": output pin " + std::to_string(c) +
                                         " is beyond the track's " + std::to_string(channels) +
                                         " channels; ignored");
                    c = 0;
                }
                st.auxOutPin.push_back(c - 1);
            }
            st.pinned =
                st.inPin[0] != 0 || st.inPin[1] != 1 || st.outPin[0] != 0 || st.outPin[1] != 1;
            if (valid(pins.key, "key")) {
                if (!st.instance || st.instance->sidechainChannels() == 0) {
                    p.warnings.push_back(fxId.str() +
                                         " has no sidechain input; its key pins are ignored");
                } else {
                    for (int c : pins.key) st.keyPins.push_back(c - 1);
                    st.keyed = true;
                }
            }
            if (st.os > 1 && !st.auxOutPin.empty()) {
                p.warnings.push_back(fxId.str() +
                                     ": oversampling is not available with auxiliary outputs; "
                                     "it runs at the project rate");
                st.os = 1;
            }
            if (st.parallel && !n.chain.empty() && (st.pinned || n.auxCount > 0))
                p.warnings.push_back(fxId.str() +
                                     ": parallel is not available with pins or auxiliary "
                                     "channels; it runs in series");
            n.chain.push_back(std::move(st));
        }
        // Input FX (channels only): run on the record input, see processNode.
        if (t.type == model::StripType::Channel)
            for (Id fxId : t.inputChain) n.inputChain.push_back(makeStage(fxId));
        // Takes with FX or envelopes play through a chain of their own (gap log #22),
        // for each take the engine plays (model::takeFxPlays, which modulation.list's
        // inert "take" reads too, ADR-0096 M5), unless the node drops its items.
        for (const auto& e : s.items) {
            const model::Item& it = *e.value;
            if (it.track != n.id || !it.activeTake || n.dropItems ||
                !model::takeFxPlays(s, {*it.activeTake, e.id, it.track}))
                continue;
            const model::Take* take = s.takes.find(*it.activeTake);
            if (!take) continue;
            const bool enveloped =
                std::any_of(s.envelopes.begin(), s.envelopes.end(), [&](auto& en) {
                    return en.value->target.object == *it.activeTake && en.value->active &&
                           !en.value->points.empty();
                });
            if (take->chain.empty() && !enveloped) continue;
            TakeChain tc;
            tc.item = e.id;
            tc.take = *it.activeTake;
            for (Id fxId : take->chain) tc.chain.push_back(makeStage(fxId));
            n.takeChains.push_back(std::move(tc));
        }
        // So does a clip launcher clip's (ADR-0097, amended 2026-11-20).
        // prepare links it to its player (compileClipPlayers); a render
        // without launches drops it (dropClipChains).
        if (t.type == model::StripType::Channel)
            for (const auto& e : s.clips) {
                const model::Clip& clip = *e.value;
                if (clip.track != n.id || !clip.activeTake ||
                    !model::takeFxPlays(s, {*clip.activeTake, e.id, clip.track}))
                    continue;
                const model::Take* take = s.takes.find(*clip.activeTake);
                if (!take) continue;
                const bool enveloped =
                    std::any_of(s.envelopes.begin(), s.envelopes.end(), [&](auto& en) {
                        return en.value->target.object == *clip.activeTake && en.value->active &&
                               !en.value->points.empty();
                    });
                if (take->chain.empty() && !enveloped) continue;
                TakeChain tc;
                tc.item = e.id;
                tc.take = *clip.activeTake;
                tc.clipChain = true;
                for (Id fxId : take->chain) tc.chain.push_back(makeStage(fxId));
                n.takeChains.push_back(std::move(tc));
            }
    }
    for (const Node& n : p.nodes)
        forEachStage(n, [&](const Stage& st) {
            if (st.instance) p.instances.push_back(st.instance);
        });
    std::sort(p.instances.begin(), p.instances.end());
    p.instances.erase(std::unique(p.instances.begin(), p.instances.end()), p.instances.end());
    std::sort(p.modules.begin(), p.modules.end());
    return okStatus();
}

// Edges: children's parent sends, then routes; each target sums its
// inputs in (source order, edge id) order.
void compileEdges(Plan& p, const Session& s, const std::map<Id, std::size_t>& index) {
    struct Pending {
        std::size_t from, to;
        Edge e;
        std::uint64_t key;
    };
    std::vector<Pending> pending;
    for (const auto& e : s.tracks) {
        const model::Track& t = *e.value;
        if (!t.parent || !t.parentSend.enabled) continue;
        Edge ed;
        ed.from = index.at(e.id);
        ed.tap = model::Tap::PostFader;
        pending.push_back({index.at(e.id), index.at(*t.parent), std::move(ed), 0});
    }
    for (const auto& e : s.routes) {
        const model::Route& r = *e.value;
        if (r.to.midiDevice && r.midi) {
            auto route = std::make_shared<HardwareRoute>();
            route->id = e.id;
            route->device = *r.to.midiDevice;
            route->tap = r.tap;
            route->mute = r.mute;
            route->fromChannel = r.midi->fromChannel;
            route->toChannel = r.midi->toChannel;
            const auto from = r.from.module ? s.modules.find(*r.from.module)->rack : *r.from.track;
            route->source = index.at(from);
            auto& source = p.nodes[route->source];
            source.hardwareMidiSource = source.midiSends = true;
            if (r.from.module) {
                const auto& outs = source.rack->notesOut;
                const auto found = std::find_if(outs.begin(), outs.end(), [&](const auto& output) {
                    return output.id == *r.from.module;
                });
                if (found == outs.end()) continue;
                route->rackNotes = static_cast<int>(found - outs.begin());
            }
            p.hardwareMidi.push_back(std::move(route));
            continue;
        }
        if (r.midi && !r.from.midiDevice) {
            std::vector<Id> destinations;
            if (r.to.module) destinations.push_back(*r.to.module);
            if (r.to.track) {
                destinations.push_back(*r.to.track);
                const auto* sourceModule = r.from.module ? s.modules.find(*r.from.module) : nullptr;
                const auto followers = model::midiFollowers(
                    s, *r.to.track,
                    sourceModule ? std::optional<Id>(sourceModule->rack) : r.from.track);
                destinations.insert(destinations.end(), followers.begin(), followers.end());
            }
            for (Id destination : destinations) {
                std::optional<Id> from = r.from.track, to = destination;
                if (r.from.module) from = s.modules.find(*r.from.module)->rack;
                if (destination.kind == model::Kind::Module) to = s.modules.find(destination)->rack;
                if (!from || !to || !index.count(*from) || !index.count(*to)) continue;
                Edge ed;
                ed.midi = true;
                ed.from = index.at(*from);
                ed.route = e.id;
                ed.tap = r.tap;
                ed.midiFrom = r.midi->fromChannel;
                ed.midiTo = r.midi->toChannel;
                ed.muted = r.mute;
                if (r.from.module) {
                    const auto& outs = p.nodes[ed.from].rack->notesOut;
                    const auto at = std::find_if(outs.begin(), outs.end(), [&](const auto& x) {
                        return x.id == *r.from.module;
                    });
                    if (at == outs.end()) continue;
                    ed.rackNotes = static_cast<int>(at - outs.begin());
                }
                if (destination.kind == model::Kind::Module) {
                    const auto& feeds = p.nodes[index.at(*to)].rack->notes;
                    const auto at = std::find_if(feeds.begin(), feeds.end(), [&](const auto& x) {
                        return x.id == destination;
                    });
                    if (at == feeds.end()) continue;
                    ed.midiNotes = static_cast<int>(at - feeds.begin());
                }
                pending.push_back({ed.from, index.at(*to), std::move(ed), 1 + e.id.n});
            }
            continue;
        }
        // Racks (ADR-0062): an Out module into its channel, unity; a send
        // into an In module, at the route's tap, level and pan. An Out into
        // a buss or master is a rack send (ADR-0075), at its level and mute.
        if (r.from.module && r.to.track) {
            const model::RackModule* m = s.modules.find(*r.from.module);
            if (!m || !index.count(m->rack) || !index.count(*r.to.track)) continue;
            const Node& rack = p.nodes[index.at(m->rack)];
            if (!rack.rack) continue;
            const auto& outs = rack.rack->outIds;
            const auto at = std::find(outs.begin(), outs.end(), *r.from.module);
            if (at == outs.end()) continue;  // a missing Out (its type is not known)
            Edge ed;
            ed.from = index.at(m->rack);
            ed.route = e.id;
            ed.rackOut = static_cast<int>(at - outs.begin());
            if (const auto home = model::rackSendHome(s, r)) {
                ed.rackSend = true;
                if (index.count(*home)) {
                    ed.rackHome = static_cast<int>(index.at(*home));
                    ed.homeMute = s.tracks.find(*home)->mute;
                }
                ed.volumeDb = r.volumeDb;
                ed.muted = r.mute;
            }
            pending.push_back({ed.from, index.at(*r.to.track), std::move(ed), 1 + e.id.n});
            continue;
        }
        int rackIn = -1;
        std::optional<Id> toTrack = r.to.fx ? model::trackOfFx(s, *r.to.fx) : r.to.track;
        if (r.to.module) {
            const model::RackModule* m = s.modules.find(*r.to.module);
            if (!m || !index.count(m->rack) || !p.nodes[index.at(m->rack)].rack) continue;
            const auto& ins = p.nodes[index.at(m->rack)].rack->inIds;
            const auto at = std::find(ins.begin(), ins.end(), *r.to.module);
            if (at == ins.end()) continue;
            rackIn = static_cast<int>(at - ins.begin());
            toTrack = m->rack;
        }
        if (!r.from.track || !toTrack) continue;
        Edge ed;
        ed.rackIn = rackIn;
        ed.from = index.at(*r.from.track);
        ed.route = e.id;
        if (r.to.fx) {  // a key route: into that stage's sidechain input (ADR-0018)
            const model::Track& owner = *s.tracks.find(*toTrack);
            ed.stage = static_cast<int>(
                std::find(owner.chain.begin(), owner.chain.end(), *r.to.fx) - owner.chain.begin());
            Stage& st = p.nodes[index.at(*toTrack)].chain[static_cast<std::size_t>(ed.stage)];
            if (!st.instance || st.instance->sidechainChannels() == 0) {
                p.warnings.push_back(e.id.str() + ": " + r.to.fx->str() +
                                     " has no sidechain input; the key route is ignored");
                continue;
            }
            st.keyed = true;
        }
        ed.tap = r.tap;
        ed.volumeDb = r.volumeDb;
        ed.followPan = !r.pan.percent;
        ed.muted = r.mute;
        const model::Track& sourceTrack = *s.tracks.find(*r.from.track);
        ed.pan = r.pan.resolve(sourceTrack.pan);
        ed.source = stripPan(*s.project, sourceTrack);
        const double g = dbToGain(r.volumeDb);
        const PanMatrix pm = panMatrix(ed.panSettings(ed.pan, 0));
        ed.gainL = g * pm.ll;
        ed.gainR = g * pm.rr;
        ed.mono = r.mono;
        ed.invert = r.phaseInvert;
        if (!r.channels.from.empty()) {
            // Main pairs make the matrix; pairs that touch auxiliary channels
            // become links (ADR-0020).
            const int fromChannels = 2 + p.nodes[ed.from].auxCount;
            const int toChannels =
                r.to.fx || r.to.module ? 2 : 2 + p.nodes[index.at(*toTrack)].auxCount;
            float m[2][2] = {{0.0f, 0.0f}, {0.0f, 0.0f}};
            bool anyMain = false;
            for (std::size_t k = 0; k < r.channels.from.size() && k < r.channels.to.size(); ++k) {
                const int from = r.channels.from[k], to = r.channels.to[k];
                if (from < 1 || from > fromChannels || to < 1 || to > toChannels) {
                    p.warnings.push_back(e.id.str() + ": channel " +
                                         std::to_string(std::max(from, to)) +
                                         " is beyond its track's channels; that pair is ignored");
                    continue;
                }
                if (from > 2 || to > 2) {
                    Edge::AuxLink link;
                    link.from = from - 1;
                    link.to = to - 1;
                    ed.auxLinks.push_back(std::move(link));
                    continue;
                }
                m[to - 1][from - 1] += 1.0f;
                anyMain = true;
            }
            ed.auxOnly = !anyMain && !ed.auxLinks.empty();
            ed.mapped = !(m[0][0] == 1 && m[0][1] == 0 && m[1][0] == 0 && m[1][1] == 1);
            std::copy(&m[0][0], &m[0][0] + 4, &ed.map[0][0]);
        }
        pending.push_back({ed.from, index.at(*toTrack), std::move(ed), 1 + e.id.n});
    }
    std::sort(pending.begin(), pending.end(), [](const Pending& a, const Pending& b) {
        return a.to != b.to ? a.to < b.to : a.from != b.from ? a.from < b.from : a.key < b.key;
    });
    for (auto& pe : pending) {
        p.nodes[pe.to].in.push_back(p.edges.size());
        pe.e.to = pe.to;
        p.edges.push_back(std::move(pe.e));
    }
}

// Modulation routes (ADR-0096), in route id order. Every route is an
// edge, enabled or not (amendment M-l).
void compileModulations(Plan& p, const Session& s, const std::map<Id, std::size_t>& index) {
    for (const auto& e : s.modulations) {
        const model::Modulation& m = *e.value;
        const model::RackModule* module = s.modules.find(m.source.module);
        const auto target = model::modulationTargetNode(s, m.target);
        if (!module || !target || !index.count(module->rack) || !index.count(*target)) continue;
        ModEdge me;
        me.route = e.id;
        me.from = index.at(module->rack);
        me.to = index.at(*target);
        me.fromId = module->rack;
        me.toId = *target;
        me.target = m.target;
        me.depth = m.depth;
        me.enabled = m.enabled;
        for (int i = 0; i < rack::host::kModOutInputs; ++i)
            if (m.source.input == "in_" + std::to_string(i + 1)) me.input = i;
        if (const RackNode* rack = p.nodes[me.from].rack.get()) {
            const auto at =
                std::find(rack->modOutIds.begin(), rack->modOutIds.end(), m.source.module);
            if (at != rack->modOutIds.end())
                me.modOut = static_cast<int>(at - rack->modOutIds.begin());
        }
        if (me.modOut < 0) {
            me.inert = true;
            p.warnings.push_back(e.id.str() + ": its Mod Out " + m.source.module.str() +
                                 " is not available; the modulation is inert");
        }
        if (m.target.object.kind == Kind::Fx && s.tracks.find(*target)->freeze) {
            me.inert = true;  // the print plays, and the plan holds no chain
        } else if (m.target.object.kind == Kind::Fx) {
            const model::Track& owner = *s.tracks.find(*target);
            const auto in = std::find(owner.chain.begin(), owner.chain.end(), m.target.object);
            const auto input =
                std::find(owner.inputChain.begin(), owner.inputChain.end(), m.target.object);
            if (in != owner.chain.end()) {
                me.stage = static_cast<int>(in - owner.chain.begin());
            } else if (input != owner.inputChain.end()) {
                me.inputStage = static_cast<int>(input - owner.inputChain.begin());
            } else if (const auto where = model::takeFxOwner(s, m.target.object)) {
                // A take FX (ADR-0096 M5): the chain the plan compiled for
                // its take, if it plays it.
                const auto& chains = p.nodes[me.to].takeChains;
                for (std::size_t c = 0; c < chains.size() && me.takeChain < 0; ++c) {
                    if (chains[c].take != where->take) continue;
                    for (std::size_t k = 0; k < chains[c].chain.size(); ++k)
                        if (chains[c].chain[k].fx == m.target.object) {
                            me.takeChain = static_cast<int>(c);
                            me.takeStage = static_cast<int>(k);
                        }
                }
                me.unplayed = me.takeChain < 0;
                if (me.takeChain >= 0 && chains[static_cast<std::size_t>(me.takeChain)].clipChain)
                    p.nodes[me.to].modClipChain = true;  // its launches enter early (G1)
            }
        } else if (s.tracks.contains(*target) && s.tracks.find(*target)->freeze) {
            me.inert = true;  // a frozen track's routes are inert (ADR-0096 "Freeze")
        }
        p.nodes[me.to].modIn.push_back(p.modEdges.size());
        p.modEdges.push_back(std::move(me));
    }
}

// Solo (model::soloSilencedTracks, which the readouts share). A rack is
// heard through its channels.
void compileSolo(Plan& p, const Session& s) {
    const std::set<Id> silenced = model::soloSilencedTracks(s);
    for (Node& n : p.nodes)
        if (!n.rack) n.soloSilenced = silenced.contains(n.id);
}

// The master playrate, as an external sync chases it (ADR-0071).
void compilePlayrate(Plan& p, const Session& s, const SyncOverrides* sync) {
    p.masterPlayrate = s.project->playrate;
    p.rateEnabled = p.masterPlayrate.rate != 1 || model::activePlayrateEnvelope(s).has_value();
    if (sync) p.syncPlan = true;
    if (sync && sync->rate) {
        // External sync chases with the live rate, pitch preserved (ADR-0071).
        p.syncRate = true;
        p.rateEnabled = true;
        p.masterPlayrate.preservePitch = true;
        p.masterPlayrate.rate = std::clamp(p.masterPlayrate.rate * sync->rateScale,
                                           model::kMinPlayrate, model::kMaxPlayrate);
    }
    // Sources read by stretch converters (the rate setup in prepare).
    p.rateStretch =
        p.rateEnabled && p.masterPlayrate.preservePitch &&
        (p.masterPlayrate.rate != 1 || model::activePlayrateEnvelope(s).has_value() || p.syncRate);
}

// Envelopes on mixer targets and plugin parameters.
Automation compileEnvelope(const Session& s, Id id, const model::Envelope& env, double rate,
                           std::int64_t origin) {
    const auto anchor = [&](const model::EnvPoint& pt) {
        const double sec =
            env.timebase == model::Timebase::Time ? pt.pos : s.timeMap->secondsAt(pt.pos);
        return Automation::Pt{time::samplesAt(sec, rate) - origin, pt.value, pt.shape, pt.tension};
    };
    std::vector<model::EnvelopeCut> cuts;
    const auto played =
        env.target.object.kind == Kind::Take
            ? env.points
            : model::effectivePoints(s, id, model::mixerEnvelope(env.target) ? &cuts : nullptr);
    Automation curve;
    curve.points.reserve(played.size());
    for (const auto& pt : played) curve.points.push_back(anchor(pt));
    curve.originals.reserve(cuts.size());
    for (const auto& cut : cuts) {
        const auto a = anchor(env.points[cut.original]);
        const auto b = anchor(env.points[cut.original + 1]);
        if (a.sample >= b.sample) continue;
        curve.originals.push_back({a, b});
        curve.points[cut.segment].original = static_cast<std::uint32_t>(curve.originals.size());
    }
    return curve;
}

void compileEnvelopes(Plan& p, const Session& s, const std::map<Id, std::size_t>& index,
                      std::int64_t origin) {
    for (const auto& e : s.envelopes) {
        const model::Envelope& env = *e.value;
        if (!env.active) continue;
        auto a = compileEnvelope(s, e.id, env, p.rate, origin);
        if (!a.active()) continue;
        const Id o = env.target.object;
        const std::string& param = env.target.param;
        Automation* slot = nullptr;
        if (o.kind == Kind::Track && index.count(o)) {
            Node& n = p.nodes[index.at(o)];
            slot = param == "playrate" && o == model::kMaster ? &p.rateEnvelope
                   : param == "volume"                        ? &n.autoVolume
                   : param == "pan"                           ? &n.autoPan
                   : param == "width"                         ? &n.autoWidth
                   : param == "pan_left"                      ? &n.autoPanLeft
                   : param == "pan_right"                     ? &n.autoPanRight
                   : param == "pan_boost"                     ? &n.autoPanBoost
                   : param == "mute"                          ? &n.autoMute
                                                              : nullptr;
        } else if (o.kind == Kind::Route) {
            if (param == "mute")
                for (auto& route : p.hardwareMidi)
                    if (route->id == o) route->muteCurve = a;
            for (Edge& ed : p.edges)
                if (ed.route == o) {
                    Automation* curve = param == "volume" ? &ed.autoVolume
                                        : param == "pan"  ? &ed.autoPan
                                        : param == "mute" ? &ed.autoMute
                                                          : nullptr;
                    if (curve) *curve = a;
                }
            continue;
        } else if (o.kind == Kind::Take) {
            // Positions are item-relative beats: they move with the item.
            for (Node& n : p.nodes)
                for (TakeChain& tc : n.takeChains) {
                    if (tc.take != o) continue;
                    if (tc.clipChain) {
                        // A clip's, wherever it plays (ADR-0097, amended
                        // 2026-11-20): from its start, in beats on a MIDI
                        // clip (kClipBeatTicks) and seconds on an audio one
                        // (samples).
                        const model::Clip* clip = s.clips.find(tc.item);
                        const bool midi = clip && clip->kind == model::ClipKind::Midi;
                        a.points.clear();
                        for (const model::EnvPoint& pt : env.points)
                            a.points.push_back({midi ? std::llround(pt.pos * kClipBeatTicks)
                                                     : time::samplesAt(pt.pos, p.rate),
                                                pt.value, pt.shape, pt.tension});
                        slot = param == "volume" ? &tc.volume
                               : param == "pan"  ? &tc.pan
                               : param == "mute" ? &tc.mute
                                                 : nullptr;
                        continue;
                    }
                    const model::Item* item = s.items.find(tc.item);
                    if (!item) continue;
                    const double startBeat = model::itemSpan(s, *item).startBeat;
                    a.points.clear();
                    for (const model::EnvPoint& pt : env.points)
                        a.points.push_back(
                            {time::samplesAt(s.timeMap->secondsAt(startBeat + pt.pos), p.rate) -
                                 origin,
                             pt.value, pt.shape, pt.tension});
                    slot = param == "volume" ? &tc.volume
                           : param == "pan"  ? &tc.pan
                           : param == "mute" ? &tc.mute
                                             : nullptr;
                }
            if (!slot) continue;  // an inactive take's, or not one the engine plays
        } else if (o.kind == Kind::Group) {
            continue;  // compiled below as per-consumer VCA controls
        } else if (o.kind == Kind::Fx) {
            continue;  // resolved after servicing/activation in prepare()
        } else if (o.kind == Kind::Module) {
            continue;  // compiled with its rack (compileRack)
        }
        if (slot)
            *slot = std::move(a);
        else
            p.warnings.push_back(e.id.str() + ": automation of " + o.str() + " " + param +
                                 " is not rendered yet");
    }
}

// Input monitoring and the live region (ADR-0014): an armed track monitors
// its record input when monitor is on or auto (auto, tape style, only while
// stopped or recording: processNode decides per block); whatever it feeds
// is live too (nodes are in topological order, so one pass propagates).
void compileLiveRegion(Plan& p, const Session& s, const std::vector<model::Id>* keepLive,
                       const SyncOverrides* sync) {
    // What monitoring reaches (a node's own device input, MIDI or notes, and
    // what that feeds through edges and modulation), keepLive aside: for
    // monitoredOutputs below. `n.live` is the node's own reason when called.
    std::vector<char> reached(p.nodes.size(), 0);
    const auto reach = [&](const Node& n) {
        bool r = n.live;
        for (std::size_t e : n.in) r = r || reached[p.edges[e].from];
        for (std::size_t me : n.modIn) r = r || reached[p.modEdges[me].from];
        reached[static_cast<std::size_t>(&n - p.nodes.data())] = r;
    };
    for (Node& n : p.nodes) {
        if (n.rack) {
            // A rack playing a device's MIDI is live, as a monitored track.
            n.live =
                n.hardwareMidiSource ||
                std::any_of(n.rack->notes.begin(), n.rack->notes.end(), [](const NotesFeed& f) {
                    return f.device.has_value() || f.sourceDevice.has_value();
                });
            reach(n);
            for (std::size_t e : n.in) n.live = n.live || p.nodes[p.edges[e].from].live;
            for (std::size_t me : n.modIn) n.live = n.live || p.nodes[p.modEdges[me].from].live;
            if (!n.live && keepLive && std::binary_search(keepLive->begin(), keepLive->end(), n.id))
                n.live = p.heldLive = true;
            p.anyLive = p.anyLive || n.live;
            continue;
        }
        const model::Track& t = *s.tracks.find(n.id);
        const bool monitoring = t.record.armed && t.record.monitor != model::Monitor::Off;
        n.tapeAuto = t.record.monitor == model::Monitor::Auto;
        if (t.record.armed && t.record.input && !n.inputChain.empty())
            if (const model::Route* in = s.routes.find(*t.record.input); in && in->from.hwChannels)
                for (int ch : *in->from.hwChannels) n.recordInputs.push_back(ch - 1);
        if (t.record.armed && t.record.input)
            if (const auto* input = s.routes.find(*t.record.input))
                n.recordRack = input->from.module.has_value();
        if (monitoring && t.record.input)
            if (const model::Route* in = s.routes.find(*t.record.input)) {
                if (in->from.hwChannels)
                    for (int ch : *in->from.hwChannels) n.monitorInputs.push_back(ch - 1);
            }
        if (monitoring)
            if (const auto* in = model::midiInputRoute(s, n.id); in && !in->mute)
                n.midiIn = Node::MidiIn{*in->from.midiDevice, in->midi ? in->midi->fromChannel : 0,
                                        in->midi ? in->midi->toChannel : 0, 0};
        n.live = n.hardwareMidiSource || !n.monitorInputs.empty() || n.midiIn.has_value() ||
                 !n.recordInputs.empty() || n.recordRack;
        // Recording Note Out consumes its delivered events on the callback.
        // Keep source and destination together even with monitoring off.
        if (t.record.armed && (t.record.mode == model::RecordMode::MidiOverdub ||
                               t.record.mode == model::RecordMode::MidiReplace))
            for (std::size_t edge : n.in) n.live = n.live || p.edges[edge].midi;
        reach(n);
        for (std::size_t e : n.in) n.live = n.live || p.nodes[p.edges[e].from].live;
        for (std::size_t me : n.modIn) n.live = n.live || p.nodes[p.modEdges[me].from].live;
        if (!n.live && keepLive && std::binary_search(keepLive->begin(), keepLive->end(), n.id))
            n.live = p.heldLive = true;
        p.anyLive = p.anyLive || n.live;
    }
    // The device channels of the masters monitoring reaches (the order is
    // topological for edges and modulation alike): before sync and the
    // masters' promotion below make nodes live for other reasons, and
    // without keepLive, which while the transport plays holds every node the
    // previous plan ran live, its promoted masters too. The callback's
    // transport de-click leaves these channels alone.
    const auto monitored = [&](int channel) {
        if (channel >= 0 && channel < 64) p.monitoredOutputs |= std::uint64_t{1} << channel;
    };
    for (const OutputTap& o : p.outputs)
        if (reached[o.node]) {
            monitored(o.left);
            monitored(o.right);
        }
    // External sync runs the whole graph in the callback, as monitoring
    // does for what it reaches, so transport and rate changes are heard after
    // the device's latency rather than the render-ahead (ADR-0071).
    if (sync && sync->allLive)
        for (Node& n : p.nodes) n.live = p.anyLive = true;
    // The master is the output: live whenever anything is (even a monitored
    // track that feeds nothing).
    if (p.anyLive) {
        p.nodes[p.mainMaster].live = true;
        // Every master the device plays: the callback writes their output.
        for (const OutputTap& o : p.outputs) p.nodes[o.node].live = true;
        // A main-master key may feed later strips, which must stay with the live executor.
        for (Node& n : p.nodes)
            for (std::size_t edge : n.in) n.live = n.live || p.nodes[p.edges[edge].from].live;
        // Auxiliary links do not cross the frontier (its rings carry the main
        // pair): a strip that feeds a live strip's aux channels, or is fed
        // from aux into a live one, plays live too, and what it feeds.
        std::vector<std::size_t> pulledLive;  // racks a modulation target made live
        for (bool changed = true; changed;) {
            changed = false;
            for (const Edge& e : p.edges)
                if ((!e.auxLinks.empty() || e.midi) && !p.nodes[e.from].live) {
                    const auto to = static_cast<std::size_t>(
                        std::find_if(p.nodes.begin(), p.nodes.end(),
                                     [&](const Node& n) {
                                         return std::find(n.in.begin(), n.in.end(),
                                                          static_cast<std::size_t>(
                                                              &e - p.edges.data())) != n.in.end();
                                     }) -
                        p.nodes.begin());
                    if (to < p.nodes.size() && p.nodes[to].live) {
                        p.nodes[e.from].live = true;
                        changed = true;
                    }
                }
            for (Node& n : p.nodes)
                for (std::size_t edge : n.in)
                    if (!n.live && p.nodes[p.edges[edge].from].live) {
                        n.live = true;
                        changed = true;
                    }
            // A modulation edge carries no audio, so it cannot cross the
            // frontier: source and target run in one executor (ADR-0096).
            for (const ModEdge& me : p.modEdges) {
                Node& source = p.nodes[me.from];
                Node& target = p.nodes[me.to];
                if (target.live && !source.live) {
                    source.live = changed = true;
                    if (std::find(pulledLive.begin(), pulledLive.end(), me.from) ==
                        pulledLive.end()) {
                        pulledLive.push_back(me.from);
                        p.warnings.push_back(me.route.str() + ": " + me.fromId.str() +
                                             " plays live because its target " + me.toId.str() +
                                             " does (modulation.live)");
                    }
                }
                if (source.live && !target.live) target.live = changed = true;
            }
        }
    }
}

// Compile each control once, then copy its curves to independent consumers.
Status compileControls(Plan& p, const Session& s, std::int64_t origin,
                       std::map<Id, VcaControl>& controls) {
    for (const auto& e : s.groups) {
        if (!e.value->vca) continue;
        VcaControl v;
        v.volumeDb = e.value->vca->volumeDb;
        v.mute = e.value->vca->mute;
        v.slot = static_cast<std::uint32_t>(p.mix->vcaIds.size());
        p.mix->vcaIds.push_back(e.id);
        for (const auto& lane : s.envelopes) {
            if (lane.value->target.object != e.id || !lane.value->active) continue;
            Automation& curve = lane.value->target.param == "volume" ? v.volume : v.gate;
            curve = compileEnvelope(s, lane.id, *lane.value, p.rate, origin);
        }
        controls.emplace(e.id, std::move(v));
    }
    std::size_t controlPoints = 0;
    for (Node& n : p.nodes)
        for (Id id : model::vcaControllers(s, n.id)) {
            const auto& v = controls.at(id);
            controlPoints += v.volume.points.size() + v.gate.points.size();
            if (controlPoints > 1000000)
                return Error("automation.budget", "VCA consumers exceed one million curve points",
                             "/groups", "reduce VCA automation points or membership");
            n.vcas.values.push_back(v);
        }
    for (Edge& e : p.edges) {
        if (e.stage >= 0) {
            e.stripPan = p.nodes[e.from].autoPan;
            e.stripWidth = p.nodes[e.from].autoWidth;
            e.stripPanLeft = p.nodes[e.from].autoPanLeft;
            e.stripPanRight = p.nodes[e.from].autoPanRight;
            e.stripPanBoost = p.nodes[e.from].autoPanBoost;
            continue;
        }
        if (e.auxOnly) continue;  // nothing reaches the main pair
        if (e.midi) {
            e.stripMute = p.nodes[e.from].autoMute;
            if (e.tap == model::Tap::PostFader) {
                e.vcas = p.nodes[e.from].vcas;
                for (auto& vca : e.vcas.values) {
                    vca.volume.points.clear();  // MIDI follows mute, never audio gain
                    vca.volumeDb = 0;
                    controlPoints += vca.gate.points.size();
                }
                if (controlPoints > 1000000)
                    return Error("automation.budget", "MIDI sends exceed the VCA curve budget",
                                 "/groups", "reduce VCA mute automation or MIDI fan-out");
            }
            continue;
        }
        if (e.rackSend) {  // ADR-0075: run by the rack, after its Out
            p.nodes[e.from].out.push_back(static_cast<std::size_t>(&e - p.edges.data()));
            if (e.rackHome >= 0) {
                const Node& home = p.nodes[static_cast<std::size_t>(e.rackHome)];
                e.homeSilenced = home.soloSilenced;
                e.stripMute = home.autoMute;
                e.vcas = home.vcas;
            }
            for (auto& vca : e.vcas.values) {
                vca.volume.points.clear();  // a rack send follows mute, never the fader
                vca.volumeDb = 0;
                controlPoints += vca.gate.points.size();
            }
            if (controlPoints > 1000000)
                return Error("automation.budget", "rack sends exceed the VCA curve budget",
                             "/groups", "reduce VCA mute automation or rack sends");
            e.staticGain = sendGain(e.volumeDb, model::Tap::PreFader, 0);
            continue;
        }
        if (e.rackOut >= 0) continue;  // a rack's Out: its audio as is
        // A modulated level moves, so it takes the encoder (ADR-0096, M-i).
        const bool modulated =
            e.route && std::any_of(s.modulations.begin(), s.modulations.end(), [&](const auto& m) {
                return m.value->target.object == *e.route && m.value->target.param == "volume";
            });
        e.encode = e.rackIn >= 0 || e.tap != model::Tap::PostFader || e.volumeDb != 0 ||
                   !e.followPan || e.mono || e.invert || e.mapped || e.muted ||
                   e.autoVolume.active() || e.autoPan.active() || e.autoMute.active() || modulated;
        if (!e.encode) continue;
        Node& source = p.nodes[e.from];
        source.out.push_back(static_cast<std::size_t>(&e - p.edges.data()));
        if (e.tap == model::Tap::PostFader) {
            for (const auto& v : source.vcas.values)
                controlPoints += v.volume.points.size() + v.gate.points.size();
            if (controlPoints > 1000000)
                return Error("automation.budget", "VCA consumers exceed one million curve points",
                             "/groups", "reduce VCA automation points or sends");
            e.vcas = source.vcas;
        }
        e.stripVolume = source.autoVolume;
        e.stripPan = source.autoPan;
        e.stripWidth = source.autoWidth;
        e.stripPanLeft = source.autoPanLeft;
        e.stripPanRight = source.autoPanRight;
        e.stripPanBoost = source.autoPanBoost;
        e.stripMute = source.autoMute;
        e.staticGain = sendGain(e.volumeDb, e.tap, source.volumeDb);
        const auto salt = std::rotl(source.id.n, 32) ^ ((e.route->n << 3) | 3);
        // A send into a rack is never console encoded (rack.md §2.4).
        e.encoder.init(console9::seedsFor(s.project->seed, salt),
                       e.rackIn >= 0 ? model::ConsoleAlgorithm::None : p.consoleEncode);
    }
    return okStatus();
}

// Mix-value banks (ADR-0060): size all four immutable banks and fill the
// initial published bank with all compiled defaults until a publication.
void fillMixSlots(Plan& p, const std::map<Id, VcaControl>& controls) {
    MixSlots& mix = *p.mix;
    for (auto& bank : mix.banks) {
        bank.strips.assign(p.nodes.size(), {});
        bank.routes.assign(p.edges.size(), {});
        bank.hardware.assign(p.hardwareMidi.size(), {});
        bank.vcas.assign(mix.vcaIds.size(), {});
        bank.modulations.assign(p.modEdges.size(), {});
    }
    MixSlots::Bank& bank = mix.current();
    for (std::size_t i = 0; i < p.modEdges.size(); ++i) {
        bank.modulations[i].depth = p.modEdges[i].depth;
        bank.modulations[i].enabled = p.modEdges[i].enabled;
    }
    for (std::size_t i = 0; i < p.nodes.size(); ++i) {
        const Node& n = p.nodes[i];
        MixSlots::StripValue& slot = bank.strips[i];
        slot.mute = n.mute;
        slot.soloSilenced = n.soloSilenced;
        slot.volumeDb = n.volumeDb;
        slot.pan = n.pan;
        slot.width = n.panSettings.width;
        slot.panLeft = n.panSettings.left;
        slot.panRight = n.panSettings.right;
        slot.holdVolume = n.holdVolume;
        slot.holdPan = n.holdPan;
        slot.holdWidth = n.holdWidth;
        slot.holdPanLeft = n.holdPanLeft;
        slot.holdPanRight = n.holdPanRight;
        slot.holdPanBoost = n.holdPanBoost;
    }
    for (std::size_t i = 0; i < p.edges.size(); ++i) {
        const Edge& e = p.edges[i];
        MixSlots::RouteValue& slot = bank.routes[i];
        slot.mute = e.muted;
        slot.volumeDb = e.volumeDb;
        slot.pan = e.pan;
        slot.holdVolume = e.holdVolume;
        slot.holdPan = e.holdPan;
    }
    for (std::size_t i = 0; i < p.hardwareMidi.size(); ++i)
        bank.hardware[i].mute = p.hardwareMidi[i]->mute;
    for (const auto& [id, v] : controls) {
        bank.vcas[v.slot].volumeDb = v.volumeDb;
        bank.vcas[v.slot].mute = v.mute;
        bank.vcas[v.slot].holdVolume = v.hold;
    }
}
}  // namespace

Result<Plan> compile(const Session& s, InstancePool& pool, double startSeconds, std::uint32_t block,
                     double rate, const std::vector<model::Id>* keepLive,
                     std::span<const RecordingMaster> recording, const SyncOverrides* sync) {
    SUPPLE_TRY(model::validateFrozenState(s));
    Plan p;
    p.sessionVersion = s.version;
    p.pool = &pool;
    p.consoleEncode = s.project->consoleEncode;
    p.consoleDecode = s.project->consoleDecode;
    p.rate = rate > 0 ? rate : s.project->sampleRate;
    p.smoothFrames = static_cast<std::uint32_t>(std::max(1.0, std::round(0.010 * p.rate)));
    p.block = block;
    p.startSeconds = startSeconds;
    p.timeMap = s.timeMap;
    auto order = topoOrder(s);
    if (!order) return std::move(order).error();
    std::map<Id, std::size_t> index;
    for (std::size_t i = 0; i < order->size(); ++i) index[(*order)[i]] = i;
    p.mainMaster = index.at(model::kMaster);
    for (Id m : s.project->masters) {  // ADR-0056
        const auto channels = model::hardwareOutputs(*s.tracks.find(m), m);
        if (channels.empty()) continue;
        p.outputs.push_back(
            {index.at(m), channels[0] - 1, channels.size() > 1 ? channels[1] - 1 : -1});
    }
    SUPPLE_TRY(compileNodes(p, s, pool, *order, startSeconds, recording));
    compileEdges(p, s, index);
    compileModulations(p, s, index);
    compileSolo(p, s);
    compilePlayrate(p, s, sync);
    const std::int64_t origin = time::samplesAt(startSeconds, p.rate);
    compileEnvelopes(p, s, index, origin);
    compileLiveRegion(p, s, keepLive, sync);
    std::map<Id, VcaControl> controls;
    SUPPLE_TRY(compileControls(p, s, origin, controls));
    for (const Edge& edge : p.edges)
        if (edge.stage >= 0 && edge.tap == model::Tap::PostFader)
            p.nodes[edge.from].postKeyed = true;
    SUPPLE_TRY(checkStrips(p));
    fillMixSlots(p, controls);
    indexForCarry(p);
    return p;
}

Status checkStrips(const Plan& p) {
    for (std::size_t i = 0; i < p.nodes.size(); ++i) {
        const Node& n = p.nodes[i];
        if (n.decodeInput != (n.type != model::StripType::Channel) ||
            n.master != (n.type == model::StripType::Master))
            return Error("engine.strip_order", "implicit track stages disagree with its type", {},
                         "report this track-type compiler inconsistency with the project and "
                         "session.describe; a valid track should not fail this check");
        // Items play on channels before the chain and on masters after the
        // plain stage (ADR-0057): never into a summing input, never on a buss.
        if (n.postItems != n.master ||
            (n.type == model::StripType::Buss && (n.hasItems() || !n.events.empty())))
            return Error("engine.strip_order", "items are placed where the track type forbids", {},
                         "report this track-type compiler inconsistency with the project and "
                         "session.describe; a valid track should not fail this check");
        for (std::size_t ei : n.in) {
            if (ei >= p.edges.size())
                return Error("engine.strip_edge", "missing input edge", {},
                             "report this routing compiler inconsistency with the project and "
                             "session.describe, including the affected routes from route.list");
            const Edge& e = p.edges[ei];
            if (e.from >= i)
                return Error("engine.strip_edge", "input is not topologically ordered", {},
                             "report this routing compiler inconsistency with the project and "
                             "session.describe, including the affected routes from route.list");
            // Racks (ADR-0062): an Out module's audio enters its channel as is;
            // a send into an In module is linear, through its own encoder.
            if (e.midi) continue;
            if (e.rackOut >= 0 || e.rackIn >= 0) {
                // A channel takes an Out as its input; a summing strip, as
                // a rack send after its decode (ADR-0075).
                if ((e.rackOut >= 0) == e.encode || (e.rackIn >= 0) != bool(n.rack) ||
                    (e.rackOut >= 0 && !p.nodes[e.from].rack) ||
                    (e.rackOut >= 0 && e.rackSend != n.decodeInput) ||
                    (e.rackSend && e.rackOut < 0))
                    return Error("engine.strip_edge", "a rack's edges are its In and Out modules'",
                                 {},
                                 "report this routing compiler inconsistency with the project and "
                                 "session.describe, including the affected routes from route.list");
                continue;
            }
            if (e.stage >= 0) {
                if (static_cast<std::size_t>(e.stage) >= n.chain.size() || e.encode)
                    return Error("engine.strip_edge", "key routes must bypass send encoders", {},
                                 "report this routing compiler inconsistency with the project and "
                                 "session.describe, including the affected routes from route.list");
                continue;
            }
            if (e.auxOnly) {  // linear links into auxiliary channels (ADR-0020)
                if (e.encode)
                    return Error("engine.strip_edge", "aux-only routes are not encoded", {},
                                 "report this routing compiler inconsistency with the project and "
                                 "session.describe, including the affected routes from route.list");
                continue;
            }
            if (e.encode &&
                std::count(p.nodes[e.from].out.begin(), p.nodes[e.from].out.end(), ei) != 1)
                return Error("engine.strip_edge", "send encoder is not owned by its source", {},
                             "report this routing compiler inconsistency with the project and "
                             "session.describe, including the affected routes from route.list");
            if (!n.decodeInput || p.nodes[e.from].master ||
                (!e.encode && (e.tap != model::Tap::PostFader || e.volumeDb != 0 || !e.followPan ||
                               e.mono || e.invert || e.mapped || e.muted || e.autoVolume.active() ||
                               e.autoPan.active() || e.autoMute.active())))
                return Error("engine.strip_edge",
                             "summing inputs require an unmodified Channel output", {},
                             "report this routing compiler inconsistency with the project and "
                             "session.describe, including the affected routes from route.list");
        }
    }
    return okStatus();
}

}  // namespace supple::engine::detail
