// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Boundaries carried out on a plan's nodes (continuity.h): where each goes on in the song, what it
// keeps, and the steps that leaves.
#include "playback/continuity.h"

#include <algorithm>
#include <limits>

#include "launcher/clip_launch.h"
#include "midi/track_midi.h"
#include "playback/plan_events.h"
#include "playback/plan_internal.h"
#include "playback/plan_process.h"
#include "playback/route_change.h"
#include "rack/rack_process.h"

namespace supple::engine::detail {

namespace {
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

// What a stage holds outside its plug-in, which is reset.
void restartStage(Stage& st) SUPPLE_RT {
    st.voices.clear();
    st.pendingVoices.clear();
    st.sleeping = false;
    st.levels.restart();
    clearStageDelays(st);
}

// Its events are looked up where its input is (unityTakeEvents, rateEvents). Where the song jumps
// it is fresh at the next entry.
void locateTakes(Node& n, bool jumps) SUPPLE_RT {
    for (TakeChain& tc : n.takeChains) {
        for (Automation* a : {&tc.volume, &tc.pan, &tc.mute}) a->cursor = 0;
        resendLanes(tc.chain, jumps);
        if (!jumps) continue;
        for (Stage& st : tc.chain) restartStage(st);
        tc.chasing.restart();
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

// What `n` keeps of the sound that it and what comes to it played last, to go on from there.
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

// `n` and the racks before it begin afresh while someone is heard through
// them: the step in its own signal, and in what those racks send it, is taken
// off (RestartTail). Nothing for a node nobody is heard through.
void smoothRestart(Plan& p, Node& n) SUPPLE_RT {
    if (!n.heard) return;
    if (!n.rack)
        for (std::size_t c = 0; c < 2; ++c) n.chainEnd[c].tail.restart(p.rate);
    for (std::size_t ei : n.in)
        if (Edge& e = p.edges[ei]; e.restartsHere)
            for (RestartTail& tail : e.restartTails) tail.restart(p.rate);
}

// The one seek on the audio path.
void locateNode(Plan& p, Node& n, std::int64_t pos, Goes goes) SUPPLE_RT {
    const bool jumps = goes != Goes::On, afresh = goes == Goes::Afresh;
    const auto restart = [jumps](Automation& a) SUPPLE_RT { a.restart(jumps); };
    // What waits in a delay line is what its source has played, and goes on or ends as that does.
    // (Every source is located before what it plays into.)
    if (afresh) n.holds = Node::Holds::Nothing;
    const auto empties = [&](std::size_t from)
                             SUPPLE_RT { return jumps && !p.nodes[from].ringsOn(); };
    locateTakes(n, jumps);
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
        // A loop clip then plays by its phase before its anchor (render.md).
        launchRelocated(n);
        // The device's count moved with the song: its last switch is no frame of
        // this one.
        n.launch.switchPending = false;
        n.launch.switchAt = INT64_MIN;
        n.launch.switchPhase = std::numeric_limits<double>::quiet_NaN();
        restartModulation(n);
    }
    if (afresh) {
        for (auto* chain : {&n.rackStages, &n.inputChain, &n.chain})
            for (Stage& st : *chain) restartStage(st);
        resetTrackMidi(n);
        n.releaseHeld = n.releaseSong = false;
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
    for (auto* chain : {&n.rackStages, &n.inputChain, &n.chain}) resendLanes(*chain, jumps);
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
    n.eachCurve(restart);
    n.vcas.restart(jumps);
    // Modulation delays, as an edge's, and the mixer targets' interpolation with them (a mixer
    // target kept across a seek would play from the value before it up to the first grid point).
    for (std::size_t mi : n.modIn)
        if (ModEdge& me = p.modEdges[mi]; afresh || empties(me.from)) {
            me.delay.clear();
            awaitRoute(p, n, me);
        }
    if (afresh)
        for (Node::MixMod& mm : n.mixMods) {
            mm.prev = mm.next = 0.0;
            mm.arrives = -1;
            awaitRoutes(p, mm);
        }
    for (std::size_t ei : n.in) {
        Edge& e = p.edges[ei];
        if (empties(e.from) || (jumps && e.cutsHere)) {
            e.delay.clear();
            for (Edge::AuxLink& link : e.auxLinks) link.delay.clear();
        }
        if (jumps && e.cutsHere) {  // what it brought fades with the cut (CutTail)
            for (RestartTail& tail : e.restartTails) tail = {};
            for (Edge::AuxLink& link : e.auxLinks) link.restart = {};
        }
        // A rack send's controls belong to the rack's executor, which resets
        // them through its `out` edges (ADR-0062).
        if (!e.encode && !e.rackSend) e.eachCurve(restart);
    }
}

void endSong(Node& n) SUPPLE_RT { (n.rack ? n.rack->cut : n.releaseSong) = true; }

// What becomes of `n`, which the executor that crosses runs. Where that is into a plan, who ran it
// until here was found as the plan was taken over (matchPlans).
Goes becomes(const Boundary& at, const Plan* before, const Node& n) SUPPLE_RT {
    // (The first plan's instances and modules come from the pool, with what they held.)
    const bool elsewhere = at.kind == Boundary::Kind::Plan && (!before || n.changesHands);
    // (What holds nothing has nothing to lose: only its place is another.)
    return becomes(at, elsewhere, n.live, n.ringsOn() || n.holds == Node::Holds::Nothing);
}

// The edges into `n`, which goes on or begins afresh with a plan. An edge goes on where both of its
// ends do. From a source that alone goes on, what it brings has been playing and is new here; from
// one that alone begins afresh, what it brought ends.
void crossEdges(Plan& p, Node& n, Goes goes, NodeClass cls, const Boundary& at,
                const Plan& before) SUPPLE_RT {
    const bool ran = p.ran[n.live ? 1 : 0];  // carried over: only what was heard can step
    for (const std::size_t ei : n.in) {
        Edge& e = p.edges[ei];
        if (e.midi) continue;
        const Node& source = p.nodes[e.from];
        const bool own = inClass(cls, source.live);  // or another executor's, found by that one
        const Node* const was = own ? source.was : findNode(before, source.id);
        if (!was && !(own && source.changesHands)) continue;  // new, with its edges (carryInEdges)
        const bool ranHere = was && inClass(cls, was->live);
        // (What another executor runs goes on there, unless it was run here.)
        const bool goesOn = own ? becomes(at, &before, source) == Goes::On : !ranHere;
        // (A node that was handed over has brought its edges, but for those from here.)
        const bool begins = goes == Goes::Afresh || (n.changesHands && ranHere);
        if (goesOn && begins && ran)
            beginEdge(p, e, n.changesHands);
        else if (!goesOn && goes == Goes::On)
            breakEdge(p, e, at.handedOver);
    }
}

// What rings on over a cut into `n`, which begins afresh, is heard there for the first time.
void hearRinging(Plan& p, Node& n) SUPPLE_RT {
    if (!n.heard) return;
    for (const std::size_t ei : n.in)
        if (Edge& e = p.edges[ei]; !e.midi && !e.cutsHere && p.nodes[e.from].ringsOn())
            beginEdge(p, e, false);
}
}  // namespace

void cross(Plan& p, NodeClass cls, const Boundary& at, std::int64_t pos, Plan* before,
           std::span<host::Instance* const> share, std::span<bool> resets) SUPPLE_RT {
    using Kind = Boundary::Kind;
    // Whether this executor ran any of `before`: there may have been no live region.
    const bool ran = before && (cls != NodeClass::Live || before->split);
    for (const bool live : {false, true}) {
        const bool goesOn = at.kind == Kind::Plan    ? ran || at.handedOver
                            : at.kind == Kind::Start ? live
                                                     : false;
        if (!inClass(cls, live) || goesOn) continue;
        p.fold(live) = {};  // what is behind has no pass before to play to its end
        // (What rings on may still step.)
        if (at.kind != Kind::Cut || at.cut != Cut::RingOn) p.ran[live ? 1 : 0] = false;
    }
    if (at.kind == Kind::Cut && at.cut == Cut::Hard) {  // nothing fades in, or out
        for (OutputTap& o : p.outputs)
            if (inClass(cls, p.nodes[o.node].live)) o.waits = false;
        if (inClass(cls, p.split)) p.outputSteps = {};
    }
    const auto reset = [&](const Stage& st) SUPPLE_RT {
        const auto it = std::lower_bound(share.begin(), share.end(), st.instance);
        if (st.instance && it != share.end() && *it == st.instance)
            resets[static_cast<std::size_t>(it - share.begin())] = true;
    };
    for (Node& n : p.nodes) {
        if (!inClass(cls, n.live)) continue;
        const Goes goes = becomes(at, before, n);
        if (goes == Goes::On && at.kind != Kind::Plan) continue;  // it is where it was
        // (The live region crosses a cut where it stands and at its place. What hasn't run in
        // between was reset the first time.)
        const bool again =
            cls == NodeClass::Live && at.kind == Kind::Cut && n.holds == Node::Holds::Nothing;
        if (goes == Goes::RingsOn) endSong(n);
        if (goes != Goes::On)
            for (const TakeChain& tc : n.takeChains)
                for (const Stage& st : tc.chain)
                    if (tc.active) reset(st);  // (or as it is entered)
        locateNode(p, n, pos, goes);
        if (goes == Goes::Afresh && (at.kind == Kind::Plan || at.cut == Cut::RingOn))
            forgetPlayed(p, n);  // the device's own fade ends what was heard of it
        if (at.kind == Kind::Plan && ran) crossEdges(p, n, goes, cls, at, *before);
        if (goes != Goes::Afresh) continue;
        for (const auto* chain : {&n.rackStages, &n.inputChain, &n.chain})
            for (const Stage& st : *chain)
                if (!again) reset(st);
        if (at.kind != Kind::Cut) continue;
        if (at.cut == Cut::RingOn) hearRinging(p, n);
        if (at.cut == Cut::Afresh) smoothRestart(p, n);
    }
}

}  // namespace supple::engine::detail
