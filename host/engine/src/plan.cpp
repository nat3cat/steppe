// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A plan across transport moves and plan swaps (plan.h): locating, carrying
// state into a new plan, and publishing and syncing mix values.
#include "plan_internal.h"

#include <algorithm>
#include <atomic>
#include <cassert>
#include <set>

#include "hardware_midi.h"
#include "rack_runtime.h"
#include "supple/model/groups.h"

namespace supple::engine::detail {

namespace {
std::atomic<std::uint64_t> gChunkRings{0};
}
std::uint64_t chunkRingAllocations() { return gChunkRings.load(std::memory_order_relaxed); }
void countChunkRing() { gChunkRings.fetch_add(1, std::memory_order_relaxed); }

namespace {
void locateEdge(Edge& edge, bool restart) SUPPLE_RT {
    if (restart || !edge.preserveDelayOnLocate) edge.delay.clear();
    edge.preserveDelayOnLocate = false;
    for (auto& link : edge.auxLinks) {
        if (restart || !link.preserveDelayOnLocate) link.delay.clear();
        link.preserveDelayOnLocate = false;
    }
}
}  // namespace

void locateTake(Node& n, TakeChain& tc, std::int64_t pos, bool wrap, bool keepPlaying) SUPPLE_RT {
    // A seek (not a wrap, nor a handoff that keeps playing) also takes
    // the notes between it and the chain's look-ahead (its events run
    // `latency` early): they are due, and play at once, late, as the
    // rate path's first window takes them (rateEvents).
    const std::int64_t ahead = std::min<std::int64_t>(0, n.itemShift - tc.latency);
    const auto it = std::lower_bound(
        tc.events.begin(), tc.events.end(), !wrap && !keepPlaying ? pos + ahead : pos,
        [](const TimedEvent& e, std::int64_t x) { return e.sample < x; });
    tc.nextEvent = static_cast<std::size_t>(it - tc.events.begin());
    if (!wrap) tc.rateEventFresh = !keepPlaying;
    for (Automation* a : {&tc.volume, &tc.pan, &tc.mute}) a->cursor = 0;
    for (Stage& st : tc.chain) {
        if (!wrap && !keepPlaying) {
            st.voices.clear();
            st.sleeping = false;
        }
        if (!wrap && !st.preserveDryOnLocate) clearStageDelays(st);
        st.preserveDryOnLocate = false;
        for (ParamLane& ln : st.lanes) {
            ln.curve.cursor = 0;
            ln.lastSent = std::numeric_limits<double>::quiet_NaN();
            if (!wrap && !keepPlaying) ln.gesture = ln.latched = false;  // see locateNode
        }
    }
    if (wrap) {
        // Wrapped early (unityTakeEvents): what it held ended there, and
        // the loop start's notes it took since play on.
        tc.releaseHeld = tc.aheadFrom == INT64_MIN;
        tc.aheadFrom = INT64_MIN;
    } else if (!keepPlaying) {  // a seek: fresh at the next entry
        tc.held.fill(0);
        tc.active = false;
        tc.aheadFrom = INT64_MIN;
    }
}

namespace {
void locateTakes(Node& n, std::int64_t pos, bool wrap, bool keepPlaying = false) SUPPLE_RT {
    for (TakeChain& tc : n.takeChains) locateTake(n, tc, pos, wrap, keepPlaying);
}
// A rack's plug-in stages at a locate, as a chain's: what they hold outside
// the plug-in starts afresh unless a swap just carried it (their notes are
// their modules', which locateRack and the module restart look after). A
// loop wrap (wrapTo) keeps it.
// A run starts (ADR-0096): the node's next block sends every modulated
// slot at its first frame. Not on a handoff or an adoption, which continue
// in place as the grid does.
void restartModulation(Node& n) SUPPLE_RT {
    const auto restart = [](std::vector<Stage>& chain) {
        for (Stage& st : chain) {
            st.modRunStart = true;
            for (ModParam& m : st.mods) m.stale = true;
        }
    };
    restart(n.inputChain);
    restart(n.chain);
    // Its take chains too (ADR-0096 M5; review round 213 at the take-fx
    // merge: a seek while playing, or a pause, seek and play, sent a take
    // FX nothing up to the next grid point).
    for (TakeChain& tc : n.takeChains) restart(tc.chain);
}

void locateRackStages(Node& n) SUPPLE_RT {
    for (Stage& st : n.rackStages) {
        if (!st.preserveDryOnLocate) clearStageDelays(st);
        st.preserveDryOnLocate = false;
    }
}
}  // namespace

void startModulationRun(Plan& p) SUPPLE_RT {
    for (Node& n : p.nodes) restartModulation(n);
}

// The one seek on the audio path: locateClass and locate run it per node.
void locateNode(Plan& p, Node& n, std::int64_t pos, bool restartConsole) SUPPLE_RT {
    if (n.rack) locateRack(n, pos, restartConsole, restartConsole);
    locateTakes(n, pos, false, !restartConsole);  // adoption keeps takes playing
    auto it = std::lower_bound(n.events.begin(), n.events.end(), pos,
                               [](const TimedEvent& e, std::int64_t x) { return e.sample < x; });
    n.nextEvent = static_cast<std::size_t>(it - n.events.begin());
    n.rateEventFresh = restartConsole;
    // A seek relocates a launched clip (not a handoff, which continues in
    // place): a loop clip then plays by its phase before its anchor
    // (engine.md §3.1). The in-callback executor's seek, once a copy of this
    // that skipped it, left silent a clip the renderer played by its phase
    // (F6).
    if (restartConsole) launchRelocated(n);
    if (restartConsole) {
        resetTrackMidi(n);
        n.encoder.reset();
        n.keyEncoder.reset();
        n.keyFader.reset();
        n.decoder.reset();
        n.fader.reset();
        n.utility.reset();
    }
    for (std::size_t ei : n.out) {
        Edge& e = p.edges[ei];
        if (restartConsole) {
            e.encoder.reset();
            e.fader.reset();
        }
        for (Automation* a :
             {&e.autoVolume, &e.autoPan, &e.autoMute, &e.stripVolume, &e.stripWidth,
              &e.stripPanLeft, &e.stripPanRight, &e.stripPanBoost, &e.stripPan, &e.stripMute})
            a->cursor = 0;
        e.vcas.reset();
    }
    if (restartConsole && !n.releaseHeld) n.held.fill(0);
    for (Automation* a : {&n.autoVolume, &n.autoPan, &n.autoWidth, &n.autoPanLeft, &n.autoPanRight,
                          &n.autoPanBoost, &n.autoMute})
        a->cursor = 0;
    n.vcas.reset();
    locateRackStages(n);
    if (restartConsole) restartModulation(n);
    for (Stage& st : n.chain) {
        if (restartConsole && !n.releaseHeld) {
            st.voices.clear();
            st.sleeping = false;
        }
        if (!st.preserveDryOnLocate) clearStageDelays(st);
        st.preserveDryOnLocate = false;
        for (ParamLane& ln : st.lanes) {
            ln.curve.cursor = 0;
            ln.lastSent = std::numeric_limits<double>::quiet_NaN();  // resend at once
            // A start or a seek ends this executor's own write holds (ADR-0061,
            // amended): a stopped renderer never ran the stage to see the stop.
            // The main thread's hold (`held`) stands until it lets go.
            if (restartConsole) ln.gesture = ln.latched = false;
        }
    }
    // Modulation delays, as an edge's: fresh unless a swap just carried them,
    // and the mixer targets' interpolation with them (a mixer target kept
    // across a seek played from the value before it up to the first grid
    // point, where the offline render from there starts from 0).
    for (std::size_t mi : n.modIn) {
        ModEdge& me = p.modEdges[mi];
        if (restartConsole || !me.preserveDelayOnLocate) me.delay.clear();
        me.preserveDelayOnLocate = false;
    }
    for (Node::MixMod& mm : n.mixMods) {
        if (restartConsole || !mm.preserveOnLocate) mm.prev = mm.next = 0.0;
        mm.preserveOnLocate = false;
    }
    for (std::size_t ei : n.in) {
        Edge& e = p.edges[ei];
        locateEdge(e, restartConsole);
        // A rack send's controls belong to the rack's executor, which resets
        // them through its `out` edges (ADR-0075).
        if (!e.encode && !e.rackSend)
            for (Automation* a : {&e.autoVolume, &e.autoPan, &e.autoMute, &e.stripWidth,
                                  &e.stripPanLeft, &e.stripPanRight, &e.stripPanBoost, &e.stripPan})
                a->cursor = 0;
    }
}

void locateClass(Plan& p, std::int64_t pos, bool live, bool restartConsole) SUPPLE_RT {
    for (Node& n : p.nodes)
        if (n.live == live) locateNode(p, n, pos, restartConsole);
}

void locate(Plan& p, std::int64_t pos, bool restartConsole) SUPPLE_RT {
    // Every node's edges in are its own (each edge sits in exactly one
    // node's `in`, each modulation edge in one node's `modIn`), and every
    // encoded or rack-send edge, whose controls locateNode leaves to its
    // source, sits in its source's `out`: per node, this is the whole plan.
    for (Node& n : p.nodes) locateNode(p, n, pos, restartConsole);
}

void wrapTo(Plan& p, std::int64_t pos, int liveClass) SUPPLE_RT {
    for (Node& n : p.nodes) {
        if (liveClass >= 0 && n.live != (liveClass == 1)) continue;
        if (n.rack) locateRack(n, pos, true, false);  // notes held at the wrap end there
        if (!p.rateEnabled) locateTakes(n, pos, true);
        auto it =
            std::lower_bound(n.events.begin(), n.events.end(), pos,
                             [](const TimedEvent& e, std::int64_t x) { return e.sample < x; });
        n.nextEvent = static_cast<std::size_t>(it - n.events.begin());
        launchWrapped(n);  // a once clip is silent until launched again
        n.encoder.reset();
        n.keyEncoder.reset();
        n.decoder.reset();
        for (std::size_t ei : n.out) {
            Edge& e = p.edges[ei];
            e.encoder.reset();
            for (Automation* a :
                 {&e.autoVolume, &e.autoPan, &e.autoMute, &e.stripVolume, &e.stripWidth,
                  &e.stripPanLeft, &e.stripPanRight, &e.stripPanBoost, &e.stripPan, &e.stripMute})
                a->cursor = 0;
            e.vcas.reset();
        }
        if (!p.rateEnabled) n.releaseHeld = true;
        for (Automation* a : {&n.autoVolume, &n.autoPan, &n.autoWidth, &n.autoPanLeft,
                              &n.autoPanRight, &n.autoPanBoost, &n.autoMute})
            a->cursor = 0;
        n.vcas.reset();
        for (Stage& st : n.chain)
            for (ParamLane& ln : st.lanes) {
                ln.curve.cursor = 0;
                ln.lastSent = std::numeric_limits<double>::quiet_NaN();  // the loop start's value
            }
        // Modulation sends at the wrap's first frame too: the sums carried
        // over it (the rack keeps its modules, the routes their delays).
        restartModulation(n);
        for (std::size_t ei : n.in)
            if (!p.edges[ei].encode && !p.edges[ei].rackSend)  // the rack's (ADR-0075)
                for (Automation* a : {&p.edges[ei].autoVolume, &p.edges[ei].autoPan,
                                      &p.edges[ei].autoMute, &p.edges[ei].stripWidth,
                                      &p.edges[ei].stripPanLeft, &p.edges[ei].stripPanRight,
                                      &p.edges[ei].stripPanBoost, &p.edges[ei].stripPan})
                    a->cursor = 0;
    }
}

void indexForCarry(Plan& p) {
    p.nodeIndex.clear();
    p.nodeIndex.reserve(p.nodes.size());
    for (std::size_t i = 0; i < p.nodes.size(); ++i)
        p.nodeIndex.push_back({p.nodes[i].id, static_cast<std::uint32_t>(i)});
    std::sort(p.nodeIndex.begin(), p.nodeIndex.end(),
              [](const Plan::NodeKey& a, const Plan::NodeKey& b) { return a.id < b.id; });
    // The lookups binary-search these ids: a plan has one node per id.
    assert(std::adjacent_find(p.nodeIndex.begin(), p.nodeIndex.end(),
                              [](const Plan::NodeKey& a, const Plan::NodeKey& b) {
                                  return a.id == b.id;
                              }) == p.nodeIndex.end());
    for (Edge& e : p.edges) e.fromId = p.nodes[e.from].id;
    for (Node& n : p.nodes) {
        n.inBySource.clear();
        n.inBySource.reserve(n.in.size());
        for (const std::size_t e : n.in) n.inBySource.push_back(static_cast<std::uint32_t>(e));
        std::stable_sort(n.inBySource.begin(), n.inBySource.end(),
                         [&](std::uint32_t a, std::uint32_t b) {
                             return p.edges[a].fromId < p.edges[b].fromId;
                         });
    }
}

const Node* findNode(const Plan& p, Id id) SUPPLE_RT {
    const auto at = std::lower_bound(p.nodeIndex.begin(), p.nodeIndex.end(), id,
                                     [](const Plan::NodeKey& k, Id v) { return k.id < v; });
    return at != p.nodeIndex.end() && at->id == id ? &p.nodes[at->node] : nullptr;
}

Node* findNode(Plan& p, Id id) SUPPLE_RT {
    return const_cast<Node*>(findNode(std::as_const(p), id));
}

Node* carriedNode(Plan& from, const Node& node, int fromClass) SUPPLE_RT {
    Node* const old = findNode(from, node.id);
    return old && (fromClass < 0 || old->live == (fromClass == 1)) ? old : nullptr;
}

std::span<const std::uint32_t> inEdgesFrom(const Plan& from, const Node& old, Id source) SUPPLE_RT {
    const auto& index = old.inBySource;
    const auto first = std::partition_point(
        index.begin(), index.end(), [&](std::uint32_t e) { return from.edges[e].fromId < source; });
    const auto last = std::partition_point(
        first, index.end(), [&](std::uint32_t e) { return from.edges[e].fromId == source; });
    return {first, last};
}

std::size_t matchInEdge(const Edge& edge, const Node& n, const Plan& from,
                        const Node& old) SUPPLE_RT {
    for (const std::uint32_t oi : inEdgesFrom(from, old, edge.fromId)) {
        const Edge& previous = from.edges[oi];
        if (edge.route != previous.route || edge.tap != previous.tap ||
            (edge.stage >= 0) != (previous.stage >= 0))
            continue;
        if (edge.stage >= 0 && n.chain[static_cast<std::size_t>(edge.stage)].fx !=
                                   old.chain[static_cast<std::size_t>(previous.stage)].fx)
            continue;
        return oi;
    }
    return kNoEdge;
}

void carryLiveNotes(Plan& from, Plan& to, bool liveOnly) SUPPLE_RT {
    for (Node& old : from.nodes) {
        if (!old.midiIn) continue;
        const bool sounding = std::any_of(old.liveHeld.begin(), old.liveHeld.end(),
                                          [](std::uint8_t c) { return c != 0; });
        if (!sounding) continue;
        Node* const found = findNode(to, old.id);
        if (!found || (liveOnly && !found->live)) continue;
        Node& n = *found;
        // Auto monitoring does not hear the input while playing, so a
        // change of mode may stop it: what it held ends either way.
        const bool sameRoute = n.midiIn && n.midiIn->ports == old.midiIn->ports &&
                               n.midiIn->fromChannel == old.midiIn->fromChannel &&
                               n.midiIn->toChannel == old.midiIn->toChannel &&
                               n.tapeAuto == old.tapeAuto;
        if (sameRoute)
            n.liveHeld = old.liveHeld;  // still live: its note-offs will come
        else
            n.releaseLive = true;  // the device's voices end at the next block's start
    }
}

void writeOutputs(const Plan& p, float* const* out, std::uint32_t width, std::uint32_t offset,
                  std::uint32_t k) SUPPLE_RT {
    std::array<bool, 64> written{};
    auto put = [&](int c, const float* from, bool half, const float* other) {
        if (c < 0 || static_cast<std::uint32_t>(c) >= width || c >= 64) return;
        float* to = out[c] + offset;
        const bool first = !written[static_cast<std::size_t>(c)];
        written[static_cast<std::size_t>(c)] = true;
        if (half) {
            for (std::uint32_t i = 0; i < k; ++i) {
                const float v = 0.5f * (from[i] + other[i]);
                to[i] = first ? v : to[i] + v;
            }
        } else if (first) {
            std::copy_n(from, k, to);
        } else {
            for (std::uint32_t i = 0; i < k; ++i) to[i] += from[i];
        }
    };
    for (const OutputTap& o : p.outputs) {
        const Stereo& post = p.nodes[o.node].post;
        if (o.right < 0) {
            put(o.left, post.l.data(), true, post.r.data());
        } else {
            put(o.left, post.l.data(), false, nullptr);
            put(o.right, post.r.data(), false, nullptr);
        }
    }
    for (std::uint32_t c = 0; c < width && c < 64; ++c)
        if (!written[c]) std::fill_n(out[c] + offset, k, 0.0f);
}

void carryMix(Plan& from, Plan& to, int liveClass) SUPPLE_RT {
    carryMix(from, to, liveClass, liveClass);
}

void carryMix(Plan& from, Plan& to, int toClass, int fromClass) SUPPLE_RT {
    for (Node& n : to.nodes) {
        if (toClass >= 0 && n.live != (toClass == 1)) continue;
        // Only what this executor processed (the other one writes the rest).
        Node* const counterpart = carriedNode(from, n, fromClass);
        if (!counterpart) continue;
        Node& old = *counterpart;
        carryLaunch(old, n);  // what the channel plays, by clip (ADR-0097)
        // A switch's crossfade runs on whole song samples or the rate
        // timeline's position (launchClock): across a change of path it is
        // over.
        if (from.rateEnabled != to.rateEnabled && n.launch.fadeStart != kFadeAtNext)
            n.launch.fadeFrom = -2;
        // A locate may still be waiting for pooled module ownership.
        // Keep that reset through another plan adoption by this executor.
        if (n.rack && old.rack) {
            n.rack->resetNotes |= old.rack->resetNotes;
            n.rack->resetModules |= old.rack->resetModules;
            // What its Mod Outs last held, by module and input: a handover
            // holds it (ADR-0096, M-f).
            const RackNode& was = *old.rack;
            RackNode& now = *n.rack;
            constexpr auto kModInputs = static_cast<std::size_t>(rack::host::kModOutInputs);
            for (std::size_t k = 0; k < now.modOutIds.size(); ++k)
                for (std::size_t j = 0; j < was.modOutIds.size(); ++j)
                    if (was.modOutIds[j] == now.modOutIds[k])
                        for (std::size_t i = 0; i < kModInputs; ++i)
                            now.modHeld[k * kModInputs + i] = was.modHeld[j * kModInputs + i];
        }
        // Modulation delays by route (the same length: the same alignment).
        for (std::size_t mi : n.modIn) {
            ModEdge& me = to.modEdges[mi];
            for (std::size_t oi : old.modIn) {
                ModEdge& was = from.modEdges[oi];
                if (was.route != me.route) continue;
                if (was.delay.length == me.delay.length) {
                    std::swap(me.delay.buf, was.delay.buf);
                    me.delay.pos = was.delay.pos;
                    me.preserveDelayOnLocate = true;
                }
                break;
            }
        }
        // A mixer target's interpolation by object and parameter (M-i).
        for (Node::MixMod& mm : n.mixMods)
            for (const Node::MixMod& was : old.mixMods)
                if (was.object == mm.object && was.param == mm.param) {
                    mm.prev = was.prev;
                    mm.next = was.next;
                    mm.preserveOnLocate = true;
                    break;
                }
        // Each in-edge's predecessor among the old node's in-edges from
        // the same source (matchInEdge).
        for (std::size_t ei : n.in) {
            Edge& edge = to.edges[ei];
            const std::size_t oi = matchInEdge(edge, n, from, old);
            if (oi == kNoEdge) continue;
            Edge& previous = from.edges[oi];
            if (edge.delay.length == previous.delay.length) {
                for (int c = 0; c < 2; ++c) std::swap(edge.delay.buf[c], previous.delay.buf[c]);
                edge.delay.pos = previous.delay.pos;
                edge.preserveDelayOnLocate = true;
            }
            for (auto& link : edge.auxLinks)
                for (auto& oldLink : previous.auxLinks)
                    if (link.from == oldLink.from && link.to == oldLink.to &&
                        link.delay.length == oldLink.delay.length) {
                        std::swap(link.delay.buf, oldLink.delay.buf);
                        link.delay.pos = oldLink.delay.pos;
                        link.preserveDelayOnLocate = true;
                        break;
                    }
        }
        if (n.type == old.type) {
            n.fader = old.fader;
            n.utility = old.utility;
            n.encoder.carry(old.encoder, to.smoothFrames);
            n.keyEncoder.carry(old.keyEncoder, to.smoothFrames);
            n.keyFader = old.keyFader;
            n.decoder.carry(old.decoder, to.smoothFrames);
            for (std::size_t ei : n.out)
                for (std::size_t oi : old.out) {
                    Edge& e = to.edges[ei];
                    const Edge& oe = from.edges[oi];
                    if (e.route == oe.route && e.tap == oe.tap) {
                        e.fader = oe.fader;
                        e.encoder.carry(oe.encoder, to.smoothFrames);
                        break;
                    }
                }
        }
        if (n.noteTarget >= 0 && old.noteTarget >= 0 &&
            n.chain[static_cast<std::size_t>(n.noteTarget)].instance &&
            n.chain[static_cast<std::size_t>(n.noteTarget)].instance ==
                old.chain[static_cast<std::size_t>(old.noteTarget)].instance) {
            for (std::size_t k = 0; k < n.held.size(); ++k)
                n.held[k] = static_cast<std::uint8_t>(std::min(255, n.held[k] + old.held[k]));
            n.releaseHeld = n.releaseHeld || old.releaseHeld;
        }
        n.releaseLive = n.releaseLive || old.releaseLive;
        // The modulation memo, by instance and CLAP id (ADR-0096).
        auto carryMemo = [&to](Stage& st, const Stage& os) {
            st.modHeard = os.modHeard;
            st.modEpoch = os.modEpoch;
            st.modRunStart = os.modRunStart;
            for (ModParam& m : st.mods)
                for (const ModParam& om : os.mods)
                    if (om.clapId == m.clapId) {
                        m.sent = om.sent;
                        m.listed = om.listed;
                        m.stale = om.stale;
                        break;
                    }
            // A lane's held sum (M4), by CLAP id: what it adds while a
            // source rack's modules are still the other executor's.
            for (ParamLane& ln : st.lanes)
                for (const ParamLane& ol : os.lanes)
                    if (ol.clapId == ln.clapId) {
                        ln.modSum = ol.modSum;
                        ln.sentBlock = ol.sentBlock;  // echoes of its last block (E1)
                        break;
                    }
            // The echo window's clock and the plug-in's open gestures.
            st.blocks = os.blocks;
            st.openGesture = os.openGesture;
            st.openGestures = os.openGestures;
            // Its write hold (ADR-0061, amended), by CLAP id: a gesture still
            // open, and a latch the main thread has not let go of. The new
            // plan's slots are published before any executor adopts it.
            for (std::size_t j = 0; j < st.lanes.size(); ++j) {
                ParamLane& ln = st.lanes[j];
                const bool slotHeld =
                    to.mix->lanes[st.laneSlot + j].load(std::memory_order_relaxed);
                for (const ParamLane& ol : os.lanes)
                    if (ol.clapId == ln.clapId) {
                        ln.gesture = ln.writes && ol.gesture;
                        ln.latched =
                            ln.writes && ln.latches && ol.latched && !(ol.held && !slotHeld);
                        break;
                    }
            }
        };
        auto carryStages = [&](std::vector<Stage>& chain, std::vector<Stage>& oldChain) {
            for (Stage& st : chain)
                for (Stage& os : oldChain)
                    if (st.instance && os.instance == st.instance) {
                        st.nextNoteId = os.nextNoteId;
                        st.sleeping = os.sleeping;
                        for (const auto& voice : os.voices) {
                            if (st.voices.size() == st.voices.capacity()) {
                                ++st.voiceDropped;
                                break;
                            }
                            auto carried = voice;
                            if (carried.origin.item == kBusNoteOrigin) {
                                // A bus note follows its bus id, remapped
                                // after the pools (carryRackMidi).
                            } else if (carried.origin.item == kRackNoteOrigin) {
                                // A routed note follows its voice slot,
                                // remapped after the pool (carryRackMidi).
                                if (st.rackMidiBase < 0) {
                                    carried.release = true;
                                    carried.live = false;
                                }
                            } else if (carried.sourceId >= 0) {
                                NoteSource source;
                                source.origin = carried.origin;
                                source.port = carried.port;
                                source.channel = carried.channel;
                                source.key = carried.key;
                                source.ordinal = carried.sourceOrdinal;
                                // A launched clip's note, or a following take's,
                                // sounds at the key its context gave it (ADR-0098
                                // X4, X4c): its address holds its written key, which
                                // its origin keeps, so each note of a chord is found
                                // as itself (review round 86 H1).
                                auto found = std::lower_bound(st.noteSourceIndex.begin(),
                                                              st.noteSourceIndex.end(), source,
                                                              [](const auto& a, const auto& b) {
                                                                  return a.address() < b.address();
                                                              });
                                if (found != st.noteSourceIndex.end() &&
                                    found->address() == source.address())
                                    carried.sourceId = found->id;
                                else
                                    carried.release = true;
                            }
                            st.voices.push_back(carried);
                        }
                        // The modulation memo, by parameter (the same
                        // instance's slots: an earlier plan's always fit).
                        carryMemo(st, os);
                        st.appliedWet = os.appliedWet;
                        st.rampFromWet = os.rampFromWet;
                        st.rampToWet = os.rampToWet;
                        st.wetRampLeft = os.wetRampLeft;
                        auto carryDelay = [](Delay& dst, Delay& src) {
                            if (dst.length != src.length) return false;
                            std::swap(dst.buf[0], src.buf[0]);
                            std::swap(dst.buf[1], src.buf[1]);
                            dst.pos = src.pos;
                            return true;
                        };
                        if (carryDelay(st.dry, os.dry)) {
                            st.preserveDryOnLocate = true;
                            carryDelay(st.align, os.align);
                            if (st.os == os.os && carryDelay(st.osPad, os.osPad))
                                std::swap(st.osFilters, os.osFilters);
                        }
                        if (st.chanDelay.size() == os.chanDelay.size() &&
                            std::equal(std::begin(st.outPin), std::end(st.outPin),
                                       std::begin(os.outPin))) {
                            for (std::size_t c = 0; c < st.chanDelay.size(); ++c) {
                                MonoDelay& delay = st.chanDelay[c];
                                MonoDelay& oldDelay = os.chanDelay[c];
                                if (delay.length != oldDelay.length) continue;
                                std::swap(delay.buf, oldDelay.buf);
                                delay.pos = oldDelay.pos;
                            }
                        }
                        break;
                    }
        };
        // A rack's plug-in stages as a chain's, by instance: wet ramp,
        // dry delay, oversampling filters. (Their notes are their
        // modules', which the rack pool keeps; the voices are empty.)
        carryStages(n.rackStages, old.rackStages);
        carryStages(n.inputChain, old.inputChain);
        carryStages(n.chain, old.chain);
        // An FX moved between the track's input chain and its main chain
        // keeps its memo, so a route removed with the move still sends its 0
        // (review round 54, F2). Its other state starts afresh there.
        const auto carryMoved = [&](std::vector<Stage>& chain, const std::vector<Stage>& oldChain) {
            for (Stage& st : chain)
                for (const Stage& os : oldChain)
                    if (st.instance && os.instance == st.instance) {
                        carryMemo(st, os);
                        break;
                    }
        };
        carryMoved(n.inputChain, old.chain);
        carryMoved(n.chain, old.inputChain);
        // A take chain playing on keeps playing (no reset at the swap).
        for (TakeChain& tc : n.takeChains)
            for (TakeChain& otc : old.takeChains)
                if (otc.take == tc.take) {
                    tc.active = otc.active;
                    tc.held = otc.held;
                    // Past an early wrap, in the old chain's coordinates:
                    // a new latency or item shift wraps afresh.
                    if (tc.latency == otc.latency && n.itemShift == old.itemShift) {
                        tc.aheadFrom = otc.aheadFrom;
                        tc.aheadLoop = otc.aheadLoop;
                    }
                    // A clip chain: what its input last read, and its delay
                    // back to the switch while that keeps its length.
                    tc.inputPlayer = otc.inputPlayer >= 0 ? tc.player : -1;
                    tc.inputAnchor = tc.inputPlayer >= 0 ? otc.inputAnchor : INT64_MIN;
                    if (tc.delay.l.size() == otc.delay.l.size()) {
                        tc.delay.copyFrom(otc.delay,
                                          static_cast<std::uint32_t>(otc.delay.l.size()));
                        tc.delayAt = otc.delayAt;
                    }
                    carryStages(tc.chain, otc.chain);
                    break;
                }
        // A modulated take moved here from another track keeps its stages'
        // memo by instance (ADR-0096 M5, R4), as an FX moved between a
        // track's chains does: a route removed in the same swap still sends
        // its 0. Only modulated chains look, so the search stays short.
        for (TakeChain& tc : n.takeChains) {
            if (std::none_of(tc.chain.begin(), tc.chain.end(),
                             [](const Stage& st) { return !st.mods.empty(); }) ||
                std::any_of(old.takeChains.begin(), old.takeChains.end(),
                            [&](const TakeChain& otc) { return otc.take == tc.take; }))
                continue;
            for (Node& other : from.nodes) {
                if (&other == &old || (fromClass >= 0 && other.live != (fromClass == 1))) continue;
                for (const TakeChain& otc : other.takeChains)
                    if (otc.take == tc.take)
                        for (Stage& st : tc.chain)
                            for (const Stage& os : otc.chain)
                                if (st.instance && os.instance == st.instance) {
                                    carryMemo(st, os);
                                    break;
                                }
            }
        }
    }
    carryRackMidi(to, from, toClass, fromClass);
}

double stripGain(bool master, double db) SUPPLE_RT {
    return master ? dbToGain(db) : db <= model::kSilenceDb ? 0.0 : console9::faderGain(db);
}

double sendGain(double routeDb, model::Tap tap, double sourceDb) SUPPLE_RT {
    const bool post = tap == model::Tap::PostFader;
    // -inf plus a send boost remains -inf.
    const double db = routeDb <= model::kSilenceDb || (post && sourceDb <= model::kSilenceDb)
                          ? model::kSilenceDb
                          : routeDb + (post ? sourceDb : 0);
    return db <= model::kSilenceDb ? 0.0 : console9::faderGain(db);
}

namespace {
bool held(std::span<const model::EnvTarget> holds, Id object, std::string_view param) {
    return std::any_of(holds.begin(), holds.end(), [&](const model::EnvTarget& t) {
        return t.object == object && t.param == param;
    });
}
}  // namespace

void publishMix(Plan& p, const model::Session& s, std::span<const model::EnvTarget> holds) {
    MixSlots& mix = *p.mix;
    constexpr auto relaxed = std::memory_order_relaxed;
    const std::uint64_t sequence = mix.sequence.load(relaxed);
    mix.sequence.store(sequence + 1, relaxed);  // odd: being written
    std::atomic_thread_fence(std::memory_order_release);
    auto store = [&](MixSlots::Value& slot, double db, double pan, bool holdVolume, bool holdPan) {
        slot.volumeDb.store(db, relaxed);
        slot.pan.store(pan, relaxed);
        slot.holdVolume.store(holdVolume, relaxed);
        slot.holdPan.store(holdPan, relaxed);
    };
    // Solo (ADR-0093): the same function compile uses; a rack keeps its flag.
    const std::set<Id> silenced = model::soloSilencedTracks(s);
    for (std::size_t i = 0; i < p.nodes.size(); ++i) {
        const Id id = p.nodes[i].id;
        const model::Track* t = s.tracks.find(id);
        if (!t) continue;
        mix.strips[i].mute.store(t->mute, relaxed);
        if (!p.nodes[i].rack) mix.strips[i].soloSilenced.store(silenced.contains(id), relaxed);
        store(mix.strips[i], t->volumeDb, t->pan, held(holds, id, "volume"),
              held(holds, id, "pan"));
        mix.strips[i].width.store(t->width, relaxed);
        mix.strips[i].panLeft.store(t->panLeft, relaxed);
        mix.strips[i].panRight.store(t->panRight, relaxed);
        mix.strips[i].holdWidth.store(held(holds, id, "width"), relaxed);
        mix.strips[i].holdPanLeft.store(held(holds, id, "pan_left"), relaxed);
        mix.strips[i].holdPanRight.store(held(holds, id, "pan_right"), relaxed);
        mix.strips[i].holdPanBoost.store(held(holds, id, "pan_boost"), relaxed);
    }
    for (std::size_t i = 0; i < p.edges.size(); ++i) {
        const Edge& e = p.edges[i];
        const model::Route* r = e.route ? s.routes.find(*e.route) : nullptr;
        const model::Track* source = r && r->from.track ? s.tracks.find(*r->from.track) : nullptr;
        if (!r) continue;
        mix.routes[i].mute.store(r->mute, relaxed);
        if (e.rackSend) {  // its level, no pan (ADR-0075)
            store(mix.routes[i], r->volumeDb, 0, held(holds, *e.route, "volume"), false);
            continue;
        }
        if (!source) continue;  // a parent send or Note Out has no strip pan
        store(mix.routes[i], r->volumeDb, r->pan.resolve(source->pan),
              held(holds, *e.route, "volume"), held(holds, *e.route, "pan"));
    }
    for (std::size_t i = 0; i < p.hardwareMidi.size(); ++i)
        if (const auto* route = s.routes.find(p.hardwareMidi[i]->id))
            mix.hardware[i].mute.store(route->mute, relaxed);
    for (std::size_t k = 0; k < mix.stageFx.size(); ++k)
        if (const model::FxInstance* fx = s.fx.find(mix.stageFx[k])) {
            mix.stages[k].wet.store(fx->wet / 100.0, relaxed);
            mix.stages[k].bypass.store(fx->bypass || fx->offline, relaxed);
        }
    for (std::size_t i = 0; i < mix.vcaIds.size(); ++i) {
        const model::TrackGroup* g = s.groups.find(mix.vcaIds[i]);
        if (!g || !g->vca) continue;
        mix.vcas[i].mute.store(g->vca->mute, relaxed);
        store(mix.vcas[i], g->vca->volumeDb, 0, held(holds, mix.vcaIds[i], "volume"), false);
    }
    for (std::size_t i = 0; i < p.modEdges.size(); ++i)
        if (const model::Modulation* m = s.modulations.find(p.modEdges[i].route)) {
            mix.modulations[i].depth.store(m->depth, relaxed);
            mix.modulations[i].enabled.store(m->enabled, relaxed);
        }
    for (std::size_t k = 0; k < mix.laneEnvelopes.size(); ++k) {
        const model::Envelope* env = s.envelopes.find(mix.laneEnvelopes[k]);
        mix.lanes[k].store(env && held(holds, env->target.object, env->target.param), relaxed);
    }
    mix.sequence.store(sequence + 2, std::memory_order_release);
}

ExecutorChanges changedExecutors(const Plan& p, const model::Session& s) {
    if (!p.split) return {};
    const MixSlots& mix = *p.mix;
    constexpr auto relaxed = std::memory_order_relaxed;
    // Who reads a value is who syncMix copies it for: a node's executor, an
    // edge's owner, a hardware MIDI route's source.
    bool live = false, rendered = false;
    auto touch = [&](const Node& owner) { (owner.live ? live : rendered) = true; };
    std::vector<bool> vcaMuteMoves(mix.vcaIds.size(), false);
    for (std::size_t i = 0; i < mix.vcaIds.size(); ++i)
        if (const model::TrackGroup* g = s.groups.find(mix.vcaIds[i]); g && g->vca)
            vcaMuteMoves[i] = g->vca->mute != mix.vcas[i].mute.load(relaxed);
    auto touchVcas = [&](const VcaControls& vcas, const Node& owner) {
        for (const VcaControl& v : vcas.values)
            if (vcaMuteMoves[v.slot]) touch(owner);
    };
    const std::set<Id> silenced = model::soloSilencedTracks(s);
    auto stripMoves = [&](std::size_t i) {
        const model::Track* t = s.tracks.find(p.nodes[i].id);
        return t && (t->mute != mix.strips[i].mute.load(relaxed) ||
                     (!p.nodes[i].rack && silenced.contains(p.nodes[i].id) !=
                                              mix.strips[i].soloSilenced.load(relaxed)));
    };
    for (std::size_t i = 0; i < p.nodes.size(); ++i) {
        const Node& n = p.nodes[i];
        if (stripMoves(i)) touch(n);
        touchVcas(n.vcas, n);
        std::size_t k = n.stageSlot;
        forEachStage(n, [&](const Stage&) {
            const model::FxInstance* fx = s.fx.find(mix.stageFx[k]);
            if (fx && (fx->wet / 100.0 != mix.stages[k].wet.load(relaxed) ||
                       (fx->bypass || fx->offline) != mix.stages[k].bypass.load(relaxed)))
                touch(n);
            ++k;
        });
    }
    // An edge's owner is its source, or a key route's destination as in
    // syncMix. No value edit reaches a key route today: its mute compiles
    // (mixOnly) and it carries no VCAs, since it takes its source's output
    // (a test pins both). A rack send's VCAs are its home's, read by the rack.
    for (std::size_t i = 0; i < p.edges.size(); ++i) {
        const Edge& e = p.edges[i];
        if (!e.route) continue;
        const Node& owner = p.nodes[e.stage >= 0 ? e.to : e.from];
        if (const model::Route* r = s.routes.find(*e.route);
            r && r->mute != mix.routes[i].mute.load(relaxed))
            touch(owner);
        if (e.rackSend && e.rackHome >= 0 && stripMoves(static_cast<std::size_t>(e.rackHome)))
            touch(owner);
        touchVcas(e.vcas, owner);
    }
    // A modulation route is read where its target is (its source runs there too).
    for (std::size_t i = 0; i < p.modEdges.size(); ++i)
        if (const model::Modulation* m = s.modulations.find(p.modEdges[i].route);
            m && (m->depth != mix.modulations[i].depth.load(relaxed) ||
                  m->enabled != mix.modulations[i].enabled.load(relaxed)))
            touch(p.nodes[p.modEdges[i].to]);
    // A hardware route's VCAs are its source's (prepareHardwareMidi), read by
    // the same executor: the node's own check covers them.
    for (std::size_t i = 0; i < p.hardwareMidi.size(); ++i) {
        const auto& route = *p.hardwareMidi[i];
        if (const model::Route* r = s.routes.find(route.id);
            r && r->mute != mix.hardware[i].mute.load(relaxed))
            touch(p.nodes[route.source]);
    }
    return {live, rendered};
}

void dropClipChains(Plan& p) {
    // A route into a dropped clip chain's stage is left unplayed (ADR-0096
    // M5); item chains come first in each node, so their indices stand.
    for (ModEdge& me : p.modEdges) {
        if (me.takeChain < 0) continue;
        const auto& chains = p.nodes[me.to].takeChains;
        if (!chains[static_cast<std::size_t>(me.takeChain)].clipChain) continue;
        me.takeChain = me.takeStage = -1;
        me.unplayed = true;
    }
    for (Node& n : p.nodes) {
        std::erase_if(n.takeChains, [](const TakeChain& tc) { return tc.clipChain; });
        n.modClipChain = false;
    }
    p.instances.clear();
    for (const Node& n : p.nodes)
        forEachStage(n, [&](const Stage& st) {
            if (st.instance) p.instances.push_back(st.instance);
        });
    std::sort(p.instances.begin(), p.instances.end());
    p.instances.erase(std::unique(p.instances.begin(), p.instances.end()), p.instances.end());
}

void syncMix(Plan& p, int liveClass) SUPPLE_RT {
    MixSlots& mix = *p.mix;
    std::uint64_t& seen = mix.seen[liveClass == 1 ? 1 : 0];
    const std::uint64_t sequence = mix.sequence.load(std::memory_order_acquire);
    if (sequence == seen || (sequence & 1)) return;
    constexpr auto relaxed = std::memory_order_relaxed;
    auto ours = [&](const Node& n) { return liveClass < 0 || n.live == (liveClass == 1); };
    auto syncVcas = [&](VcaControls& vcas) {
        for (VcaControl& v : vcas.values) {
            v.mute = mix.vcas[v.slot].mute.load(relaxed);
            v.volumeDb = mix.vcas[v.slot].volumeDb.load(relaxed);
            v.hold = mix.vcas[v.slot].holdVolume.load(relaxed);
        }
    };
    for (std::size_t i = 0; i < p.nodes.size(); ++i) {
        Node& n = p.nodes[i];
        if (!ours(n)) continue;
        const MixSlots::Value& slot = mix.strips[i];
        n.mute = slot.mute.load(relaxed);
        n.soloSilenced = slot.soloSilenced.load(relaxed);
        n.volumeDb = slot.volumeDb.load(relaxed);
        n.pan = slot.pan.load(relaxed);
        n.holdVolume = slot.holdVolume.load(relaxed);
        n.holdPan = slot.holdPan.load(relaxed);
        n.holdWidth = slot.holdWidth.load(relaxed);
        n.holdPanLeft = slot.holdPanLeft.load(relaxed);
        n.holdPanRight = slot.holdPanRight.load(relaxed);
        n.holdPanBoost = slot.holdPanBoost.load(relaxed);
        n.staticGain = stripGain(n.master, n.volumeDb);
        if (!n.master) {
            n.panSettings.width = slot.width.load(relaxed);
            n.panSettings.left = slot.panLeft.load(relaxed);
            n.panSettings.right = slot.panRight.load(relaxed);
        }
        syncVcas(n.vcas);
        std::size_t k = n.stageSlot;
        forEachStage(n, [&](Stage& st) {
            st.wet = mix.stages[k].wet.load(relaxed);
            st.bypass = mix.stages[k].bypass.load(relaxed);
            ++k;
            for (std::size_t j = 0; j < st.lanes.size(); ++j) {
                ParamLane& ln = st.lanes[j];
                const bool slotHeld = mix.lanes[st.laneSlot + j].load(relaxed);
                // The main thread let go (the pass started again): so does a latch.
                if (ln.held && !slotHeld) ln.latched = false;
                ln.held = slotHeld;
            }
        });
    }
    // An edge belongs to whoever reads it: a key route to its destination
    // (addEdge), any other to its source (the send's encode). The source's
    // level comes from its slot: the source node can belong to the other
    // executor.
    for (std::size_t i = 0; i < p.edges.size(); ++i) {
        Edge& e = p.edges[i];
        if (!e.route || !ours(p.nodes[e.stage >= 0 ? e.to : e.from])) continue;
        const MixSlots::Value& slot = mix.routes[i];
        const MixSlots::Value& source = mix.strips[e.from];
        e.muted = slot.mute.load(relaxed);
        e.volumeDb = slot.volumeDb.load(relaxed);
        e.pan = slot.pan.load(relaxed);
        e.holdVolume = slot.holdVolume.load(relaxed);
        e.holdPan = slot.holdPan.load(relaxed);
        e.holdStripVolume = source.holdVolume.load(relaxed);
        e.holdStripPan = source.holdPan.load(relaxed);
        e.holdStripWidth = source.holdWidth.load(relaxed);
        e.holdStripPanLeft = source.holdPanLeft.load(relaxed);
        e.holdStripPanRight = source.holdPanRight.load(relaxed);
        e.holdStripPanBoost = source.holdPanBoost.load(relaxed);
        e.staticGain = e.rackSend ? sendGain(e.volumeDb, model::Tap::PreFader, 0)
                                  : sendGain(e.volumeDb, e.tap, source.volumeDb.load(relaxed));
        // A rack send follows its home channel's mute (ADR-0075).
        if (e.rackSend && e.rackHome >= 0) {
            const MixSlots::Value& home = mix.strips[static_cast<std::size_t>(e.rackHome)];
            e.homeMute = home.mute.load(relaxed);
            e.homeSilenced = home.soloSilenced.load(relaxed);
        }
        if (!p.nodes[e.from].master) {
            e.source.width = source.width.load(relaxed);
            e.source.left = source.panLeft.load(relaxed);
            e.source.right = source.panRight.load(relaxed);
        }
        syncVcas(e.vcas);
    }
    for (std::size_t i = 0; i < p.hardwareMidi.size(); ++i) {
        auto& route = *p.hardwareMidi[i];
        if (!ours(p.nodes[route.source])) continue;
        route.mute = mix.hardware[i].mute.load(relaxed);
        syncVcas(route.vcas);
    }
    for (std::size_t i = 0; i < p.modEdges.size(); ++i) {
        ModEdge& me = p.modEdges[i];
        if (!ours(p.nodes[me.to])) continue;
        me.depth = mix.modulations[i].depth.load(relaxed);
        me.enabled = mix.modulations[i].enabled.load(relaxed);
    }
    std::atomic_thread_fence(std::memory_order_acquire);
    if (mix.sequence.load(relaxed) == sequence) seen = sequence;
}

}  // namespace supple::engine::detail
