// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A plan across transport moves and plan swaps (plan.h): locating, carrying
// state into a new plan, and publishing and syncing mix values.
#include "launcher/clip_launch.h"
#include "playback/plan_carry.h"
#include "playback/plan_internal.h"
#include "playback/plan_mix.h"
#include "playback/plan_process.h"
#include "playback/plan_takes.h"
#include "playback/route_change.h"

#include <algorithm>
#include <atomic>
#include <cassert>
#include <numeric>
#include <set>

#include "midi/hardware_midi.h"
#include "midi/track_midi.h"
#include "playback/plan_events.h"
#include "playrate/rate_sources.h"
#include "rack/rack_process.h"
#include "supple/model/groups.h"

namespace supple::engine::detail {

namespace {
std::atomic<std::uint64_t> gChunkRings{0};
}
std::uint64_t chunkRingAllocations() { return gChunkRings.load(std::memory_order_relaxed); }
void countChunkRing() { gChunkRings.fetch_add(1, std::memory_order_relaxed); }

// A plan can change between a note-on and its release. Most strikes have
// a unique address. For unisons, preserve unchanged notes first and
// use the remaining gates and touches to pair edits. An offset or velocity
// edit takes effect at the next attack, while the new gate applies now.
const NoteSource* rebindStrike(const Stage& old, const Stage& next, std::int32_t id) SUPPLE_RT {
    if (id < 0 || static_cast<std::size_t>(id) >= old.noteSources.size()) return nullptr;
    const auto& from = old.noteSources[static_cast<std::size_t>(id)];
    if (from.id < 0) return nullptr;
    const auto address = from.addressWithoutOrdinal();
    const auto group = [&](const Stage& stage) {
        const auto& index = stage.noteSourceIndex;
        const auto first = std::lower_bound(
            index.begin(), index.end(), address,
            [](const auto& note, const auto& key) { return note.addressWithoutOrdinal() < key; });
        auto end = first;
        if (first != index.end() && first->addressWithoutOrdinal() == address) {
            ++end;
            if (end != index.end() && end->addressWithoutOrdinal() == address)
                end = std::upper_bound(end, index.end(), address,
                                       [](const auto& key, const auto& note) {
                                           return key < note.addressWithoutOrdinal();
                                       });
        }
        return std::span<const NoteSource>(first, end);
    };
    const auto now = group(next);
    if (now.empty()) return nullptr;
    if (now.size() == 1 && !from.unison) return &now.front();
    const auto was = group(old);
    const auto less = [](const NoteSource& a, const NoteSource& b) {
        if (!a.written || !b.written) return !a.written && b.written;
        return midi::NoteLess{}(*a.written, *b.written);
    };
    // Bound the merge to the player's maximum polyphony. In larger
    // unisons keep the exact matches only, including repeated equal rows.
    constexpr auto limit = NoteSource::kUnisonLimit;
    if (was.size() > limit || now.size() > limit) {
        const auto [a, z] = std::equal_range(was.begin(), was.end(), from, less);
        const auto [b, e] = std::equal_range(now.begin(), now.end(), from, less);
        const auto i = std::lower_bound(a, z, from.ordinal, [](const NoteSource& x, auto ordinal) {
            return x.ordinal < ordinal;
        });
        const auto nth = i - a;
        return nth < e - b ? &b[nth] : nullptr;
    }
    // Removing one unison and shortening its neighbour in a single
    // edit must preserve the neighbour. When the gates themselves have
    // stayed put, prefer them. A velocity or turn drag can put the short
    // strike at exactly the long one's former value, even after the
    // short strike has ended.
    std::array<bool, limit> usedOld{}, usedNew{};
    const auto pair = [&](auto order, auto before) -> const NoteSource* {
        std::size_t l = 0, r = 0;
        while (l < was.size() && r < now.size()) {
            const auto i = order(was, l), j = order(now, r);
            if (usedOld[i]) {
                ++l;
                continue;
            }
            if (usedNew[j]) {
                ++r;
                continue;
            }
            if (before(was[i], now[j])) {
                ++l;
                continue;
            }
            if (before(now[j], was[i])) {
                ++r;
                continue;
            }
            if (was[i].id == id) return &now[j];
            usedOld[i] = usedNew[j] = true;
            ++l;
            ++r;
        }
        return nullptr;
    };
    const auto normal = [](const auto&, std::size_t i) { return i; };
    const auto touch = [](const auto& notes, std::size_t i) { return notes[i].touchOrder; };
    const auto gate = [](const NoteSource& a, const NoteSource& b) {
        if (!a.written || !b.written) return !a.written && b.written;
        return a.written->length < b.written->length;
    };
    if (auto* found = pair(normal, less)) return found;
    const bool sameGates =
        std::equal(was.begin(), was.end(), now.begin(), now.end(),
                   [&](const auto& a, const auto& b) { return !gate(a, b) && !gate(b, a); });
    if (!sameGates) {
        if (auto* found = pair(touch, NoteSource::touchLess)) return found;
    }
    if (auto* found = pair(normal, gate)) return found;
    return pair(normal, [](const auto&, const auto&) { return false; });
}

namespace {
// `empties`: its delay lines, or else, where a swap could carry them
// (`carried`), those that it did not.
void locateEdge(Edge& edge, bool empties, bool carried) SUPPLE_RT {
    if (empties || (carried && !edge.preserveDelayOnLocate)) edge.delay.clear();
    edge.preserveDelayOnLocate = false;
    for (auto& link : edge.auxLinks) {
        if (empties || (carried && !link.preserveDelayOnLocate)) link.delay.clear();
        link.preserveDelayOnLocate = false;
    }
}

// The envelopes of a chain's or a rack's plug-ins at a locate: each sends its value at once.
// `endHolds`: a start or a seek ends this executor's own write holds (ADR-0061); a stopped
// renderer never ran the stage to see the stop. The main thread's hold (`held`) stands until it
// lets go.
void resendLanes(std::vector<Stage>& stages, bool endHolds) SUPPLE_RT {
    for (Stage& st : stages)
        for (ParamLane& ln : st.lanes) {
            ln.curve.cursor = 0;
            ln.forget(!endHolds);
            if (endHolds) ln.gesture = ln.latched = false;
        }
}

// Its events are looked up where its input is (unityTakeEvents, rateEvents).
void locateTakes(Node& n, bool keepPlaying) SUPPLE_RT {
    for (TakeChain& tc : n.takeChains) {
        for (Automation* a : {&tc.volume, &tc.pan, &tc.mute}) a->cursor = 0;
        for (Stage& st : tc.chain) {
            if (!keepPlaying) {
                st.voices.clear();
                st.sleeping = false;
                st.levels.restart();
            }
            if (!st.preserveDryOnLocate) clearStageDelays(st);
            st.preserveDryOnLocate = false;
        }
        resendLanes(tc.chain, !keepPlaying);
        if (keepPlaying) continue;
        // A seek: fresh at the next entry.
        tc.chasing.restart();
        tc.held.fill(0);
        tc.active = false;
    }
}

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
    // Its take chains too.
    for (TakeChain& tc : n.takeChains) restart(tc.chain);
}

// A rack's plug-in stages at a locate, as a chain's: what they hold outside
// the plug-in starts afresh unless a swap just carried it (their notes are
// their modules', which locateRack and the module restart look after). A
// loop pass (passOn) keeps it.
void locateRackStages(Node& n, Relocation how) SUPPLE_RT {
    for (Stage& st : n.rackStages) {
        if (how == Relocation::Afresh) st.levels.restart();
        if (how != Relocation::RingOn && !st.preserveDryOnLocate) clearStageDelays(st);
        st.preserveDryOnLocate = false;
    }
    resendLanes(n.rackStages, how != Relocation::Continue);
}
}  // namespace

namespace {
// The frames from where a run starts to the first value of the song that a route brings.
std::int64_t arrival(const Plan& p, const ModEdge& me) SUPPLE_RT {
    return std::max<std::int64_t>(p.nodes[me.from].timelineShift + me.tap + me.delay.length, 0);
}

// A run starts with the delay of a route into `n` empty: its plug-in waits for what comes first.
void awaitRoute(const Plan& p, Node& n, const ModEdge& me) SUPPLE_RT {
    const auto at = [](auto& of, int k) SUPPLE_RT { return &of[static_cast<std::size_t>(k)]; };
    Stage* const st = me.stage >= 0        ? at(n.chain, me.stage)
                      : me.inputStage >= 0 ? at(n.inputChain, me.inputStage)
                      : me.takeChain >= 0  ? at(at(n.takeChains, me.takeChain)->chain, me.takeStage)
                                           : nullptr;
    if (st) st->modArrives = arrival(p, me);
}

void awaitRoutes(const Plan& p, Node::MixMod& mm) SUPPLE_RT {
    for (const std::uint32_t mi : mm.routes)
        mm.arrives = std::max(mm.arrives, arrival(p, p.modEdges[mi]));
}
}  // namespace

void startModulationRun(Plan& p) SUPPLE_RT {
    for (Node& n : p.nodes) {
        restartModulation(n);
        for (const std::size_t mi : n.modIn) awaitRoute(p, n, p.modEdges[mi]);
        for (Node::MixMod& mm : n.mixMods) awaitRoutes(p, mm);
    }
}

namespace {
// The steps that a new plan made, which are of what played before the song jumped.
void dropSteps(Plan& p, Node& n) SUPPLE_RT {
    n.goneEncoded = {};
    std::fill(n.gone.begin(), n.gone.end(), FadingStep{});
    std::fill(n.goneIn.begin(), n.goneIn.end(), std::array<FadingStep, 2>{});
    for (ChainStep& step : n.chainEnd) step.tail.settle();
    for (ChainStep& step : n.inputEnd) step.tail.settle();
    for (RestartTail& tail : n.printSteps) tail.settle();
    if (n.rack) n.rack->eachStep([](RestartTail& tail) SUPPLE_RT { tail.settle(); });
    for (auto* chain : {&n.inputChain, &n.chain})
        for (Stage& st : *chain) {
            st.arrives = false;
            std::fill(st.keyGone.begin(), st.keyGone.end(), FadingStep{});
            for (ChainStep& step : st.steps) step.tail.settle();
        }
    for (const std::size_t ei : n.in) {
        for (RestartTail& tail : p.edges[ei].restartTails) tail.settle();
        for (Edge::AuxLink& link : p.edges[ei].auxLinks) link.restart.settle();
    }
}
}  // namespace

void forgetPlayed(Plan& p, Node& n) SUPPLE_RT {
    dropSteps(p, n);
    const auto forget = [](auto& tails) SUPPLE_RT {
        for (auto& tail : tails) tail.last = 0;
    };
    for (ChainStep& step : n.chainEnd) step.tail.last = 0;
    if (n.rack) n.rack->eachStep([](RestartTail& tail) SUPPLE_RT { tail.last = 0; });
    forget(n.itemTails);
    for (const std::size_t ei : n.in) {
        forget(p.edges[ei].restartTails);
        forget(p.edges[ei].tails);
        for (Edge::AuxLink& link : p.edges[ei].auxLinks) link.restart.last = link.tail.last = 0;
    }
}

// The one seek on the audio path: locateClass and locate run it per node.
void locateNode(Plan& p, Node& n, std::int64_t pos, Relocation how) SUPPLE_RT {
    // The song jumps; and what the node holds of what played goes with it.
    const bool jumps = how != Relocation::Continue, afresh = how == Relocation::Afresh;
    const auto restart = [jumps](Automation& a) SUPPLE_RT { a.restart(jumps); };
    // A delay line of what comes from `from` empties: what waited in it is the
    // song's, unless a swap just carried it or someone is heard through both.
    const auto empties = [&](std::size_t from, bool preserve) SUPPLE_RT {
        return afresh || (jumps ? !p.nodes[from].ringsOn() : !preserve);
    };
    locateTakes(n, !jumps);  // adoption keeps takes playing
    const std::int64_t at = p.clockAt(pos, n.timelineShift, n.live);
    if (n.rack)
        locateRack(n, at,
                   afresh  ? RackLocate::Seek
                   : jumps ? RackLocate::RingOn
                           : RackLocate::Continue);
    n.nextEvent = streamOf(n).cursorAt(double(at));
    if (jumps) {
        n.chasing.restart();
        n.itemSteps = {};
    }
    // A seek relocates a launched clip (not a handoff, which continues in
    // place): a loop clip then plays by its phase before its anchor
    // (render.md). The in-callback executor's seek, once a copy of this
    // that skipped it, left silent a clip the renderer played by its phase.
    if (jumps) {
        launchRelocated(n);
        // The device's count moved with the song: its last switch is no frame of
        // this one.
        n.launch.switchPending = false;
        n.launch.switchAt = INT64_MIN;
        n.launch.switchPhase = std::numeric_limits<double>::quiet_NaN();
    }
    if (afresh) {
        resetTrackMidi(n);
        n.releaseSong = false;
        n.controls.forget();
        n.encoder.reset();
        n.keyEncoder.reset();
        n.keyFader.reset();
        n.decoder.reset();
        n.fader.reset();
        n.utility.reset();
        n.itemTails = {};
        dropSteps(p, n);
    } else if (jumps) {
        n.fader.catchUp = n.keyFader.catchUp = p.smoothFrames;
    }
    for (std::size_t ei : n.out) {
        Edge& e = p.edges[ei];
        if (afresh) {
            e.encoder.reset();
            e.fader.reset();
            e.linkFader.reset();
        } else if (jumps) {
            e.fader.catchUp = e.linkFader.catchUp = p.smoothFrames;
        }
        e.eachCurve(restart);
        e.vcas.restart(jumps);
    }
    if (afresh && !n.releaseHeld) n.held.fill(0);
    n.eachCurve(restart);
    n.vcas.restart(jumps);
    locateRackStages(n, how);
    if (jumps) restartModulation(n);
    for (Stage& st : n.chain) {
        if (afresh && !n.releaseHeld) {
            st.voices.clear();
            st.sleeping = false;
        }
        if (afresh) st.levels.restart();
        if (how != Relocation::RingOn && !st.preserveDryOnLocate) clearStageDelays(st);
        st.preserveDryOnLocate = false;
    }
    resendLanes(n.chain, jumps);
    // Modulation delays, as an edge's: fresh unless a swap just carried them,
    // and the mixer targets' interpolation with them (a mixer target kept
    // across a seek would play from the value before it up to the first grid
    // point).
    for (std::size_t mi : n.modIn) {
        ModEdge& me = p.modEdges[mi];
        if (empties(me.from, me.preserveDelayOnLocate)) {
            me.delay.clear();
            if (jumps) awaitRoute(p, n, me);
        }
        me.preserveDelayOnLocate = false;
    }
    for (Node::MixMod& mm : n.mixMods) {
        // (A new plan goes to the start of a run twice, where the song jumps to it: the second time
        // carries on with a run whose first value is still to come.)
        if (afresh || (!jumps && !mm.preserveOnLocate && mm.arrives < 0)) {
            mm.prev = mm.next = 0.0;
            mm.arrives = -1;
            if (jumps) awaitRoutes(p, mm);
        }
        mm.preserveOnLocate = false;
    }
    for (std::size_t ei : n.in) {
        Edge& e = p.edges[ei];
        locateEdge(e, empties(e.from, true) || (jumps && e.cutsHere), !jumps);
        // A rack send's controls belong to the rack's executor, which resets
        // them through its `out` edges (ADR-0062).
        if (!e.encode && !e.rackSend) e.eachCurve(restart);
    }
}

namespace {
Relocation relocation(bool restartConsole) SUPPLE_RT {
    return restartConsole ? Relocation::Afresh : Relocation::Continue;
}
}  // namespace

void forgetPasses(Plan& p, NodeClass cls) SUPPLE_RT {
    for (const bool live : {false, true})
        if (inClass(cls, live)) p.fold(live) = {};
}

void locateClass(Plan& p, std::int64_t pos, bool live, bool restartConsole) SUPPLE_RT {
    if (restartConsole) {
        forgetPasses(p, live ? NodeClass::Live : NodeClass::Rendered);
        p.ran[live ? 1 : 0] = false;
    }
    for (Node& n : p.nodes)
        if (n.live == live) locateNode(p, n, pos, relocation(restartConsole));
}

void locate(Plan& p, std::int64_t pos, bool restartConsole) SUPPLE_RT {
    // Every node's edges in are its own (each edge sits in exactly one
    // node's `in`, each modulation edge in one node's `modIn`), and every
    // encoded or rack-send edge, whose controls locateNode leaves to its
    // source, sits in its source's `out`: per node, this is the whole plan.
    if (restartConsole) {
        forgetPasses(p, NodeClass::All);
        p.ran = {};
    }
    for (Node& n : p.nodes) locateNode(p, n, pos, relocation(restartConsole));
}

void endSong(Plan& p, NodeClass cls) SUPPLE_RT {
    for (Node& n : p.nodes) {
        if (!inClass(cls, n.live) || !n.ringsOn()) continue;
        (n.rack ? n.rack->cut : n.releaseSong) = true;
    }
}

void smoothRestart(Plan& p, Node& n) SUPPLE_RT {
    if (!n.heard) return;
    if (!n.rack)
        for (std::size_t c = 0; c < 2; ++c) n.chainEnd[c].tail.restart(p.rate);
    for (std::size_t ei : n.in)
        if (Edge& e = p.edges[ei]; e.restartsHere)
            for (RestartTail& tail : e.restartTails) tail.restart(p.rate);
}

namespace {

// A loop pass begins at a node's input, `pos` on its clock there: what it holds ends and what the
// song holds there starts, on a playrate plan at the pass's own frame (rateEvents). Delay lines
// and plug-ins play on.
void beginPass(Plan& p, Node& n, std::int64_t pos) SUPPLE_RT {
    if (n.rack) locateRack(n, pos, p.rateEnabled ? RackLocate::RateWrap : RackLocate::Wrap);
    n.nextEvent = streamOf(n).cursorAt(double(pos));
    launchWrapped(n);  // a once clip is silent until launched again
    n.encoder.reset();
    n.keyEncoder.reset();
    n.decoder.reset();
    for (std::size_t ei : n.out) p.edges[ei].encoder.reset();
    if (!p.rateEnabled) n.releaseHeld = n.chasing.due = true;
}

// A pass begins at a stage's input: its envelopes and its modulation send at the first frame (the
// sums carry over it: the rack keeps its modules, the routes their delays).
void beginPass(Stage& st) SUPPLE_RT {
    for (ParamLane& ln : st.lanes) ln.forget(false);
    st.modRunStart = true;
    for (ModParam& m : st.mods) m.stale = true;
}

// `node` in each node of `cls`, and its stages, where a pass begins (`begins`, by how far behind
// the transport they are).
template <class Begins, class BeginNode>
void beginPasses(Plan& p, NodeClass cls, Begins&& begins, BeginNode&& node) SUPPLE_RT {
    if (std::none_of(p.passShifts.begin(), p.passShifts.end(), begins)) return;
    for (Node& n : p.nodes) {
        if (!inClass(cls, n.live)) continue;
        if (begins(n.timelineShift)) node(n);
        forEachStage(n, [&](Stage& st) SUPPLE_RT {
            if (begins(st.inputLatency)) beginPass(st);
        });
    }
}

}  // namespace

void loopWithin(Plan& p, const LoopRange& loop, std::int64_t pos, NodeClass cls) SUPPLE_RT {
    for (const bool live : {false, true})
        if (inClass(cls, live)) p.fold(live).within(loop, pos);
}

std::uint32_t inOnePass(const Plan& p, std::int64_t pos, std::uint32_t frames,
                        bool live) SUPPLE_RT {
    for (const std::int64_t shift : p.passShifts)
        frames = p.rateEnabled ? p.timelines[live ? 1 : 0]->untilWrap(pos - shift, frames)
                               : p.fold(live).until(pos - shift, frames);
    return frames;
}

void beginPasses(const Plan& p, std::span<Stage> chain, std::int64_t from, std::int64_t to,
                 bool live) SUPPLE_RT {
    for (Stage& st : chain)
        if (p.rateEnabled ? rateWrapped(p, from - st.inputLatency, to - st.inputLatency, live)
                          : p.fold(live).begins(to - st.inputLatency))
            beginPass(st);
}

std::uint32_t untilPasses(Plan& p, const LoopRange& loop, std::int64_t pos, std::uint32_t frames,
                          NodeClass cls) SUPPLE_RT {
    loopWithin(p, loop, pos, cls);
    frames = inOnePass(p, pos, frames, cls == NodeClass::Live);
    if (loop.active())
        for (const Node& n : p.nodes)
            if (inClass(cls, n.live)) frames = untilLeft(p, n, pos, frames);
    return frames;
}

std::int64_t passOn(Plan& p, const LoopRange& loop, std::int64_t pos, std::uint32_t frames,
                    NodeClass cls) SUPPLE_RT {
    const std::int64_t end = pos + frames;
    if (p.rateEnabled) {
        const auto begins = [&](std::int64_t shift) SUPPLE_RT {
            return rateWrapped(p, pos - shift, end - shift, cls == NodeClass::Live);
        };
        beginPasses(p, cls, begins, [&](Node& n) SUPPLE_RT { beginPass(p, n, end); });
        return end;
    }
    const std::int64_t next = loop.next(pos, end);
    if (next != end)
        for (const bool live : {false, true})
            if (inClass(cls, live)) p.fold(live).wrapped(next, end - next);
    loopWithin(p, loop, next, cls);
    const LoopFold& fold = p.fold(cls == NodeClass::Live);
    const auto begins = [&](std::int64_t shift) SUPPLE_RT { return fold.begins(next - shift); };
    if (std::none_of(p.passShifts.begin(), p.passShifts.end(), begins)) return next;
    beginPasses(p, cls, begins, [&](Node& n) SUPPLE_RT {
        beginPass(p, n, p.clockAt(next, n.timelineShift, n.live));
    });
    return next;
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
    p.edgesBySource.resize(p.edges.size());
    std::iota(p.edgesBySource.begin(), p.edgesBySource.end(), 0u);
    std::stable_sort(
        p.edgesBySource.begin(), p.edgesBySource.end(),
        [&](std::uint32_t a, std::uint32_t b) { return p.edges[a].fromId < p.edges[b].fromId; });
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

Node* carriedNode(Plan& from, const Node& node, NodeClass fromClass) SUPPLE_RT {
    Node* const old = findNode(from, node.id);
    return old && inClass(fromClass, old->live) ? old : nullptr;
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
    const auto rackIn = [](const Edge& e, const Node& at) SUPPLE_RT {
        return e.rackIn < 0 || !at.rack ? Id{} : at.rack->inIds[static_cast<std::size_t>(e.rackIn)];
    };
    for (const std::uint32_t oi : inEdgesFrom(from, old, edge.fromId)) {
        const Edge& previous = from.edges[oi];
        if (edge.route != previous.route || edge.tap != previous.tap ||
            edge.midi != previous.midi || (edge.stage >= 0) != (previous.stage >= 0) ||
            rackIn(edge, n) != rackIn(previous, old))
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

void writeOutputs(Plan& p, float* const* out, std::uint32_t width, std::uint32_t offset,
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
    for (OutputTap& o : p.outputs) {
        const Stereo& post = p.nodes[o.node].post;
        const bool waited = std::exchange(o.waits, p.waitsForPlace(p.nodes[o.node]));
        if (o.waits) continue;
        if (waited && k > 0) {  // it comes in from silence
            const float l = post.l[0], r = post.r[0];
            const std::uint32_t frames = FadingStep::framesAt(p.rate);
            const auto from = [&](int c, float x) SUPPLE_RT {
                if (c >= 0 && static_cast<std::size_t>(c) < p.outputSteps.size())
                    p.outputSteps[static_cast<std::size_t>(c)].add(-x, frames);
            };
            from(o.left, o.right < 0 ? 0.5f * (l + r) : l);
            from(o.right, r);
        }
        if (o.right < 0) {
            put(o.left, post.l.data(), true, post.r.data());
        } else {
            put(o.left, post.l.data(), false, nullptr);
            put(o.right, post.r.data(), false, nullptr);
        }
    }
    for (std::uint32_t c = 0; c < width && c < 64; ++c) {
        if (!written[c]) std::fill_n(out[c] + offset, k, 0.0f);
        p.outputSteps[c].run(out[c] + offset, k);
    }
}

namespace {

// A delay line's contents, where both have the same length.
template <class Line>
bool carryDelay(Line& to, Line& from) SUPPLE_RT {
    if (to.length != from.length) return false;
    std::swap(to.buf, from.buf);
    to.pos = from.pos;
    return true;
}

// The first of `from` running the same plug-in as `st`; null when none does.
template <class Chain>
auto* samePlugin(Chain& from, const Stage& st) SUPPLE_RT {
    const auto it = st.instance
                        ? std::find_if(from.begin(), from.end(),
                                       [&](const Stage& os) { return os.instance == st.instance; })
                        : from.end();
    return it == from.end() ? nullptr : &*it;
}

// A locate may still be waiting for pooled module ownership: that reset stays
// through another plan adoption by this executor. And what its Mod Outs last
// held, by module and input: a handover holds it.
void carryRack(RackNode& now, RackNode& was, double rate) SUPPLE_RT {
    now.resetNotes |= was.resetNotes;
    now.resetOutputs |= was.resetOutputs;
    now.resetModules |= was.resetModules;
    now.cut |= was.cut;
    now.wrapped |= was.wrapped;
    now.schedule->carry(*was.schedule);
    constexpr auto kModInputs = static_cast<std::size_t>(rack::host::kModOutInputs);
    for (std::size_t k = 0; k < now.modOutIds.size(); ++k)
        for (std::size_t j = 0; j < was.modOutIds.size(); ++j)
            if (was.modOutIds[j] == now.modOutIds[k])
                for (std::size_t i = 0; i < kModInputs; ++i)
                    now.modHeld[k * kModInputs + i] = was.modHeld[j * kModInputs + i];
    for (AlignBinding& cur : now.aligns)
        for (AlignBinding& prev : was.aligns)
            if (prev.id == cur.id) {
                for (std::size_t k = 0; k < cur.state.lanes.size(); ++k)
                    cur.state.lanes[k].carry(prev.state.lanes[k],
                                             static_cast<int>(FadingStep::framesAt(rate)));
                break;
            }
}

// The modulation reaching a node: its routes' delays, and its mixer targets'
// interpolation by object and parameter.
void carryModulation(Plan& to, Node& n, Plan& from, Node& old) SUPPLE_RT {
    // How late in the song what a route reaches plays.
    const auto plays = [](const Plan& p, const ModEdge& me) SUPPLE_RT {
        return p.nodes[me.from].timelineShift + me.tap + me.delay.length;
    };
    for (std::size_t mi : n.modIn) {
        ModEdge& me = to.modEdges[mi];
        for (std::size_t oi : old.modIn) {
            ModEdge& was = from.modEdges[oi];
            if (was.route != me.route) continue;
            const std::int64_t later = plays(to, me) - plays(from, was);
            if (later != 0 || !carryDelay(me.delay, was.delay)) me.delay.takeFrom(was.delay, later);
            me.delay.last = was.delay.last;
            me.preserveDelayOnLocate = true;
            break;
        }
    }
    for (Node::MixMod& mm : n.mixMods)
        for (const Node::MixMod& was : old.mixMods)
            if (was.object == mm.object && was.param == mm.param) {
                mm.prev = was.prev;
                mm.next = was.next;
                mm.arrives = was.arrives;
                mm.preserveOnLocate = true;
                break;
            }
}

// The curves of a strip or of an edge, each from its own in the plan before.
template <class T>
void carryCurves(T& now, const T& was) SUPPLE_RT {
    for (const auto curve : T::kCurves) (now.*curve).carry(was.*curve);
    now.vcas.carry(was.vcas);
}

// The strip's own state: faders, polarity and mono, and the console's.
void carryStrip(Plan& to, Node& n, const Plan& from, const Node& old) SUPPLE_RT {
    if (n.type != old.type) return;
    n.fader = old.fader;
    n.utility = old.utility;
    n.encoder.carry(old.encoder, to.smoothFrames);
    n.keyEncoder.carry(old.keyEncoder, to.smoothFrames);
    n.keyFader = old.keyFader;
    n.decoder.carry(old.decoder, to.smoothFrames);
    carryCurves(n, old);
    for (std::size_t ei : n.out)
        for (std::size_t oi : old.out) {
            Edge& e = to.edges[ei];
            const Edge& oe = from.edges[oi];
            if (e.route == oe.route && e.tap == oe.tap) {
                carryCurves(e, oe);
                e.linkFader = oe.linkFader;
                if (e.encode != oe.encode) break;  // the other never ran
                e.fader = oe.fader;
                e.encoder.carry(oe.encoder, to.smoothFrames);
                break;
            }
        }
}

void carryHeldNotes(Node& n, const Node& old) SUPPLE_RT {
    const auto target = [](const Node& x) {
        return x.noteTarget < 0 ? nullptr
                                : x.chain[static_cast<std::size_t>(x.noteTarget)].instance;
    };
    if (const host::Instance* plugin = target(n); plugin && plugin == target(old)) {
        for (std::size_t k = 0; k < n.held.size(); ++k)
            n.held[k] = static_cast<std::uint8_t>(std::min(255, n.held[k] + old.held[k]));
    }
    // The end of a pass, for its own instrument or for what its sends hold down.
    n.releaseHeld = n.releaseHeld || old.releaseHeld;
    n.releaseLive = n.releaseLive || old.releaseLive;
    n.releaseSong = n.releaseSong || old.releaseSong;
    n.controls = old.controls;
}

// What a stage's plug-in was last sent, by CLAP id: the modulation, the
// echo window's clock, its open gestures, and each lane's held sum, echo
// window and write hold. `ParamLane::held` and `holdReleaseGen` are the
// plan's own already (its initial bank); a latch goes along unless its
// hold was released in between. An earlier plan's slots of the same
// plug-in always fit.
void carrySent(Stage& st, const Stage& os) SUPPLE_RT {
    st.modHeard = os.modHeard;
    st.modEpoch = os.modEpoch;
    st.modRunStart = os.modRunStart;
    st.modArrives = os.modArrives;
    for (ModParam& m : st.mods)
        for (const ModParam& om : os.mods)
            if (om.clapId == m.clapId) {
                m.sent = om.sent;
                m.listed = om.listed;
                m.stale = om.stale;
                break;
            }
    st.blocks = os.blocks;
    st.openGesture = os.openGesture;
    st.openGestures = os.openGestures;
    for (ParamLane& ln : st.lanes)
        for (const ParamLane& ol : os.lanes)
            if (ol.clapId == ln.clapId) {
                ln.modSum = ol.modSum;
                if (st.instance == os.instance && ol.envelope == ln.envelope)
                    ln.resend = std::isnan(ol.lastSent) ? ol.resend : ol.lastSent;
                ln.sentBlock = ol.sentBlock;
                ln.gesture = ln.writes && ol.gesture;
                if (ol.envelope == ln.envelope) {
                    const bool released =
                        (ol.held && !ln.held) || ln.holdReleaseGen != ol.holdReleaseGen;
                    ln.latched = !released && ln.writes && ln.latches && ol.latched;
                }
                break;
            }
}

// The notes a stage holds, each bound to its note in the new plan. One the
// plan no longer has is released.
void carryVoices(Stage& st, const Stage& os) SUPPLE_RT {
    for (HeldVoice voice : os.voices) {
        if (st.voices.size() == st.voices.capacity()) {
            ++st.voiceDropped;
            break;
        }
        if (voice.origin.item == kBusNoteOrigin) {
            // A bus note follows its bus id, remapped after the pools
            // (carryRackMidi).
        } else if (voice.origin.item == kRackNoteOrigin) {
            // A routed note follows its voice slot, remapped the same way.
            if (st.rackMidiBase < 0) {
                voice.release = true;
                voice.live = false;
            }
        } else if (voice.sourceId >= 0) {
            if (const auto* found = rebindStrike(os, st, voice.sourceId))
                voice.sourceId = found->id;
            else
                voice.release = true;
        }
        st.voices.push_back(voice);
    }
}

// The resamplers of the plug-in's channels that both plans connect.
void carryResamplers(std::vector<OversampledChannel>& to,
                     std::vector<OversampledChannel>& from) SUPPLE_RT {
    for (std::size_t c = 0; c < std::min(to.size(), from.size()); ++c) {
        std::swap(to[c].filter, from[c].filter);
        MonoDelay &pad = to[c].pad, &was = from[c].pad;
        to[c].last = from[c].last;
        if (carryDelay(pad, was)) continue;
        pad.takeFrom(was);
        for (std::int64_t i = 0; i < pad.length - was.length; ++i)
            pad.buf[static_cast<std::size_t>(i)] = from[c].last;
    }
}

// Each stage of `chain` from the one that ran its plug-in.
void carryStages(std::vector<Stage>& chain, std::vector<Stage>& oldChain) SUPPLE_RT {
    for (Stage& st : chain) {
        Stage* const os = samePlugin(oldChain, st);
        if (!os) continue;
        st.nextNoteId = os->nextNoteId;
        st.told = os->told;
        st.toldResets = os->toldResets;
        st.toldActivations = os->toldActivations;
        st.reached = os->reached;
        st.busLive = os->busLive;
        st.sleeping = os->sleeping;
        st.toldSong = os->toldSong;
        st.songNext = os->songNext;
        st.slept = os->slept;
        carryVoices(st, *os);
        carrySent(st, *os);
        st.levels.carry(os->levels);
        st.activation = os->activation;
        const bool sameDelay = carryDelay(st.dry, os->dry);
        if (sameDelay)
            for (std::size_t k = 0; k < std::min(st.branch.size(), os->branch.size()); ++k)
                if (st.branch[k].channel == os->branch[k].channel)
                    carryDelay(st.branch[k].align, os->branch[k].align);
        // What the resamplers hold is on its way through the plug-in, whatever its own latency is
        // now said to be, unless it has restarted.
        const bool playsOn = os->activation == st.instance->activations();
        const bool sameRate = st.os == os->os && (playsOn || (sameDelay && st.osPad == os->osPad));
        if (sameRate) {
            carryResamplers(st.osIn, os->osIn);
            carryResamplers(st.osKey, os->osKey);
            carryResamplers(st.osOut, os->osOut);
        }
        st.preserveDryOnLocate = sameDelay || sameRate;
        if (st.chanDelay.size() == os->chanDelay.size() &&
            std::equal(std::begin(st.outPin), std::end(st.outPin), std::begin(os->outPin)))
            for (std::size_t c = 0; c < st.chanDelay.size(); ++c)
                carryDelay(st.chanDelay[c], os->chanDelay[c]);
    }
}

// What the plug-ins of `chain` were sent, from another chain that ran them:
// an FX or a take moved there starts afresh otherwise, but a route removed
// with the move still sends its 0.
void carryMoved(std::vector<Stage>& chain, const std::vector<Stage>& oldChain) SUPPLE_RT {
    for (Stage& st : chain)
        if (const Stage* os = samePlugin(oldChain, st)) carrySent(st, *os);
}

// Whether an item with a chain of its own plays something else at the same place in the song. (A
// split may round its own by a frame.)
bool moved(const Node& n, const TakeChain& tc, const Node& old, const TakeChain& otc) SUPPLE_RT {
    const auto clip = [](const Node& node, const TakeChain& chain) SUPPLE_RT {
        return chain.clip < 0 ? nullptr : &node.clips[static_cast<std::size_t>(chain.clip)];
    };
    const Clip *now = clip(n, tc), *was = clip(old, otc);
    if (!now != !was || (now && (now->mode != was->mode || !sameAudio(now->data, was->data))))
        return true;
    const auto begins = [](const Node& node, const TakeChain& chain, const Clip* audio) SUPPLE_RT {
        return chain.start - node.itemShift - (audio ? audio->offset : 0);
    };
    return std::abs(begins(n, tc, now) - begins(old, otc, was)) > 1;
}

// A take chain playing on keeps playing (no reset at the swap).
void carryTake(const Node& n, TakeChain& tc, const Node& old, TakeChain& otc,
               double rate) SUPPLE_RT {
    tc.active = otc.active;
    if (otc.active && !tc.clipChain) carryTakeChain(tc, otc, moved(n, tc, old, otc), rate);
    tc.held = otc.held;
    // An instrument that goes back hears its notes from elsewhere on, which is not another pass.
    if (otc.inputNext != INT64_MIN && tc.noteTarget >= 0 && otc.noteTarget >= 0) {
        const Stage& target = tc.chain[static_cast<std::size_t>(tc.noteTarget)];
        tc.inputNext = otc.inputNext;
        if (target.enters != Stage::Enters::GoesOn)
            tc.inputNext += old.notesShift(otc) - n.notesShift(tc);
    }
    tc.chasing.carry(otc.chasing);
    // A clip chain: what its input last read, and its delay back to the
    // switch while that keeps its length.
    tc.inputPlayer = otc.inputPlayer >= 0 ? tc.player : -1;
    tc.inputAnchor = tc.inputPlayer >= 0 ? otc.inputAnchor : INT64_MIN;
    tc.inputUnanchored = tc.inputPlayer >= 0 && otc.inputUnanchored;
    if (tc.delay.l.size() == otc.delay.l.size()) {
        tc.delay.copyFrom(otc.delay, static_cast<std::uint32_t>(otc.delay.l.size()));
        tc.delayAt = otc.delayAt;
    }
    // And where a relaunch glides to its start from.
    std::copy_n(otc.inputSteps.begin(), std::min(tc.inputSteps.size(), otc.inputSteps.size()),
                tc.inputSteps.begin());
    carryStages(tc.chain, otc.chain);
    // The plug-in that heard its notes, if another does now. (It is told anew should they come
    // back.)
    const auto hears = [](const TakeChain& chain) SUPPLE_RT {
        return chain.noteTarget < 0 ? nullptr
                                    : &chain.chain[static_cast<std::size_t>(chain.noteTarget)];
    };
    for (Stage& st : tc.chain) {
        const Stage* const was = samePlugin(otc.chain, st);
        if (!was || &st == hears(tc)) continue;
        const bool left = was == hears(otc);
        st.letsGo = left || was->letsGo;
        st.leaves = left ? otc.chasing.moved : was->leaves;
        if (left) st.told = nullptr;
    }
}

// The take chain of `node` that runs the take of `tc`; null: none.
template <class Of>
auto* chainOf(Of& node, const TakeChain& tc) SUPPLE_RT {
    const auto it = std::find_if(node.takeChains.begin(), node.takeChains.end(),
                                 [&](const TakeChain& x) { return x.take == tc.take; });
    return it == node.takeChains.end() ? nullptr : &*it;
}

void carryTakes(Node& n, Plan& from, Node& old, NodeClass fromClass, double rate) SUPPLE_RT {
    for (TakeChain& tc : n.takeChains) {
        if (TakeChain* otc = chainOf(old, tc)) {
            carryTake(n, tc, old, *otc, rate);
            continue;
        }
        // Moved here from another track. Only modulated chains look, so the
        // search stays short.
        if (std::none_of(tc.chain.begin(), tc.chain.end(),
                         [](const Stage& st) { return !st.mods.empty(); }))
            continue;
        for (Node& other : from.nodes)
            if (&other != &old && inClass(fromClass, other.live))
                if (const TakeChain* otc = chainOf(other, tc)) carryMoved(tc.chain, otc->chain);
    }
}

}  // namespace

void carryMix(Plan& from, Plan& to, NodeClass cls) SUPPLE_RT { carryMix(from, to, cls, cls); }

void carryMix(Plan& from, Plan& to, NodeClass toClass, NodeClass fromClass) SUPPLE_RT {
    // (Where the renderer ran every node of `from`, nobody followed the live ones' passes or what
    // they have played: what it has given `to` for them stays.)
    const bool followed = fromClass != NodeClass::Live || from.split;
    if (!from.rateEnabled && !to.rateEnabled && followed)
        for (const bool live : {false, true})
            if (inClass(toClass, live))
                to.fold(live) =
                    from.fold(toClass == fromClass ? live : fromClass == NodeClass::Live);
    for (const bool live : {false, true})
        if (followed && inClass(toClass, live)) {
            const bool was = inClass(fromClass, live) ? live : !live;
            to.stood[live ? 1 : 0] = from.stood[was ? 1 : 0];
            to.ran[live ? 1 : 0] = from.ran[was ? 1 : 0];
        }
    for (Node& n : to.nodes) {
        if (!inClass(toClass, n.live)) continue;
        // Only what this executor processed (the other one writes the rest).
        Node* const counterpart = carriedNode(from, n, fromClass);
        if (!counterpart) {
            if (!findNode(from, n.id))
                carryInEdges(to, n, from, nullptr, fromClass);
            else if (toClass == NodeClass::Live && fromClass == NodeClass::Live)
                joinInEdges(to, n, from);
            continue;
        }
        Node& old = *counterpart;
        n.wasHeard = old.wasHeard;
        n.chasing.carry(old.chasing);
        n.postReached = old.postReached;
        carryLaunch(old, n);  // what the channel plays, by clip (ADR-0097)
        retimeLaunch(n, to);
        // A switch's crossfade runs on whole song samples or the rate
        // timeline's position (launchClock): across a change of path it is
        // over.
        if (from.rateEnabled != to.rateEnabled && n.launch.now.fadeStart != kFadeAtNext)
            n.launch.now.fade = LaunchState::Fade::None;
        if (n.rack && old.rack) {
            carryRack(*n.rack, *old.rack, to.rate);
            carryRackOuts(to, n, from, old);
        }
        carryModulation(to, n, from, old);
        carryInEdges(to, n, from, &old, fromClass);
        n.itemTails = old.itemTails;
        if (n.cutsItems != old.cutsItems)
            for (CutTail& tail : n.itemTails) {
                tail.move(false);
                tail.last = 0;  // a cut from now on ends what was heard of them further on
            }
        n.itemSteps = old.itemSteps;
        carryStrip(to, n, from, old);
        carryHeldNotes(n, old);
        // A rack's plug-in stages have no voices: their notes are their
        // modules', which the rack pool keeps.
        carryStages(n.rackStages, old.rackStages);
        carryStages(n.inputChain, old.inputChain);
        const auto beside = std::min(n.inputMoreDelay.size(), old.inputMoreDelay.size());
        for (std::size_t c = 0; c < beside; ++c)
            carryDelay(n.inputMoreDelay[c], old.inputMoreDelay[c]);
        carryStages(n.chain, old.chain);
        carryChainSteps(to, n, from, old);
        carryMoved(n.inputChain, old.chain);
        carryMoved(n.chain, old.inputChain);
        carryTakes(n, from, old, fromClass, to.rate);
    }
    carryRackMidi(to, from, toClass, fromClass);
    carryOutputs(to, from, toClass, fromClass);
}

void carryPast(Plan& from, Plan& to, NodeClass toClass, NodeClass fromClass,
               std::int64_t device) SUPPLE_RT {
    for (Node& n : to.nodes) {
        if (!inClass(toClass, n.live)) continue;
        Node* const old = carriedNode(from, n, fromClass);
        if (!old) continue;
        if (n.rack && old->rack) {
            for (NotesFeed& feed : n.rack->notes)
                for (NotesFeed& was : old->rack->notes)
                    if (was.id == feed.id && was.source == feed.source)
                        feed.past.carry(was.past, was.chasing, [&](StreamPast& past) SUPPLE_RT {
                            feedPast(from, *old, was, device, past);
                        });
            continue;
        }
        n.past.carry(old->past, old->chasing,
                     [&](StreamPast& past) SUPPLE_RT { ownPast(from, *old, device, past); });
        for (TakeChain& tc : n.takeChains)
            if (TakeChain* const was = chainOf(*old, tc);
                was && was->active && tc.noteTarget >= 0 && was->noteTarget >= 0)
                tc.past.carry(was->past, was->chasing, [&](StreamPast& past) SUPPLE_RT {
                    takePast(from, *old, *was, device, past);
                });
    }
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

void assertMixBankAligned([[maybe_unused]] const Plan& p,
                          [[maybe_unused]] const MixSlots::Bank& bank) SUPPLE_RT {
    assert(p.mix != nullptr);
    assert(bank.strips.size() == p.nodes.size());
    assert(bank.routes.size() == p.edges.size());
    assert(bank.vcas.size() == p.mix->vcaIds.size());
    assert(bank.hardware.size() == p.hardwareMidi.size());
    assert(bank.stages.size() == p.mix->stageFx.size());
    assert(bank.lanes.size() == p.mix->laneEnvelopes.size());
    assert(bank.modulations.size() == p.modEdges.size());
    assert(bank.knobs.size() == p.mix->knobEnvelopes.size());
}

// `released`: targets the control thread released since the last publication,
// re-held or not. A lane the published bank holds counts one release for them,
// so a release -> hold coalesced before publication still clears its latch.
void writeHolds(const Plan& p, MixSlots::Bank& dst, const MixSlots::Bank& src,
                const model::Session& s, std::span<const model::EnvTarget> holds,
                std::span<const model::EnvTarget> released) {
    assertMixBankAligned(p, dst);
    assertMixBankAligned(p, src);
    for (std::size_t i = 0; i < p.nodes.size(); ++i) {
        const Id id = p.nodes[i].id;
        if (!s.tracks.find(id)) continue;
        MixSlots::StripValue& slot = dst.strips[i];
        slot.holdVolume = held(holds, id, "volume");
        slot.holdPan = held(holds, id, "pan");
        slot.holdWidth = held(holds, id, "width");
        slot.holdPanLeft = held(holds, id, "pan_left");
        slot.holdPanRight = held(holds, id, "pan_right");
        slot.holdPanBoost = held(holds, id, "pan_boost");
    }
    for (std::size_t i = 0; i < p.edges.size(); ++i) {
        const Edge& e = p.edges[i];
        const model::Route* r = e.route ? s.routes.find(*e.route) : nullptr;
        if (!r) continue;
        MixSlots::RouteValue& slot = dst.routes[i];
        if (e.rackSend) {
            slot.holdVolume = held(holds, *e.route, "volume");
            slot.holdPan = false;
            continue;
        }
        if (!r->from.track || !s.tracks.find(*r->from.track)) continue;
        slot.holdVolume = held(holds, *e.route, "volume");
        slot.holdPan = held(holds, *e.route, "pan");
    }
    const auto& vcaIds = p.mix->vcaIds;
    for (std::size_t i = 0; i < vcaIds.size(); ++i)
        if (const model::TrackGroup* g = s.groups.find(vcaIds[i]); g && g->vca)
            dst.vcas[i].holdVolume = held(holds, vcaIds[i], "volume");
    for (std::size_t k = 0; k < p.mix->stageFx.size(); ++k) {
        dst.stages[k].holdWet = held(holds, p.mix->stageFx[k], model::kWetParam);
        dst.stages[k].holdBypass = held(holds, p.mix->stageFx[k], model::kBypassParam);
    }
    const auto& laneEnvelopes = p.mix->laneEnvelopes;
    for (std::size_t k = 0; k < laneEnvelopes.size(); ++k) {
        const model::Envelope* env = s.envelopes.find(laneEnvelopes[k]);
        const bool nowHeld =
            !holds.empty() && env && held(holds, env->target.object, env->target.param);
        const bool release = src.lanes[k].held &&
                             (!nowHeld || (!released.empty() && env &&
                                           held(released, env->target.object, env->target.param)));
        // Compute releaseGen before updating held so dst and src may alias.
        dst.lanes[k].releaseGen = src.lanes[k].releaseGen + (release ? 1u : 0u);
        dst.lanes[k].held = nowHeld;
    }
    const auto& knobs = p.mix->knobEnvelopes;
    for (std::size_t k = 0; k < knobs.size(); ++k) {
        const model::Envelope* env = s.envelopes.find(knobs[k]);
        dst.knobs[k].held = env && held(holds, env->target.object, env->target.param);
    }
}
}  // namespace

void seedMix(Plan& next, const Plan* previous, const model::Session& s,
             std::span<const model::EnvTarget> holds, std::span<const model::EnvTarget> released) {
    MixSlots& mix = *next.mix;
    MixSlots::Bank& bank = mix.current();
    assertMixBankAligned(next, bank);

    // Seed lane hold/release history from the previous plan's published bank
    // (main-thread-owned; never reads mutable executor fields).
    bool seeded = false;
    if (!mix.laneEnvelopes.empty() && previous && previous->mix &&
        !previous->mix->laneEnvelopes.empty()) {
        const MixSlots& prevMix = *previous->mix;
        const MixSlots::Bank& prevBank = prevMix.current();
        assert(prevBank.lanes.size() == prevMix.laneEnvelopes.size());
        auto active = [](const MixSlots::LaneValue& l) { return l.held || l.releaseGen != 0; };
        if (std::any_of(prevBank.lanes.begin(), prevBank.lanes.end(), active)) {
            if (prevMix.laneEnvelopes == mix.laneEnvelopes) {
                std::copy(prevBank.lanes.begin(), prevBank.lanes.end(), bank.lanes.begin());
                seeded = true;
            } else {
                std::vector<std::pair<Id, MixSlots::LaneValue>> carried;
                for (std::size_t k = 0; k < prevBank.lanes.size(); ++k)
                    if (active(prevBank.lanes[k]))
                        carried.emplace_back(prevMix.laneEnvelopes[k], prevBank.lanes[k]);
                std::sort(carried.begin(), carried.end(),
                          [](const auto& a, const auto& b) { return a.first < b.first; });
                for (std::size_t k = 0; k < mix.laneEnvelopes.size(); ++k) {
                    const auto it =
                        std::lower_bound(carried.begin(), carried.end(), mix.laneEnvelopes[k],
                                         [](const auto& entry, Id id) { return entry.first < id; });
                    if (it != carried.end() && it->first == mix.laneEnvelopes[k]) {
                        bank.lanes[k] = it->second;
                        seeded = true;
                    }
                }
            }
        }
    }

    if (!seeded && holds.empty()) return;
    writeHolds(next, bank, bank, s, holds, released);
    // Sync all executor-owned fields to the coherent initial bank before
    // publication so every audio read (even the first) is single-shot.
    applyMixBank(next, NodeClass::All, bank);
}

void publishMix(Plan& p, const model::Session& s, std::span<const model::EnvTarget> holds,
                std::span<const model::EnvTarget> released) {
    MixSlots& mix = *p.mix;
    const MixSlots::Bank& prev = std::as_const(mix).current();
    const std::size_t nextBank = mix.selectFreeBank();
    MixSlots::Bank& next = mix.banks[nextBank];
    assertMixBankAligned(p, prev);
    // Seed from the published bank so compiled defaults and untouched fields
    // (rack nodes, parent sends, Note Out routes, lane release gens) persist.
    next.copyFrom(prev);
    // Solo (ADR-0060): the same function compile uses; a rack keeps its flag.
    const std::set<Id> silenced = model::soloSilencedTracks(s);
    for (std::size_t i = 0; i < p.nodes.size(); ++i) {
        const Id id = p.nodes[i].id;
        const model::Track* t = s.tracks.find(id);
        if (!t) continue;
        MixSlots::StripValue& slot = next.strips[i];
        slot.mute = t->mute;
        if (!p.nodes[i].rack) slot.soloSilenced = silenced.contains(id);
        slot.volumeDb = t->volumeDb;
        slot.pan = t->pan;
        slot.width = t->width;
        slot.panLeft = t->panLeft;
        slot.panRight = t->panRight;
    }
    for (std::size_t i = 0; i < p.edges.size(); ++i) {
        const Edge& e = p.edges[i];
        const model::Route* r = e.route ? s.routes.find(*e.route) : nullptr;
        if (!r) continue;
        MixSlots::RouteValue& slot = next.routes[i];
        slot.mute = r->mute;
        if (e.rackSend) {  // its level, no pan
            slot.volumeDb = r->volumeDb;
            slot.pan = 0.0;
            continue;
        }
        const model::Track* source = r->from.track ? s.tracks.find(*r->from.track) : nullptr;
        if (!source) continue;  // a parent send or Note Out has no strip pan
        slot.volumeDb = r->volumeDb;
        slot.pan = r->pan.resolve(source->pan);
    }
    for (std::size_t i = 0; i < p.hardwareMidi.size(); ++i)
        if (const auto* route = s.routes.find(p.hardwareMidi[i]->id))
            next.hardware[i].mute = route->mute;
    for (std::size_t k = 0; k < mix.stageFx.size(); ++k)
        if (const model::FxInstance* fx = s.fx.find(mix.stageFx[k])) {
            next.stages[k].wet = fx->wet / 100.0;
            next.stages[k].bypass = fx->bypass || fx->offline;
        }
    for (std::size_t i = 0; i < mix.vcaIds.size(); ++i)
        if (const model::TrackGroup* g = s.groups.find(mix.vcaIds[i]); g && g->vca) {
            next.vcas[i].mute = g->vca->mute;
            next.vcas[i].volumeDb = g->vca->volumeDb;
        }
    for (std::size_t i = 0; i < p.modEdges.size(); ++i)
        if (const model::Modulation* m = s.modulations.find(p.modEdges[i].route)) {
            next.modulations[i].depth = m->depth;
            next.modulations[i].enabled = m->enabled;
        }
    writeHolds(p, next, prev, s, holds, released);
    mix.publishBank(nextBank);
}

ExecutorChanges changedExecutors(const Plan& p, const model::Session& s) {
    if (!p.split) return {};
    const MixSlots& mix = *p.mix;
    const MixSlots::Bank& bank = mix.current();
    assertMixBankAligned(p, bank);
    // Who reads a value is who syncMix copies it for: a node's executor, an
    // edge's owner, a hardware MIDI route's source.
    bool live = false, rendered = false;
    auto touch = [&](const Node& owner) { (owner.live ? live : rendered) = true; };
    std::vector<bool> vcaMuteMoves(mix.vcaIds.size(), false);
    for (std::size_t i = 0; i < mix.vcaIds.size(); ++i)
        if (const model::TrackGroup* g = s.groups.find(mix.vcaIds[i]); g && g->vca)
            vcaMuteMoves[i] = g->vca->mute != bank.vcas[i].mute;
    auto touchVcas = [&](const VcaControls& vcas, const Node& owner) {
        for (const VcaControl& v : vcas.values)
            if (vcaMuteMoves[v.slot]) touch(owner);
    };
    const std::set<Id> silenced = model::soloSilencedTracks(s);
    auto stripMoves = [&](std::size_t i) {
        const model::Track* t = s.tracks.find(p.nodes[i].id);
        return t && (t->mute != bank.strips[i].mute ||
                     (!p.nodes[i].rack &&
                      silenced.contains(p.nodes[i].id) != bank.strips[i].soloSilenced));
    };
    for (std::size_t i = 0; i < p.nodes.size(); ++i) {
        const Node& n = p.nodes[i];
        if (stripMoves(i)) touch(n);
        touchVcas(n.vcas, n);
        std::size_t k = n.stageSlot;
        forEachStage(n, [&]([[maybe_unused]] const Stage& st) {
            assert(k < bank.stages.size() && mix.stageFx[k] == st.fx);
            const model::FxInstance* fx = s.fx.find(mix.stageFx[k]);
            if (fx && (fx->wet / 100.0 != bank.stages[k].wet ||
                       (fx->bypass || fx->offline) != bank.stages[k].bypass))
                touch(n);
            ++k;
        });
    }
    // An edge's owner is its source, or a key route's destination as in
    // syncMix. No value edit reaches a key route today: its mute compiles
    // (classify) and it carries no VCAs, since it takes its source's output
    // (a test pins both). A rack send's VCAs are its home's, read by the rack.
    for (std::size_t i = 0; i < p.edges.size(); ++i) {
        const Edge& e = p.edges[i];
        if (!e.route) continue;
        const Node& owner = p.nodes[e.stage >= 0 ? e.to : e.from];
        if (const model::Route* r = s.routes.find(*e.route); r && r->mute != bank.routes[i].mute)
            touch(owner);
        if (e.rackSend && e.rackHome >= 0 && stripMoves(static_cast<std::size_t>(e.rackHome)))
            touch(owner);
        touchVcas(e.vcas, owner);
    }
    // A modulation route is read where its target is (its source runs there too).
    for (std::size_t i = 0; i < p.modEdges.size(); ++i)
        if (const model::Modulation* m = s.modulations.find(p.modEdges[i].route);
            m &&
            (m->depth != bank.modulations[i].depth || m->enabled != bank.modulations[i].enabled))
            touch(p.nodes[p.modEdges[i].to]);
    // A hardware route's VCAs are its source's (prepareHardwareMidi), read by
    // the same executor: the node's own check covers them.
    for (std::size_t i = 0; i < p.hardwareMidi.size(); ++i) {
        const auto& route = *p.hardwareMidi[i];
        if (const model::Route* r = s.routes.find(route.id); r && r->mute != bank.hardware[i].mute)
            touch(p.nodes[route.source]);
    }
    return {live, rendered};
}

void dropClipChains(Plan& p) {
    // A route into a dropped clip chain's stage is left unplayed; item chains
    // come first in each node, so their indices stand.
    for (ModEdge& me : p.modEdges) {
        if (me.takeChain < 0) continue;
        const auto& chains = p.nodes[me.to].takeChains;
        if (!chains[static_cast<std::size_t>(me.takeChain)].clipChain) continue;
        me.takeChain = me.takeStage = -1;
        me.unplayed = true;
    }
    for (Node& n : p.nodes)
        std::erase_if(n.takeChains, [](const TakeChain& tc) { return tc.clipChain; });
    p.instances.clear();
    for (const Node& n : p.nodes)
        forEachStage(n, [&](const Stage& st) {
            if (st.instance) p.instances.push_back(st.instance);
        });
    std::sort(p.instances.begin(), p.instances.end());
    p.instances.erase(std::unique(p.instances.begin(), p.instances.end()), p.instances.end());
}

void applyMixBank(Plan& p, NodeClass cls, const MixSlots::Bank& bank) SUPPLE_RT {
    assertMixBankAligned(p, bank);
    auto ours = [&](const Node& n) { return inClass(cls, n.live); };
    auto syncVcas = [&](VcaControls& vcas) {
        for (VcaControl& v : vcas.values) {
            assert(v.slot < bank.vcas.size());
            const MixSlots::VcaValue& slot = bank.vcas[v.slot];
            v.mute = slot.mute;
            v.volumeDb = slot.volumeDb;
            v.hold = slot.holdVolume;
        }
    };
    for (std::size_t i = 0; i < p.nodes.size(); ++i) {
        Node& n = p.nodes[i];
        if (!ours(n)) continue;
        const MixSlots::StripValue& slot = bank.strips[i];
        n.mute = slot.mute;
        n.soloSilenced = slot.soloSilenced;
        n.volumeDb = slot.volumeDb;
        n.pan = slot.pan;
        n.holdVolume = slot.holdVolume;
        n.holdPan = slot.holdPan;
        n.holdWidth = slot.holdWidth;
        n.holdPanLeft = slot.holdPanLeft;
        n.holdPanRight = slot.holdPanRight;
        n.holdPanBoost = slot.holdPanBoost;
        n.staticGain = stripGain(n.master, n.volumeDb);
        if (!n.master) {
            n.panSettings.width = slot.width;
            n.panSettings.left = slot.panLeft;
            n.panSettings.right = slot.panRight;
        }
        syncVcas(n.vcas);
        if (n.rack)
            for (const auto& curve : n.rack->curves) curve->held = bank.knobs[curve->slot].held;
        std::size_t k = n.stageSlot;
        forEachStage(n, [&](Stage& st) {
            assert(k < bank.stages.size() && p.mix->stageFx[k] == st.fx);
            st.wet = bank.stages[k].wet;
            st.bypass = bank.stages[k].bypass;
            st.levels.holdWet = bank.stages[k].holdWet;
            st.levels.holdBypass = bank.stages[k].holdBypass;
            ++k;
            assert(st.laneSlot + st.lanes.size() <= bank.lanes.size());
            for (std::size_t j = 0; j < st.lanes.size(); ++j) {
                ParamLane& ln = st.lanes[j];
                assert(p.mix->laneEnvelopes[st.laneSlot + j] == ln.envelope);
                const MixSlots::LaneValue& lane = bank.lanes[st.laneSlot + j];
                // Main thread released (including hold -> release -> hold
                // coalesced before this sync or across a recompile): clear latch.
                if ((ln.held && !lane.held) || lane.releaseGen != ln.holdReleaseGen)
                    ln.latched = false;
                ln.held = lane.held;
                ln.holdReleaseGen = lane.releaseGen;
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
        const MixSlots::RouteValue& slot = bank.routes[i];
        const MixSlots::StripValue& source = bank.strips[e.from];
        e.muted = slot.mute;
        e.volumeDb = slot.volumeDb;
        e.pan = slot.pan;
        e.holdVolume = slot.holdVolume;
        e.holdPan = slot.holdPan;
        e.holdStripVolume = source.holdVolume;
        e.holdStripPan = source.holdPan;
        e.holdStripWidth = source.holdWidth;
        e.holdStripPanLeft = source.holdPanLeft;
        e.holdStripPanRight = source.holdPanRight;
        e.holdStripPanBoost = source.holdPanBoost;
        e.staticGain = e.rackSend ? sendGain(e.volumeDb, model::Tap::PreFader, 0)
                                  : sendGain(e.volumeDb, e.tap, source.volumeDb);
        // A rack send follows its home channel's mute.
        if (e.rackSend && e.rackHome >= 0) {
            const MixSlots::StripValue& home = bank.strips[static_cast<std::size_t>(e.rackHome)];
            e.homeMute = home.mute;
            e.homeSilenced = home.soloSilenced;
        }
        if (!p.nodes[e.from].master) {
            e.source.width = source.width;
            e.source.left = source.panLeft;
            e.source.right = source.panRight;
        }
        syncVcas(e.vcas);
    }
    for (std::size_t i = 0; i < p.hardwareMidi.size(); ++i) {
        auto& route = *p.hardwareMidi[i];
        if (!ours(p.nodes[route.source])) continue;
        route.mute = bank.hardware[i].mute;
        syncVcas(route.vcas);
    }
    for (std::size_t i = 0; i < p.modEdges.size(); ++i) {
        ModEdge& me = p.modEdges[i];
        if (!ours(p.nodes[me.to])) continue;
        me.depth = bank.modulations[i].depth;
        me.enabled = bank.modulations[i].enabled;
    }
}

void syncMix(Plan& p, NodeClass cls) SUPPLE_RT {
    p.mix->readIfChanged(cls,
                         [&](const MixSlots::Bank& bank) SUPPLE_RT { applyMixBank(p, cls, bank); });
}

}  // namespace supple::engine::detail
