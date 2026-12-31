// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
// An adoption's match (matchPlans) and findNode pair exactly what pairwise scans would. The scans
// below are the reference.
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <utility>

#include "playback/plan.h"
#include "playback/plan_carry.h"
#include "playback/plan_match.h"
#include "rack/rack_node.h"

namespace supple::engine::carry_test {
struct CarryMatches {
    std::uint64_t nodes = 0, edges = 0, sends = 0, live = 0;  // pairs found
    std::uint64_t wrong = 0;                                  // lookups that differ
    std::uint64_t otherFx = 0;   // key edges whose route now feeds another FX
    std::uint64_t replaced = 0;  // sends that take the place of one that is gone
    std::uint64_t takes = 0, movedFx = 0, modulations = 0;
};

// Whether both are sends from one place to one place, on the same channels.
inline bool sameEnds(const detail::Plan& to, const detail::Edge& edge, const detail::Plan& from,
                     const detail::Edge& old) {
    const auto &source = to.nodes[edge.from], &before = from.nodes[old.from];
    const auto &target = to.nodes[edge.to], &oldTarget = from.nodes[old.to];
    return edge.midi && old.midi && edge.midiFrom == old.midiFrom && edge.midiTo == old.midiTo &&
           source.id == before.id && target.id == oldTarget.id &&
           (!source.rack ||
            source.rack->notesOut.at(static_cast<std::size_t>(edge.rackNotes)).id ==
                before.rack->notesOut.at(static_cast<std::size_t>(old.rackNotes)).id) &&
           (!target.rack ||
            target.rack->notes.at(static_cast<std::size_t>(edge.midiNotes)).id ==
                oldTarget.rack->notes.at(static_cast<std::size_t>(old.midiNotes)).id);
}
// A send that goes on unchanged: with the same route, tap and delay too.
inline bool sameSend(const detail::Plan& to, const detail::Edge& edge, const detail::Plan& from,
                     const detail::Edge& old) {
    return sameEnds(to, edge, from, old) && edge.route == old.route && edge.tap == old.tap &&
           edge.delay.length == old.delay.length;
}

// A take goes on in its node.
inline void checkTakes(const detail::Node& n, CarryMatches& out) {
    for (const detail::TakeChain& tc : n.takeChains) {
        const detail::TakeChain* scanned = nullptr;
        for (const detail::TakeChain& was : n.was->takeChains)
            if (was.take == tc.take) scanned = &was;
        out.wrong += tc.was != scanned;
        out.takes += scanned != nullptr;
    }
}

// A plug-in that was in another chain is found there, on whichever node of the class.
inline void checkMoved(const detail::Plan& from, const detail::Node& n, int fromClass,
                       CarryMatches& out) {
    detail::forEachStage(n, [&](const detail::Stage& st) {
        const detail::Stage* scanned = nullptr;
        const bool stayed = n.was && st.was && st.was->instance == st.instance;
        if (st.instance && !stayed)
            for (const detail::Node& old : from.nodes)
                if (fromClass < 0 || old.live == (fromClass == 1))
                    detail::forEachStage(old, [&](const detail::Stage& was) {
                        if (was.instance == st.instance) scanned = &was;
                    });
        out.wrong += st.elsewhere != scanned;
        out.movedFx += scanned != nullptr;
    });
}

// A new send takes the place of one between the same ends that is gone, each of another, as long as
// there are any.
inline void checkSends(const detail::Plan& from, const detail::Plan& to, const detail::Node& n,
                       CarryMatches& out) {
    for (const std::size_t ei : n.in) {
        const detail::Edge& edge = to.edges[ei];
        if (!edge.midi) continue;
        std::size_t now = 0, before = 0, went = 0, claims = 0;
        for (const std::size_t other : n.in) {
            const detail::Edge& e = to.edges[other];
            now += sameEnds(to, e, to, edge) && e.was;
            claims += e.midi && edge.was && e.was == edge.was;
        }
        for (const std::size_t oi : n.was->in) {
            before += sameEnds(to, edge, from, from.edges[oi]);
            went += sameEnds(to, edge, from, from.edges[oi]) && !from.edges[oi].goesOn;
        }
        out.wrong += edge.was ? !sameEnds(to, edge, from, *edge.was) || claims != 1 : went != 0;
        out.wrong += now + went != before;
        out.replaced += edge.was && edge.was->route != edge.route;
    }
}

inline void checkModulation(const detail::Plan& from, const detail::Plan& to, const detail::Node& n,
                            CarryMatches& out) {
    for (const std::size_t mi : n.modIn) {
        const detail::ModEdge* scanned = nullptr;
        for (const std::size_t oi : n.was->modIn)
            if (from.modEdges[oi].route == to.modEdges[mi].route) scanned = &from.modEdges[oi];
        out.wrong += to.modEdges[mi].was != scanned;
        out.modulations += scanned != nullptr;
    }
}

// `from` -> `to` in each executor's classes: the callback's (-1), the
// renderer's (0), what it ran into both where it hands on (-1 from 0), the
// live region's (1).
inline void check(detail::Plan& from, detail::Plan& to, CarryMatches& out) {
    using detail::Edge;
    using detail::Node;
    for (const auto& [toClass, fromClass] :
         {std::pair{-1, -1}, std::pair{0, 0}, std::pair{-1, 0}, std::pair{1, 1}}) {
        detail::matchPlans(from, to, static_cast<NodeClass>(toClass),
                           static_cast<NodeClass>(fromClass));
        for (Node& n : to.nodes) {
            if (toClass >= 0 && n.live != (toClass == 1)) continue;
            Node* scanned = nullptr;
            for (Node& old : from.nodes)
                if (old.id == n.id) {
                    if (fromClass < 0 || old.live == (fromClass == 1)) scanned = &old;
                    break;
                }
            out.wrong += n.was != scanned;
            checkMoved(from, n, fromClass, out);
            if (!scanned) continue;
            ++out.nodes;
            out.live += n.live && (toClass == 1 || toClass != fromClass);
            checkTakes(n, out);
            checkSends(from, to, n, out);
            checkModulation(from, to, n, out);
            for (std::size_t ei : n.in) {
                const Edge& edge = to.edges[ei];
                const bool goesOn = edge.brings >= Edge::Brings::Otherwise;
                constexpr auto kNone = std::numeric_limits<std::size_t>::max();
                std::size_t audio = kNone, send = kNone;
                for (std::size_t oi : scanned->in) {
                    const Edge& previous = from.edges[oi];
                    if (edge.route != previous.route || edge.tap != previous.tap ||
                        (edge.stage >= 0) != (previous.stage >= 0) ||
                        to.nodes[edge.from].id != from.nodes[previous.from].id)
                        continue;
                    if (edge.stage >= 0 &&
                        n.chain[static_cast<std::size_t>(edge.stage)].fx !=
                            scanned->chain[static_cast<std::size_t>(previous.stage)].fx) {
                        ++out.otherFx;
                        continue;
                    }
                    audio = oi;
                    break;
                }
                out.edges += audio != kNone;
                if (!edge.midi) {
                    out.wrong +=
                        goesOn != (audio != kNone) || (goesOn && edge.was != &from.edges[audio]);
                    continue;
                }
                for (std::size_t oi : scanned->in)
                    if (sameSend(to, edge, from, from.edges[oi])) {
                        send = oi;
                        break;
                    }
                const bool alike = edge.brings == Edge::Brings::Alike;
                out.wrong += alike != (send != kNone) || (alike && edge.was != &from.edges[send]);
                out.sends += send != kNone;
            }
        }
    }
    // What the launch queue acknowledges is looked up the other way, from `from`.
    for (const Node& old : from.nodes) {
        const Node* scanned = nullptr;
        for (const Node& n : to.nodes)
            if (n.id == old.id) {
                scanned = &n;
                break;
            }
        out.wrong += detail::findNode(std::as_const(to), old.id) != scanned;
    }
}
}  // namespace supple::engine::carry_test
