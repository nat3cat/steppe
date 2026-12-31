// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "playback/plan_match.h"

#include <algorithm>
#include <cstddef>
#include <functional>
#include <span>
#include <vector>

#include "rack/rack_node.h"

namespace supple::engine::detail {
namespace {

// Calls each(item, before) for all of `to`, `before` being the one of `from` with the same key, or
// null. Both are sorted by it, and have each once.
template <class Items, class KeyOf, class Each>
void alongside(Items& to, Items& from, KeyOf keyOf, Each&& each) SUPPLE_RT {
    auto before = from.begin();
    for (auto& item : to) {
        while (before != from.end() && std::invoke(keyOf, *before) < std::invoke(keyOf, item))
            ++before;
        const bool same =
            before != from.end() && std::invoke(keyOf, *before) == std::invoke(keyOf, item);
        each(item, same ? &*before : nullptr);
    }
}

Stage::Runs runs(const Stage& st, const Stage& was) SUPPLE_RT {
    using Runs = Stage::Runs;
    if (st.instance != was.instance) return Runs::Anew;
    return (was.takenOut && !st.takenOut) || was.activation != activationNow(st) ? Runs::Again
                                                                                 : Runs::On;
}

// A plug-in is its instance. An effect without one, or with another, stands where the same effect
// stood.
void matchChain(std::span<Stage> chain, std::span<Stage> before) SUPPLE_RT {
    for (Stage& st : chain) {
        st.was = nullptr;
        st.elsewhere = nullptr;
    }
    for (Stage& was : before) {
        Stage* next = nullptr;
        for (Stage& st : chain) {
            if (was.instance && st.instance == was.instance) {
                next = &st;
                break;
            }
            if (st.fx == was.fx && !st.was) next = &st;
        }
        if (next) next->was = &was;
    }
    for (Stage& st : chain) st.runs = st.was ? runs(st, *st.was) : Stage::Runs::Anew;
}

// The plug-ins of `chain` that came from another one.
void matchMoved(std::span<Stage> chain, std::span<const Stage> other) SUPPLE_RT {
    for (Stage& st : chain) {
        if (st.runs != Stage::Runs::Anew || !st.instance) continue;
        for (const Stage& was : other)
            if (was.instance == st.instance) st.elsewhere = &was;
    }
}

void matchNodes(Plan& from, Plan& to, NodeClass toClass, NodeClass fromClass) SUPPLE_RT {
    using Key = Plan::NodeKey;
    alongside(to.nodeIndex, from.nodeIndex, &Key::key, [&](Key& key, Key* before) SUPPLE_RT {
        Node& n = to.nodes[key.node];
        if (!inClass(toClass, n.live)) return;
        n.was = before ? &from.nodes[before->node] : nullptr;
        n.changesHands = n.was && !inClass(fromClass, n.was->live);
        if (n.changesHands) n.was = nullptr;
        if (!n.was) return;
        n.deviceGoesOn = n.midiIn && n.was->midiIn && n.midiIn->hearsAs(*n.was->midiIn);
        matchChain(n.rackStages, n.was->rackStages);
        matchChain(n.inputChain, n.was->inputChain);
        matchChain(n.chain, n.was->chain);
        matchMoved(n.inputChain, n.was->chain);
        matchMoved(n.chain, n.was->inputChain);
        for (Node::MixMod& mod : n.mixMods) {
            mod.was = nullptr;
            for (Node::MixMod& was : n.was->mixMods)
                if (was.object == mod.object && was.param == mod.param) mod.was = &was;
        }
    });
}

// A take goes on where its node still plays it. Come from another track, its plug-ins are the ones
// that were there.
void matchTakes(Plan& from, Plan& to, NodeClass toClass, NodeClass fromClass) SUPPLE_RT {
    using Key = Plan::TakeKey;
    alongside(to.takeIndex, from.takeIndex, &Key::key, [&](Key& key, Key* before) SUPPLE_RT {
        Node& n = to.nodes[key.node];
        if (!inClass(toClass, n.live) || !n.was) return;
        TakeChain& tc = n.takeChains[key.chain];
        Node* const old = before ? &from.nodes[before->node] : nullptr;
        TakeChain* const was =
            old && inClass(fromClass, old->live) ? &old->takeChains[before->chain] : nullptr;
        tc.was = old == n.was ? was : nullptr;
        matchChain(tc.chain, tc.was ? std::span(tc.was->chain) : std::span<Stage>());
        if (was && !tc.was) matchMoved(tc.chain, was->chain);
    });
}

void matchModulation(Plan& from, Plan& to, NodeClass toClass) SUPPLE_RT {
    alongside(to.modEdges, from.modEdges, &ModEdge::route,
              [&](ModEdge& edge, ModEdge* before) SUPPLE_RT {
                  const Node& n = to.nodes[edge.to];
                  if (!inClass(toClass, n.live)) return;
                  edge.was = before && n.was == &from.nodes[before->to] ? before : nullptr;
              });
}

// Whether both bring the same signal to the same place of `n` and the node it goes on from.
bool samePlace(const Edge& edge, const Node& n, const Edge& was) SUPPLE_RT {
    if (edge.stage >= 0 || was.stage >= 0)
        return edge.stage >= 0 && was.stage >= 0 &&
               n.chain[static_cast<std::size_t>(edge.stage)].was ==
                   &n.was->chain[static_cast<std::size_t>(was.stage)];
    const auto rackIn = [](const Edge& e, const Node& at) SUPPLE_RT {
        return e.rackIn < 0 || !at.rack ? Id{} : at.rack->inIds[static_cast<std::size_t>(e.rackIn)];
    };
    return rackIn(edge, n) == rackIn(was, *n.was);
}

// Whether the edge treats its source as its predecessor did. (Levels move on their own.)
bool bringsAlike(const Edge& edge, const Edge& was) SUPPLE_RT {
    return edge.mono == was.mono && edge.invert == was.invert && edge.encode == was.encode &&
           edge.auxOnly == was.auxOnly && edge.mapped == was.mapped &&
           (!edge.mapped || edge.map == was.map) && (edge.stage < 0 || edge.muted == was.muted);
}

Edge::Brings brings(const Plan& from, const Plan& to, const Edge& edge, const Edge& was,
                    NodeClass fromClass) SUPPLE_RT {
    using Brings = Edge::Brings;
    const Node& n = to.nodes[edge.to];
    const Node& before = from.nodes[was.to];
    if (n.was == &before && samePlace(edge, n, was))
        return bringsAlike(edge, was) ? Brings::Alike : Brings::Otherwise;
    return was.encode == edge.encode && (was.stage >= 0) == (edge.stage >= 0) &&
                   inClass(fromClass, before.live)
               ? Brings::Elsewhere
               : Brings::Anew;
}

void matchLinks(Edge& edge) SUPPLE_RT {
    for (Edge::AuxLink& link : edge.auxLinks) link.was = nullptr;
    if (edge.brings < Edge::Brings::Otherwise) return;
    for (Edge::AuxLink& was : edge.was->auxLinks) was.goesOn = false;
    for (Edge::AuxLink& link : edge.auxLinks)
        for (Edge::AuxLink& was : edge.was->auxLinks)
            if (was.from == link.from && was.to == link.to && !was.goesOn) {
                link.was = &was;
                was.goesOn = true;
                break;
            }
}

// The audio into the nodes this executor runs, and out of them. From another tap a route brings
// another signal.
void matchEdges(Plan& from, Plan& to, NodeClass toClass, NodeClass fromClass) SUPPLE_RT {
    using Key = Plan::EdgeKey;
    alongside(to.edgeIndex, from.edgeIndex, &Key::key, [&](Key& key, Key* before) SUPPLE_RT {
        Edge& edge = to.edges[key.edge];
        const bool ours = inClass(toClass, to.nodes[edge.to].live);
        if (!ours && !inClass(toClass, to.nodes[edge.from].live)) return;
        Edge* const was = before ? &from.edges[before->edge] : nullptr;
        edge.was = was && was->tap == edge.tap ? was : nullptr;
        edge.brings =
            edge.was && ours ? brings(from, to, edge, *was, fromClass) : Edge::Brings::Anew;
        if (edge.brings >= Edge::Brings::Otherwise) was->goesOn = true;
        matchLinks(edge);
    });
}

// The MIDI into the nodes this executor runs. What a send left the controllers of its target at is
// its own as long as it goes between the same ends.
void matchSends(Plan& from, Plan& to, NodeClass toClass) SUPPLE_RT {
    using Brings = Edge::Brings;
    using Key = Plan::SendKey;
    bool newSends = false;
    alongside(to.sendIndex, from.sendIndex, &Key::key, [&](Key& key, Key* before) SUPPLE_RT {
        Edge& edge = to.edges[key.edge];
        const Node& n = to.nodes[edge.to];
        if (!inClass(toClass, n.live)) return;
        edge.was = before && n.was ? &from.edges[before->edge] : nullptr;
        edge.brings = Brings::Anew;
        newSends = newSends || !edge.was;
        if (!edge.was) return;
        const Edge& was = *edge.was;
        edge.brings = was.tap == edge.tap && was.delay.length == edge.delay.length
                          ? Brings::Alike
                          : Brings::Otherwise;
        edge.was->goesOn = true;
    });
    if (!newSends) return;
    // One that is new takes the place of one between the same ends that is gone.
    auto gone = from.sendIndex.begin();
    for (const Key& key : to.sendIndex) {
        Edge& edge = to.edges[key.edge];
        const Node& n = to.nodes[edge.to];
        if (!inClass(toClass, n.live) || !n.was || edge.was) continue;
        while (gone != from.sendIndex.end() &&
               (gone->ends() < key.ends() ||
                (gone->ends() == key.ends() && from.edges[gone->edge].goesOn)))
            ++gone;
        if (gone == from.sendIndex.end() || gone->ends() != key.ends()) continue;
        edge.was = &from.edges[gone->edge];
        edge.brings = Brings::Otherwise;
        edge.was->goesOn = true;
    }
}

}  // namespace

bool heardAlike(const Stage& st) SUPPLE_RT {
    if (st.runs != Stage::Runs::On) return false;
    const Stage& was = *st.was;
    return st.takenOut == was.takenOut && st.latency == was.latency && st.os == was.os &&
           st.osPad == was.osPad && std::equal(st.inPin, st.inPin + 2, was.inPin) &&
           std::equal(st.outPin, st.outPin + 2, was.outPin) && st.inMore == was.inMore &&
           st.auxOutPin == was.auxOutPin && st.keyPins == was.keyPins;
}

void matchPlans(Plan& from, Plan& to, NodeClass toClass, NodeClass fromClass) SUPPLE_RT {
    for (Edge& was : from.edges)
        if (inClass(fromClass, from.nodes[was.to].live)) was.goesOn = false;
    matchNodes(from, to, toClass, fromClass);
    matchTakes(from, to, toClass, fromClass);
    matchModulation(from, to, toClass);
    matchEdges(from, to, toClass, fromClass);
    matchSends(from, to, toClass);
}

}  // namespace supple::engine::detail
