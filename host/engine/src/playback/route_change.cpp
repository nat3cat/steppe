// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "playback/route_change.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <limits>
#include <vector>

#include "playback/plan_carry.h"
#include "rack/rack_node.h"

namespace supple::engine::detail {
namespace {

constexpr std::size_t kNone = std::numeric_limits<std::size_t>::max();

// What waits in a delay line goes on waiting in `to`. The frames of silence that this leaves before
// it: where the way has become longer.
template <class Line>
std::int64_t carryWaiting(Line& to, Line& from) SUPPLE_RT {
    if (to.length == from.length) {
        std::swap(to.buf, from.buf);
        to.pos = from.pos;
        return 0;
    }
    to.takeFrom(from);
    return std::max<std::int64_t>(to.length - from.length, 0);
}

// The edge that brought `edge`'s signal somewhere else in `from`: a strip moved into another
// folder, a send to another track. Null: none did.
Edge* elsewhere(Plan& from, const Edge& edge, NodeClass fromClass) SUPPLE_RT {
    const auto& index = from.edgesBySource;
    const auto source = [&](std::uint32_t e) SUPPLE_RT { return from.edges[e].fromId; };
    auto it = std::partition_point(index.begin(), index.end(), [&](std::uint32_t e) SUPPLE_RT {
        return source(e) < edge.fromId;
    });
    for (; it != index.end() && source(*it) == edge.fromId; ++it) {
        Edge& was = from.edges[*it];
        if (!was.midi && was.route == edge.route && was.tap == edge.tap &&
            was.encode == edge.encode && (was.stage >= 0) == (edge.stage >= 0) &&
            inClass(fromClass, from.nodes[was.to].live))
            return &was;
    }
    return nullptr;
}

// Whether the edge treats its source as its predecessor did. (Levels move on their own.)
bool bringsAlike(const Edge& edge, const Edge& was) SUPPLE_RT {
    return !(
        edge.mono != was.mono || edge.invert != was.invert || edge.encode != was.encode ||
        edge.auxOnly != was.auxOnly || edge.mapped != was.mapped ||
        (edge.mapped && !std::equal(std::begin(edge.map), std::end(edge.map), std::begin(was.map),
                                    [](const auto& a, const auto& b)
                                        SUPPLE_RT { return a[0] == b[0] && a[1] == b[1]; })) ||
        (edge.stage >= 0 && edge.muted != was.muted));
}

void restart(std::array<RestartTail, 2>& tails, double rate, std::int64_t silent) SUPPLE_RT {
    for (RestartTail& tail : tails) tail.restart(rate, true, silent);
}

// An edge that is new in a plan that plays on: what it brings has been playing, or is silent.
void begin(Plan& to, Edge& edge, Edge* was) SUPPLE_RT {
    const auto fill = [&](auto& line, bool& preserve, auto* waiting) SUPPLE_RT {
        if (!waiting) return line.length;
        preserve = true;
        return carryWaiting(line, *waiting);
    };
    restart(edge.restartTails, to.rate,
            fill(edge.delay, edge.preserveDelayOnLocate, was ? &was->delay : nullptr));
    for (Edge::AuxLink& link : edge.auxLinks) {
        MonoDelay* waiting = nullptr;
        if (was)
            for (Edge::AuxLink& other : was->auxLinks)
                if (other.from == link.from && other.to == link.to) waiting = &other.delay;
        link.restart.restart(to.rate, true, fill(link.delay, link.preserveDelayOnLocate, waiting));
    }
}

// Where an edge that is gone brought `channel` of its signal, in the node that goes on; null where
// that is gone too.
FadingStep* placeOf(Node& n, const Node& old, const Edge& was, int channel, bool link) SUPPLE_RT {
    const auto c = static_cast<std::size_t>(channel);
    const auto in = [&](std::vector<FadingStep>& steps)
                        SUPPLE_RT { return c < steps.size() ? &steps[c] : nullptr; };
    if (was.stage >= 0) {
        const Id fx = old.chain[static_cast<std::size_t>(was.stage)].fx;
        const auto st = std::find_if(n.chain.begin(), n.chain.end(),
                                     [&](const Stage& x) SUPPLE_RT { return x.fx == fx; });
        return st == n.chain.end() ? nullptr : in(st->keyGone);
    }
    if (was.rackIn >= 0) {
        if (!n.rack || !old.rack) return nullptr;
        const auto& ids = n.rack->inIds;
        const auto at = std::find(ids.begin(), ids.end(),
                                  old.rack->inIds[static_cast<std::size_t>(was.rackIn)]);
        return at == ids.end() || c > 1 ? nullptr
                                        : &n.goneIn[static_cast<std::size_t>(at - ids.begin())][c];
    }
    return link || was.rackSend ? in(n.gone) : &n.goneEncoded[c];
}

// What `was` last brought, and the new plan lacks, fades out where it went.
void end(Plan& to, Node& n, const Node& old, const Edge& was) SUPPLE_RT {
    const std::uint32_t frames = FadingStep::framesAt(to.rate);
    for (int c = 0; c < 2 && !was.auxOnly; ++c)
        if (FadingStep* step = placeOf(n, old, was, c, false))
            step->add(was.restartTails[static_cast<std::size_t>(c)].last, frames);
    for (const Edge::AuxLink& link : was.auxLinks)
        if (FadingStep* step = placeOf(n, old, was, link.to, true))
            step->add(link.restart.last, frames);
}

template <class Steps>
void carrySteps(Steps& to, const Steps& from) SUPPLE_RT {
    std::copy_n(from.begin(), std::min(to.size(), from.size()), to.begin());
}

}  // namespace

void carryInEdges(Plan& to, Node& n, Plan& from, Node* old, NodeClass fromClass) SUPPLE_RT {
    const bool ran = old ? from.ran[old->live ? 1 : 0]
                         : (inClass(fromClass, false) && from.ran[0]) ||
                               (inClass(fromClass, true) && from.ran[1]);
    if (old) {
        n.goneEncoded = old->goneEncoded;
        carrySteps(n.gone, old->gone);
        for (Stage& st : n.chain)
            for (const Stage& was : old->chain)
                if (was.fx == st.fx) carrySteps(st.keyGone, was.keyGone);
        for (std::size_t i = 0; n.rack && old->rack && i < n.goneIn.size(); ++i)
            for (std::size_t k = 0; k < old->goneIn.size(); ++k)
                if (old->rack->inIds[k] == n.rack->inIds[i]) n.goneIn[i] = old->goneIn[k];
        for (const std::size_t ei : old->in) from.edges[ei].goesOn = false;
    }
    // What faded behind the old edge fades here, or the other way round. (Where nobody was heard
    // through the strip, it faded behind that, at the device, which knows what was last.)
    const auto moveFade = [&](const Edge& edge, const Edge& was, CutTail& tail, float last)
                              SUPPLE_RT {
                                  if (edge.cutsHere == was.cutsHere) return;
                                  if (edge.cutsHere && old->heard)
                                      tail.moveHere(last, FadingStep::framesAt(to.rate));
                                  else
                                      tail.move(!edge.cutsHere && n.heard);
                              };
    for (const std::size_t ei : n.in) {
        Edge& edge = to.edges[ei];
        const std::size_t oi = old ? matchInEdge(edge, n, from, *old) : kNoEdge;
        if (oi == kNoEdge) {
            // (One from a strip that is new too starts with it.)
            if (ran && !edge.midi && !edge.preserveDelayOnLocate)
                begin(to, edge, elsewhere(from, edge, fromClass));
            continue;
        }
        Edge& was = from.edges[oi];
        was.goesOn = true;
        if (edge.midi) continue;
        edge.tails = was.tails;
        for (std::size_t c = 0; c < 2; ++c) {
            // (What the renderer brings fades by a clock of its own, CutFade.)
            if ((to.split && edge.frontier) != (from.split && was.frontier))
                edge.tails[c].changeClock(FadingStep::framesAt(to.rate));
            moveFade(edge, was, edge.tails[c], was.restartTails[c].last);
        }
        edge.restartTails = was.restartTails;
        edge.keyMark = was.keyMark;
        const bool longer = edge.delay.length != was.delay.length;
        const std::int64_t silent = carryWaiting(edge.delay, was.delay);
        edge.preserveDelayOnLocate = true;
        const bool alike = bringsAlike(edge, was);
        if (ran && (longer || !alike)) restart(edge.restartTails, to.rate, silent);
        for (Edge::AuxLink& link : edge.auxLinks) {
            const auto before = std::find_if(was.auxLinks.begin(), was.auxLinks.end(),
                                             [&](const Edge::AuxLink& x) SUPPLE_RT {
                                                 return x.from == link.from && x.to == link.to;
                                             });
            if (before == was.auxLinks.end()) {
                if (ran) link.restart.restart(to.rate, true, link.delay.length);
                continue;
            }
            link.tail = before->tail;
            moveFade(edge, was, link.tail, before->restart.last);
            link.restart = before->restart;
            const bool moves = link.delay.length != before->delay.length;
            const std::int64_t gap = carryWaiting(link.delay, before->delay);
            link.preserveDelayOnLocate = true;
            if (ran && (moves || !alike)) link.restart.restart(to.rate, true, gap);
        }
        for (const Edge::AuxLink& link : was.auxLinks)
            if (ran && std::none_of(edge.auxLinks.begin(), edge.auxLinks.end(),
                                    [&](const Edge::AuxLink& x) SUPPLE_RT {
                                        return x.from == link.from && x.to == link.to;
                                    }))
                if (FadingStep* step = placeOf(n, *old, was, link.to, true))
                    step->add(link.restart.last, FadingStep::framesAt(to.rate));
    }
    if (!old || !ran) return;
    for (const std::size_t ei : old->in)
        if (const Edge& was = from.edges[ei]; !was.goesOn && !was.midi) end(to, n, *old, was);
}

namespace {

// Whether a plug-in goes on as it played.
bool playsAlike(const Stage& a, const Stage& b) SUPPLE_RT {
    return a.fx == b.fx && a.instance == b.instance && a.takenOut == b.takenOut &&
           a.latency == b.latency && a.os == b.os && a.osPad == b.osPad &&
           std::equal(a.inPin, a.inPin + 2, b.inPin) &&
           std::equal(a.outPin, a.outPin + 2, b.outPin) && a.inMore == b.inMore &&
           a.auxOutPin == b.auxOutPin && a.keyPins == b.keyPins;
}

}  // namespace

void carryRackOuts(Plan& to, Node& n, const Plan& from, const Node& old) SUPPLE_RT {
    RackNode& now = *n.rack;
    const RackNode& was = *old.rack;
    const bool ran = from.ran[old.live ? 1 : 0];
    for (std::size_t i = 0; i < now.outIds.size(); ++i)
        for (std::size_t k = 0; k < was.outIds.size(); ++k) {
            if (now.outIds[i] != was.outIds[k]) continue;
            now.outSteps[i] = was.outSteps[k];
            // (What comes through a plug-in that is late arrives after its latency.)
            if (ran && now.outPatches[i] != was.outPatches[k])
                for (RestartTail& tail : now.outSteps[i])
                    tail.restart(to.rate, true, now.outLatencies[i]);
            break;
        }
    // A plug-in that starts again is heard behind its latency, and what follows it in the patch
    // when that gets there.
    for (PluginBinding& b : now.plugins)
        for (const PluginBinding& before : was.plugins) {
            if (b.stage < 0 || before.stage < 0) continue;
            const Stage& st = n.rackStages[static_cast<std::size_t>(b.stage)];
            const Stage& other = old.rackStages[static_cast<std::size_t>(before.stage)];
            if (st.fx != other.fx) continue;
            carrySteps(b.steps, before.steps);
            if (ran && !playsAlike(st, other))
                for (RestartTail& tail : b.steps) tail.restart(to.rate, true, latencyNow(st));
            break;
        }
}

void joinInEdges(Plan& to, Node& n, Plan& from) SUPPLE_RT {
    if (!from.ran[1]) return;
    for (const std::size_t ei : n.in) {
        Edge& edge = to.edges[ei];
        const Node* const source = findNode(from, edge.fromId);
        if (source && source->live && !edge.midi)
            begin(to, edge, elsewhere(from, edge, NodeClass::Live));
    }
}

void hearRingingIns(Plan& p, Node& n) SUPPLE_RT {
    for (const std::size_t ei : n.in)
        if (Edge& edge = p.edges[ei]; !edge.midi && !edge.cutsHere && p.nodes[edge.from].ringsOn())
            begin(p, edge, nullptr);
}

void endLeftIns(Plan& to, const Plan& from) SUPPLE_RT {
    for (const std::size_t ei : to.frontier) {
        Edge& edge = to.edges[ei];
        const Node* const source = findNode(from, edge.fromId);
        if (edge.midi || !source || !source->live) continue;
        edge.delay.clear();
        restart(edge.restartTails, to.rate, 0);
        for (Edge::AuxLink& link : edge.auxLinks) {
            link.delay.clear();
            link.restart.restart(to.rate, true);
        }
    }
}

namespace {

// The unit of `was` that runs plug-ins of the one of `chain` in [first, end), by its first stage.
std::size_t unitLike(const std::vector<Stage>& chain, std::size_t first, std::size_t end,
                     const std::vector<Stage>& was) SUPPLE_RT {
    for (std::size_t k = first; k < end; ++k)
        for (std::size_t old = 0; old < was.size(); ++old)
            if (was[old].fx == chain[k].fx)
                return was[old].group < 0 ? old : static_cast<std::size_t>(was[old].group);
    return kNone;
}

// Whether the last key of a stage is gone while it was heard: it hears itself from now on, or
// nothing.
bool losesKey(const Stage& st, const Stage& was, const Plan& from, const Node* old,
              std::size_t at) SUPPLE_RT {
    if (st.keyed || !was.keyed || !old) return false;
    const auto sounds = [](const auto& tails) SUPPLE_RT {
        return std::any_of(tails.begin(), tails.end(),
                           [](const RestartTail& tail) SUPPLE_RT { return tail.last != 0; });
    };
    return std::any_of(was.keyGone.begin(), was.keyGone.end(),
                       [](const FadingStep& step) SUPPLE_RT { return step.running(); }) ||
           std::any_of(old->in.begin(), old->in.end(), [&](std::size_t ei) SUPPLE_RT {
               const Edge& e = from.edges[ei];
               return e.stage == static_cast<int>(at) && !e.midi && sounds(e.restartTails);
           });
}

struct ChainPart {
    std::vector<Stage>& stages;
    std::vector<ChainStep>& end;
};
struct OldChainPart {
    const std::vector<Stage>& stages;
    const std::vector<ChainStep>& end;
};
template <class Part>
auto& placeAt(Part& part, std::size_t k) SUPPLE_RT {
    return k < part.stages.size() ? part.stages[k].steps : part.end;
}

// Where one of the unit [first, end) of `chain` waits longer for the others than in `was`, or no
// longer, what it held when the plan came begins, or ends, by itself: `step` starts again there.
void waitForUnit(ChainStep& step, const std::vector<Stage>& chain, std::size_t first,
                 std::size_t end, const std::vector<Stage>& was) SUPPLE_RT {
    const auto waits = [](const Stage& st) SUPPLE_RT {
        return st.branch.empty() ? 0 : st.branch.front().align.length;
    };
    for (std::size_t k = first; k < end; ++k)
        for (const Stage& before : was)
            if (before.fx == chain[k].fx && waits(before) != waits(chain[k]))
                step.tail.restartIn(waits(chain[k]));
}

// The step at a place of `to` is what came to the plug-in behind it last, less what now comes there
// last was: nothing where nothing between them has changed. What a new plug-in changes is only
// known at its first frame (Stage::arrives).
void carryChain(ChainPart to, OldChainPart from, double rate, const Plan& plan,
                const Node* keys) SUPPLE_RT {
    std::size_t fed = 0;       // the place in `from` that had what comes to `k` now
    std::int64_t silent = 0;   // the latency that has to fill before it comes
    bool otherwise = false;    // it plays in another way than before
    std::size_t unit = kNone;  // the last that does
    for (std::size_t k = 0;; k = unitEnd(to.stages, k)) {
        const bool ends = k == to.stages.size();
        const std::size_t end = ends ? k : unitEnd(to.stages, k);
        const std::size_t at = ends ? from.stages.size() : unitLike(to.stages, k, end, from.stages);
        auto& now = placeAt(to, k);
        const auto& comes = placeAt(from, fed);
        for (std::size_t c = 0; c < std::min(now.size(), comes.size()); ++c) {
            // (What an earlier plan left to do behind the same plug-in is still to do.)
            now[c] = comes[c];
            if (at == fed) continue;
            RestartTail& tail = now[c].tail;
            tail.last = at == kNone ? comes[c].raw : placeAt(from, at)[c].tail.last;
            tail.fade.set(tail.last - comes[c].raw, FadingStep::framesAt(rate));
        }
        for (ChainStep& step : now) {
            if (otherwise) {
                step.tail.restart(rate, true, silent);
                if (unit != kNone) waitForUnit(step, to.stages, unit, k, from.stages);
            } else if (silent > 0) {
                step.tail.length = FadingStep::framesAt(rate);
                step.tail.restartIn(silent);
            }
        }
        if (ends) return;
        unit = kNone;
        if (at != kNone) {
            silent = 0;
            otherwise = false;
        }
        if (at == kNone) {
            to.stages[k].arrives = true;
            silent += unitLatency(to.stages, k, end);
            continue;
        }
        to.stages[k].arrives = from.stages[at].arrives;
        fed = unitEnd(from.stages, at);
        bool alike = fed - at == end - k;
        for (std::size_t i = 0; alike && i < end - k; ++i)
            alike = playsAlike(to.stages[k + i], from.stages[at + i]) &&
                    !losesKey(to.stages[k + i], from.stages[at + i], plan, keys, at + i);
        if (alike) continue;
        otherwise = true;
        unit = k;
        silent = unitLatency(to.stages, k, end);
    }
}

}  // namespace

void carryChainSteps(Plan& to, Node& n, const Plan& from, const Node& old) SUPPLE_RT {
    if (n.rack || !from.ran[old.live ? 1 : 0]) return;
    carrySteps(n.printSteps, old.printSteps);
    if (!n.frozenAudio != !old.frozenAudio)
        for (RestartTail& tail : std::span(n.printSteps).first(n.printSteps.size() / 2))
            tail.restart(to.rate, true, n.frozenAudio ? 0 : n.latChain);
    if (!n.frozenAudio && !old.frozenAudio)
        carryChain({n.chain, n.chainEnd}, {old.chain, old.chainEnd}, to.rate, from, &old);
    if (!n.inputChain.empty() && !old.inputChain.empty())
        carryChain({n.inputChain, n.inputEnd}, {old.inputChain, old.inputEnd}, to.rate, from,
                   nullptr);
}

namespace {

// Whether the plug-in of `was` plays on in `st`. (One that was taken out starts anew.)
bool playsOn(const Stage& st, const Stage& was) SUPPLE_RT {
    return st.fx == was.fx && st.instance == was.instance && !(was.takenOut && !st.takenOut);
}

// The first stage of the unit of `was` in which one of those of `chain` in [first, end) played.
std::size_t playedIn(const std::vector<Stage>& chain, std::size_t first, std::size_t end,
                     const std::vector<Stage>& was) SUPPLE_RT {
    for (std::size_t k = first; k < end; ++k)
        for (std::size_t old = 0; old < was.size(); ++old)
            if (playsOn(chain[k], was[old])) return unitStart(was, old + 1);
    return kNone;
}

// Whether the unit at `at` has played at all: a plan can go before its first block, and what was
// new in it is new in the next one too.
bool hasPlayed(const std::vector<Stage>& was, std::size_t at) SUPPLE_RT {
    for (std::size_t k = at; k < unitEnd(was, at); ++k)
        if (was[k].lacks == 0 || was[k].enters != Stage::Enters::First) return true;
    return false;
}

// Whether a unit is the same as before, and has what it hears as long.
bool sameUnit(const std::vector<Stage>& chain, std::size_t first, std::size_t end,
              const std::vector<Stage>& was, std::size_t at) SUPPLE_RT {
    if (unitEnd(was, at) - at != end - first) return false;
    for (std::size_t k = first; k < end; ++k) {
        const Stage &st = chain[k], &os = was[at + (k - first)];
        if (!playsOn(st, os) || st.latency != os.latency || st.os != os.os || st.osPad != os.osPad)
            return false;
    }
    return true;
}

// Whether one that plays on was on the other side of that unit: what it holds of the other's work,
// or without it, would be worked on twice, or not at all.
bool passes(const std::vector<Stage>& chain, std::size_t first, std::size_t end,
            const std::vector<Stage>& was, std::size_t at) SUPPLE_RT {
    for (std::size_t k = 0; k < chain.size(); ++k) {
        if (k >= first && k < end) continue;
        for (std::size_t old = 0; old < was.size(); ++old)
            if (playsOn(chain[k], was[old]) && (k < first) != (old < at)) return true;
    }
    return false;
}

}  // namespace

void carryTakeChain(TakeChain& tc, const TakeChain& otc, bool moved, double rate) SUPPLE_RT {
    using Enters = Stage::Enters;
    auto& chain = tc.chain;
    const auto& was = otc.chain;
    // From the last one on. What comes behind it needs `needed` frames of what it plays before the
    // next block, which take it as many more as it holds back.
    std::int64_t needed = 0, behind = tc.latency;
    for (std::size_t end = chain.size(); end > 0;) {
        const std::size_t first = unitStart(chain, end), at = playedIn(chain, first, end, was);
        const std::int64_t most = needed + behind - chain[first].before;
        std::int64_t lacks = most;
        bool goesOn = false;
        if (!moved && at != kNone && sameUnit(chain, first, end, was, at) &&
            (was[at].lacks == 0 || was[at].enters == Enters::GoesOn) &&
            !passes(chain, first, end, was, at)) {
            const std::int64_t next =
                was[at].lacks + was[at].inputLatency - chain[first].inputLatency;
            goesOn = next >= needed && next <= most;
            if (goesOn) lacks = next;
        }
        for (std::size_t k = first; k < end; ++k) {
            const auto played =
                std::find_if(was.begin(), was.end(), [&](const Stage& os) SUPPLE_RT {
                    return playsOn(chain[k], os) && (os.lacks == 0 || os.enters != Enters::First);
                });
            chain[k].lacks = lacks;
            chain[k].enters = goesOn                ? Enters::GoesOn
                              : played != was.end() ? Enters::Again
                                                    : Enters::First;
        }
        needed = lacks;
        behind = chain[first].before;
        end = first;
    }
    // Where something else comes to one that plays on than would have come, there is a step. What
    // is new has nothing to step from.
    std::size_t fed = 0;     // the place that had what comes to `first` now
    bool otherwise = false;  // it is another sound
    for (std::size_t first = 0, end = 0; first < chain.size(); first = end) {
        end = unitEnd(chain, first);
        const std::size_t at = playedIn(chain, first, end, was);
        if (at == kNone || !hasPlayed(was, at)) {
            otherwise = true;
            continue;
        }
        const bool goesOn = chain[first].enters == Enters::GoesOn;
        carrySteps(chain[first].steps, was[at].steps);
        if (otherwise || at != fed || !goesOn)
            for (ChainStep& step : chain[first].steps) step.tail.restart(rate, true);
        fed = unitEnd(was, at);
        otherwise = !goesOn;
        for (std::size_t k = first; k < end && !otherwise; ++k)
            otherwise = !playsAlike(chain[k], was[at + (k - first)]);
    }
    tc.ends = otc.ends;
    if (otherwise || fed != was.size())
        for (RestartTail& tail : tc.ends) tail.restart(rate, true);
}

void carryOutputs(Plan& to, const Plan& from, NodeClass toClass, NodeClass fromClass) SUPPLE_RT {
    // The callback writes them where anything is live, else the renderer.
    if (!inClass(toClass, to.split) || !inClass(fromClass, from.split) ||
        !from.ran[from.nodes[from.mainMaster].live ? 1 : 0])
        return;
    to.outputSteps = from.outputSteps;
    for (OutputTap& o : to.outputs)
        for (const OutputTap& was : from.outputs)
            if (o.left == was.left && o.right == was.right &&
                to.nodes[o.node].id == from.nodes[was.node].id)
                o.waits = was.waits;
    const bool alike =
        std::equal(to.outputs.begin(), to.outputs.end(), from.outputs.begin(), from.outputs.end(),
                   [&](const OutputTap& a, const OutputTap& b) SUPPLE_RT {
                       return to.nodes[a.node].id == from.nodes[b.node].id && a.left == b.left &&
                              a.right == b.right;
                   });
    if (alike) return;
    std::array<float, std::tuple_size_v<decltype(to.outputSteps)>> steps{};
    const auto add = [&](const OutputTap& o, const Node& master, float sign) SUPPLE_RT {
        const auto put = [&](int c, float x) SUPPLE_RT {
            if (c >= 0 && static_cast<std::size_t>(c) < steps.size())
                steps[static_cast<std::size_t>(c)] += sign * x;
        };
        const auto [l, r] = master.played;
        put(o.left, o.right < 0 ? 0.5f * (l + r) : l);
        if (o.right >= 0) put(o.right, r);
    };
    for (const OutputTap& o : from.outputs) add(o, from.nodes[o.node], 1);
    // (A master that is new begins with what comes to it.)
    for (const OutputTap& o : to.outputs)
        if (const Node* master = findNode(from, to.nodes[o.node].id)) add(o, *master, -1);
    for (std::size_t c = 0; c < steps.size(); ++c)
        to.outputSteps[c].add(steps[c], FadingStep::framesAt(to.rate));
}

}  // namespace supple::engine::detail
