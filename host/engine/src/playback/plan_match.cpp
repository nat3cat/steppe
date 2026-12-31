// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "playback/plan_match.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <span>
#include <vector>

#include "rack/rack_node.h"

namespace supple::engine::detail {
namespace {

Stage::Runs runs(const Stage& st, const Stage& was) SUPPLE_RT {
    using Runs = Stage::Runs;
    if (st.instance != was.instance) return Runs::Anew;
    return (was.takenOut && !st.takenOut) || was.activation != activationNow(st) ? Runs::Again
                                                                                 : Runs::On;
}

// A plug-in is its instance. An effect without one, or with another, stands where the same effect
// stood.
void matchChain(std::vector<Stage>& chain, std::vector<Stage>& before) SUPPLE_RT {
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
void matchMoved(std::vector<Stage>& chain, const std::vector<Stage>& other) SUPPLE_RT {
    for (Stage& st : chain) {
        if (st.runs != Stage::Runs::Anew || !st.instance) continue;
        for (const Stage& was : other)
            if (was.instance == st.instance) st.elsewhere = &was;
    }
}

TakeChain* chainOf(Node& node, const TakeChain& tc) SUPPLE_RT {
    const auto it = std::find_if(node.takeChains.begin(), node.takeChains.end(),
                                 [&](const TakeChain& x) SUPPLE_RT { return x.take == tc.take; });
    return it == node.takeChains.end() ? nullptr : &*it;
}

void matchTakes(Plan& from, Node& n, NodeClass fromClass) SUPPLE_RT {
    for (TakeChain& tc : n.takeChains) {
        tc.was = chainOf(*n.was, tc);
        if (tc.was) {
            matchChain(tc.chain, tc.was->chain);
            continue;
        }
        for (Stage& st : tc.chain) {
            st.was = nullptr;
            st.elsewhere = nullptr;
            st.runs = Stage::Runs::Anew;
        }
        // Moved here from another track. Only modulated chains look, so the search stays short.
        if (std::none_of(tc.chain.begin(), tc.chain.end(),
                         [](const Stage& st) SUPPLE_RT { return !st.mods.empty(); }))
            continue;
        for (Node& other : from.nodes)
            if (inClass(fromClass, other.live))
                if (TakeChain* const was = chainOf(other, tc)) matchMoved(tc.chain, was->chain);
    }
}

// What modulates a node, and what of its mixer is modulated.
void matchModulation(Plan& from, Plan& to, Node& n) SUPPLE_RT {
    for (const std::size_t mi : n.modIn) {
        ModEdge& edge = to.modEdges[mi];
        edge.was = nullptr;
        for (const std::size_t oi : n.was->modIn)
            if (from.modEdges[oi].route == edge.route) edge.was = &from.modEdges[oi];
    }
    for (Node::MixMod& mod : n.mixMods) {
        mod.was = nullptr;
        for (Node::MixMod& was : n.was->mixMods)
            if (was.object == mod.object && was.param == mod.param) mod.was = &was;
    }
}

void matchNodes(Plan& from, Plan& to, NodeClass toClass, NodeClass fromClass) SUPPLE_RT {
    auto before = from.nodeIndex.begin();
    for (const Plan::NodeKey& key : to.nodeIndex) {
        while (before != from.nodeIndex.end() && before->id < key.id) ++before;
        Node& n = to.nodes[key.node];
        if (!inClass(toClass, n.live)) continue;
        n.was = before != from.nodeIndex.end() && before->id == key.id ? &from.nodes[before->node]
                                                                       : nullptr;
        n.changesHands = n.was && !inClass(fromClass, n.was->live);
        if (n.changesHands) n.was = nullptr;
        if (!n.was) continue;
        n.deviceGoesOn = n.midiIn && n.was->midiIn && n.midiIn->hearsAs(*n.was->midiIn);
        matchChain(n.rackStages, n.was->rackStages);
        matchChain(n.inputChain, n.was->inputChain);
        matchChain(n.chain, n.was->chain);
        matchMoved(n.inputChain, n.was->chain);
        matchMoved(n.chain, n.was->inputChain);
        matchTakes(from, n, fromClass);
        matchModulation(from, to, n);
    }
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
           (!edge.mapped || std::equal(&edge.map[0][0], &edge.map[0][0] + 4, &was.map[0][0])) &&
           (edge.stage < 0 || edge.muted == was.muted);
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

// Whether a MIDI send goes from where `was` came from to where that went, on the same channels:
// what that left its target's controllers at is its own then.
bool sameEnds(const Plan& from, const Plan& to, const Edge& edge, const Edge& was) SUPPLE_RT {
    const Node &n = to.nodes[edge.to], &source = to.nodes[edge.from];
    if (n.was != &from.nodes[was.to] || edge.midiFrom != was.midiFrom || edge.midiTo != was.midiTo)
        return false;
    const auto notesOut = [](const Node& at, int k) SUPPLE_RT {
        return k < 0 ? Id{} : at.rack->notesOut[static_cast<std::size_t>(k)].id;
    };
    const auto notes = [](const Node& at, int k) SUPPLE_RT {
        return k < 0 ? Id{} : at.rack->notes[static_cast<std::size_t>(k)].id;
    };
    return notesOut(source, edge.rackNotes) == notesOut(from.nodes[was.from], was.rackNotes) &&
           notes(n, edge.midiNotes) == notes(*n.was, was.midiNotes);
}

// Calls each(edge, before) for the edges of `to`, `before` being those of `from` out of the same
// node, as indices.
template <class Each>
void eachBySource(const Plan& from, Plan& to, Each&& each) SUPPLE_RT {
    const auto source = [&](auto it) SUPPLE_RT { return from.edges[*it].fromId; };
    const auto end = from.edgesBySource.end();
    auto first = from.edgesBySource.begin(), last = first;
    for (const std::uint32_t at : to.edgesBySource) {
        Edge& edge = to.edges[at];
        while (first != end && source(first) < edge.fromId) last = ++first;
        while (last != end && source(last) == edge.fromId) ++last;
        each(edge, std::span(first, last));
    }
}

// The edges into the nodes this executor runs, and out of them. A route brings one audio signal of
// its source to one place, and a strip sends one to its parent, so the source and the route tell an
// audio edge from every other; from another tap it is another signal. A MIDI route may bring the
// same to several places.
void matchEdges(Plan& from, Plan& to, NodeClass toClass, NodeClass fromClass) SUPPLE_RT {
    using Brings = Edge::Brings;
    for (Edge& was : from.edges)
        if (inClass(fromClass, from.nodes[was.to].live)) was.goesOn = false;
    bool newSends = false;
    eachBySource(from, to, [&](Edge& edge, std::span<const std::uint32_t> before) SUPPLE_RT {
        const bool ours = inClass(toClass, to.nodes[edge.to].live);
        if (!ours && (edge.midi || !inClass(toClass, to.nodes[edge.from].live))) return;
        edge.was = nullptr;
        edge.brings = Brings::Anew;
        for (const std::uint32_t at : before) {
            Edge& was = from.edges[at];
            if (was.midi != edge.midi || was.route != edge.route) continue;
            if (edge.midi) {
                if (!sameEnds(from, to, edge, was)) continue;
                edge.brings = was.tap == edge.tap && was.delay.length == edge.delay.length
                                  ? Brings::Alike
                                  : Brings::Otherwise;
            } else {
                if (was.tap != edge.tap) continue;
                if (ours) edge.brings = brings(from, to, edge, was, fromClass);
            }
            edge.was = &was;
            if (edge.brings >= Brings::Otherwise) was.goesOn = true;
            break;
        }
        matchLinks(edge);
        newSends = newSends || (edge.midi && !edge.was);
    });
    if (!newSends) return;
    // A send that is new takes the place of one between the same ends that is gone.
    eachBySource(from, to, [&](Edge& edge, std::span<const std::uint32_t> before) SUPPLE_RT {
        if (!edge.midi || edge.was || !inClass(toClass, to.nodes[edge.to].live)) return;
        for (const std::uint32_t at : before) {
            Edge& was = from.edges[at];
            if (!was.midi || was.goesOn || !sameEnds(from, to, edge, was)) continue;
            edge.was = &was;
            edge.brings = Brings::Otherwise;
            was.goesOn = true;
            break;
        }
    });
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
    matchNodes(from, to, toClass, fromClass);
    matchEdges(from, to, toClass, fromClass);
}

}  // namespace supple::engine::detail
