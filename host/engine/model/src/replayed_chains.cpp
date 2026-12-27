// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "replayed_chains.h"

#include <algorithm>
#include <iterator>
#include <map>
#include <set>
#include <vector>

#include "supple/model/session_edits.h"
#include "version_objects.h"

namespace supple::model {
namespace {

using Chain = std::vector<Id>;

const Chain* chainAt(const Session& s, const FxChain& at) {
    if (const Track* track = s.tracks.find(at.owner))
        return at.input ? &track->inputChain : &track->chain;
    if (const Take* take = at.input ? nullptr : s.takes.find(at.owner)) return &take->chain;
    return nullptr;
}

std::ptrdiff_t placeIn(const Chain& chain, Id fx) {
    return std::ranges::find(chain, fx) - chain.begin();
}
bool has(const Chain& chain, Id fx) { return placeIn(chain, fx) < std::ssize(chain); }

Chain only(const Chain& chain, const auto& which) {
    Chain out;
    std::ranges::copy_if(chain, std::back_inserter(out), which);
    return out;
}

// What a step put into a chain or moved in it: all but the most that kept their order. Of two that
// changed places the one that a command names was moved.
std::set<Id> placed(const Chain& was, const Chain& is, const Version& step) {
    const auto weight = [&](Id fx) {
        return std::ranges::any_of(step.txn.invocations,
                                   [&](const auto& call) { return names(call.args, fx.str()); })
                   ? is.size()
                   : is.size() + 1;
    };
    // The heaviest run that ends with each, and what comes before it there.
    std::vector<std::size_t> most(is.size()), before(is.size(), is.size());
    std::size_t last = is.size();
    for (std::size_t k = 0; k < is.size(); ++k) {
        if (!has(was, is[k])) continue;
        for (std::size_t j = 0; j < k; ++j)
            if (most[j] > most[k] && placeIn(was, is[j]) < placeIn(was, is[k])) {
                most[k] = most[j];
                before[k] = j;
            }
        most[k] += weight(is[k]);
        if (last == is.size() || most[k] > most[last]) last = k;
    }
    std::set<Id> out(is.begin(), is.end());
    for (; last < is.size(); last = before[last]) out.erase(is[last]);
    return out;
}

// As placed(), and those that lay there already when a merge ran the step on this branch.
std::set<Id> putInto(const Chain& was, const Chain& is, const Version& step) {
    std::set<Id> out = placed(was, is, step);
    for (const Invocation& call : step.txn.invocations)
        if (call.moved && !call.passed)
            std::ranges::copy_if(is, std::inserter(out, out.end()),
                                 [&](Id fx) { return names(call.args, fx.str()); });
    return out;
}

// `here` with each of `fx` between those that it is between `there`, where it isn't already.
Chain ordered(Chain here, const Chain& there, std::set<Id> fx) {
    for (const Id one : there) {
        if (!fx.erase(one) || !has(here, one)) continue;
        const auto at = placeIn(there, one);
        std::ptrdiff_t after = -1, before = std::ssize(here);  // the nearest places of the others
        for (std::ptrdiff_t k = 0; k < std::ssize(here); ++k) {
            const auto other = placeIn(there, here[k]);
            if (other == std::ssize(there) || other == at || fx.contains(here[k])) continue;
            if (other < at)
                after = k;
            else
                before = std::min(before, k);
        }
        const auto now = placeIn(here, one);
        if (after < now && now < before) continue;
        const auto to = after >= 0 ? after + 1 : before;
        here.erase(here.begin() + now);
        here.insert(here.begin() + (to > now ? to - 1 : to), one);
    }
    return here;
}

// The chain `at` as `line` begins, with what its later common steps did to it and without the
// others.
std::optional<Chain> orderOn(std::span<const PathStep> line, const FxChain& at) {
    const Chain* first = chainAt(*line.front().step.session, at);
    if (!first) return {};
    Chain out = *first;
    for (const PathStep& step : line.subspan(1)) {
        const Chain *was = chainAt(step.before, at), *is = chainAt(*step.step.session, at);
        if (!step.common || !was || !is || *was == *is) continue;
        const auto fx = placed(*was, *is, step.step);
        for (const Id one : fx)
            if (!has(out, one)) out.push_back(one);
        out = ordered(std::move(out), *is, fx);
    }
    return out;
}

}  // namespace

Status keepOrder(std::span<const PathStep> line, const std::map<Id, Id>& later,
                 const Session& state, Version& made) {
    const auto& [before, step, common] = line.front();
    const auto here = [&](const auto& all) {
        Chain out;
        for (const Id fx : all) {
            const auto found = later.find(fx);
            out.push_back(found == later.end() ? named(fx, made.mergeRemap) : found->second);
        }
        return out;
    };
    std::vector<std::pair<FxChain, Chain>> changed;
    for (const Change& c : step.changes) {
        if (c.op != Change::Op::Update) continue;
        for (const bool input : {false, true}) {
            const FxChain at{c.id, input}, target{named(c.id, made.mergeRemap), input};
            const Chain *was = chainAt(before, at), *is = chainAt(*step.session, at),
                        *old = chainAt(state, target), *now = chainAt(*made.session, target);
            if (!was || !is || !now) continue;
            const Chain fx = here(putInto(*was, *is, step));
            if (*was == *is && fx.empty()) continue;
            const std::set<Id> meant(fx.begin(), fx.end());
            Chain as = *now;
            if (old) {  // a number may have moved another one here
                auto further = placed(*old, *now, made);
                std::erase_if(further, [&](Id one) { return meant.contains(one); });
                as = ordered(std::move(as), *old, std::move(further));
            }
            as = ordered(std::move(as), here(*orderOn(line, at)), meant);
            // Of one that lay there already the chain is written all the same: a merge further on
            // looks at what the step has changed.
            bool already = false;
            if (old) {
                const auto moved = placed(*old, as, made);
                for (const Id one : fx) {
                    if (moved.contains(one) || !has(*old, one)) continue;
                    for (Invocation& call : made.txn.invocations)
                        if (!call.passed && names(call.args, one.str()))
                            already = call.moved = true;
                }
            }
            if (already || as != *now) changed.emplace_back(target, std::move(as));
        }
    }
    if (changed.empty()) return okStatus();
    return amend(made, [&](EditTxn& txn) -> Status {
        for (auto& [at, chain] : changed)
            if (at.owner.kind == Kind::Take)
                txn.modify<Take>(at.owner, [&](Take& take) { take.chain = std::move(chain); });
            else
                txn.modify<Track>(at.owner, [&](Track& track) {
                    (at.input ? track.inputChain : track.chain) = std::move(chain);
                });
        return okStatus();
    });
}

std::map<Id, std::set<std::string>> movedFurther(const Session& before, const Version& step,
                                                 const Session& state, const Version& made) {
    std::map<Id, std::set<std::string>> out;
    std::map<Id, Id> back;
    for (const auto& [there, here] : made.mergeRemap) back.emplace(here, there);
    for (const Change& c : made.changes) {
        if (c.op != Change::Op::Update) continue;
        for (const bool input : {false, true}) {
            const FxChain at{c.id, input}, source{named(c.id, back), input};
            const Chain *old = chainAt(state, at), *now = chainAt(*made.session, at),
                        *was = chainAt(before, source), *is = chainAt(*step.session, source);
            if (!old || !now || !was || !is || *old == *now) continue;
            const auto there = putInto(*was, *is, step);
            for (const Id fx : placed(*old, *now, made))
                if (has(*old, fx) && !there.contains(named(fx, back)))
                    out[c.id].insert(input ? "input_chain" : "chain");
        }
    }
    return out;
}

}  // namespace supple::model
