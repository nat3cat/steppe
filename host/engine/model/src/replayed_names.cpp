// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "replayed_names.h"

#include <algorithm>
#include <ranges>
#include <set>
#include <string>
#include <utility>

#include "version_objects.h"

namespace supple::model {
namespace {
constexpr std::size_t kSomeCall = SIZE_MAX;  // which is not known

Error differs(Id one, const char* how) {
    return Error("branch.replay",
                 "the step made " + std::string(kindWord(one.kind)) + " objects " + how);
}
}  // namespace

std::map<Id, Id> extrasOf(const Version& step) {
    std::map<Id, Id> out;
    for (const Invocation& i : step.txn.invocations) out.insert(i.extra.begin(), i.extra.end());
    return out;
}

std::vector<Id> madeBy(const Version& step) {
    std::vector<Id> out;
    std::ranges::copy_if(step.created, std::back_inserter(out),
                         [](Id id) { return !isAbsent(id); });
    for (const auto& [id, of] : extrasOf(step))
        if (!isAbsent(id)) out.push_back(id);
    return out;
}

StepNames::StepNames(const Version& step, const Session& before, const Session& state,
                     std::uint64_t id, const std::vector<MadeObject>* there,
                     std::map<Id, Id>& names)
    : step_(step), before_(before), state_(state), id_(id), names_(names) {
    const auto made = madeBy(step);
    by_ = there ? By::Copies : made == step.created ? By::Order : By::Kind;
    if (there) {
        waiting_ = *there;
        for (const auto& [copy, of] : extrasOf(step))
            if (isAbsent(copy)) waiting_.push_back({copy, of, kSomeCall});
    } else {
        for (const Id one : made) waiting_.push_back({one, {}, 0});
    }
}

void StepNames::lack(const MadeObject& there) {
    const auto [found, fresh] = lacked_.emplace(there.id, there.of);
    if (fresh && !isAbsent(there.id))
        names_[there.id] = lackedBy(id_, lacked_.size(), there.id.kind);
}

void StepNames::call(MadeObject there, Id here, std::optional<Id> of) {
    if (there.id != here)
        names_[there.id] = here;
    else
        names_.erase(there.id);
    rows_.push_back({std::move(there), here, of});
}

Status StepNames::name(Id here, std::optional<Id> of) {
    auto one = waiting_.end();
    const auto isThis = [&](const MadeObject& there) {
        return (there.call == call_ || there.call == kSomeCall) && there.id.kind == here.kind &&
               there.of.has_value() == of.has_value() && (!of || named(*there.of, names_) == *of);
    };
    switch (by_) {
        case By::Order:
            one = waiting_.begin();
            break;
        case By::Kind:
            // Of a kind, the later has the higher number. What was found is not made.
            for (auto it = waiting_.begin(); it != waiting_.end(); ++it)
                if (it->id.kind == here.kind && !entryInfo(before_, it->id).exists &&
                    (one == waiting_.end() || it->id.n < one->id.n))
                    one = it;
            break;
        case By::Copies:
            one = std::ranges::find_if(waiting_, isThis);
            if (one == waiting_.end() && of) {
                beside_.push_back({here, *of, call_});
                return okStatus();
            }
            break;
    }
    if (one == waiting_.end() || one->id.kind != here.kind)
        return differs(here, "here that it did not make on its branch");
    MadeObject there = *one;
    waiting_.erase(one);
    if (by_ != By::Copies) there.call = call_;
    call(std::move(there), here, of);
    return okStatus();
}

Status StepNames::name(const Created& created) {
    for (; named_ < created.size(); ++named_) {
        const auto of = created.of.find(created[named_]);
        SUPPLE_TRY(name(created[named_],
                        of == created.of.end() ? std::nullopt : std::optional(of->second)));
    }
    return okStatus();
}

// A command may also copy one thing that it chooses, such as the take that is heard. If it could
// have had the same as on the branch and took another, the copy is that one's all the same.
void StepNames::pairChosen() {
    for (auto one = waiting_.begin(); one != waiting_.end();) {
        const auto other = std::ranges::find_if(beside_, [&](const Beside& copy) {
            return one->of && one->call == call_ && copy.call == call_ &&
                   copy.here.kind == one->id.kind &&
                   entryInfo(state_, named(*one->of, names_)).exists;
        });
        if (other == beside_.end()) {
            ++one;
            continue;
        }
        call(*one, other->here, other->of);
        beside_.erase(other);
        one = waiting_.erase(one);
    }
}

// What the last command copied on the branch and not here is not here for those that follow it.
Status StepNames::ran(const Created& created) {
    SUPPLE_TRY(name(created));
    if (by_ != By::Copies) return okStatus();
    pairChosen();
    for (const MadeObject& one : waiting_)
        if (one.of && one.call <= call_) lack(one);
    return okStatus();
}

Status StepNames::next(const Created& created, std::size_t call) {
    if (begun_) SUPPLE_TRY(ran(created));
    begun_ = true;
    call_ = call;
    return okStatus();
}

Status StepNames::leave(std::size_t call, bool only, const std::function<bool(Id)>& dead) {
    if (waiting_.empty()) return okStatus();
    if (by_ != By::Copies && !only)
        return Error("branch.replay", "what each command made on the branch is not known any more");
    for (auto one = waiting_.begin(); one != waiting_.end();) {
        if (by_ == By::Copies && one->call != call) {
            ++one;
            continue;
        }
        if (!dead(one->id)) return differs(one->id, "on its branch that it does not make here");
        lack(*one);
        one = waiting_.erase(one);
    }
    left_ = true;
    return okStatus();
}

Status StepNames::end(const Created& created) {
    SUPPLE_TRY(ran(created));
    named_ = 0;
    return okStatus();
}

std::vector<Id> StepNames::made(const Created& created) {
    std::vector<Id> out;
    if (!name(created)) return out;
    for (const MadeObject& one : waiting_)
        if (by_ != By::Copies || one.call >= call_) out.push_back(one.id);
    return out;
}

std::optional<bool> StepNames::makes(const Created& created, Kind kind,
                                     const std::vector<MadeObject>* there) {
    if (!name(created)) return std::nullopt;
    // One that a merge left out made nothing.
    const auto& calls = step_.txn.invocations;
    const bool alone = std::ranges::count(calls, false, &Invocation::passed) == 1;
    if (by_ != By::Copies && !there && !(alone && !calls.at(call_).passed)) return std::nullopt;
    const auto callOf = [&](const MadeObject& one) {
        if (by_ == By::Copies) return one.call;
        if (!there) return call_;
        const auto found = std::ranges::find(*there, one.id, &MadeObject::id);
        return found == there->end() ? kSomeCall : found->call;
    };
    return std::ranges::any_of(waiting_, [&](const MadeObject& one) {
        return one.id.kind == kind && !isAbsent(one.id) && callOf(one) == call_;
    });
}

void StepNames::found(const Created& created, Id here) {
    if (!name(created)) return;
    const auto one = std::ranges::find_if(waiting_, [&](const MadeObject& there) {
        return by_ == By::Order || (there.id.kind == here.kind && !there.of &&
                                    (by_ == By::Kind || there.call == call_));
    });
    if (one == waiting_.end()) return;
    MadeObject there = *one;
    waiting_.erase(one);
    if (by_ != By::Copies) there.call = call_;
    call(std::move(there), here, {});
}

Status StepNames::finish(const Session& here) {
    const auto laneFor = [&](Id there) -> std::optional<Id> {
        const Envelope* lane = step_.session->envelopes.find(there);
        if (!lane) return {};
        const EnvTarget target{named(lane->target.object, names_), lane->target.param};
        for (const auto& e : here.envelopes)
            if (e.value->target == target) return e.id;
        return {};
    };
    for (const MadeObject& one : waiting_) {
        if (const auto lane = by_ == By::Copies ? laneFor(one.id) : std::nullopt) {
            call(one, *lane, {});
            continue;
        }
        if (by_ != By::Copies || !one.of)
            return differs(one.id, "on its branch that it does not make here");
        lack(one);
    }
    return okStatus();
}

Created StepNames::created() const {
    Created out;
    if (by_ == By::Order && !left_) {
        for (const Row& row : rows_) out.push_back(row.here);
        return out;
    }
    std::map<Id, Id> here;
    for (const Row& row : rows_) here[row.there.id] = row.here;
    for (const Id id : step_.created) {
        const auto found = here.find(id);
        out.push_back(found == here.end() ? named(id, names_) : found->second);
    }
    for (const Beside& copy : beside_) out.of.emplace(copy.here, copy.of);
    const auto extras = extrasOf(step_);
    for (const Row& row : rows_)
        if (row.of && !isAbsent(row.there.id) && extras.contains(row.there.id))
            out.of.emplace(row.here, *row.of);
    for (const auto& [there, of] : lacked_)
        if (of) out.of.emplace(named(there, names_), named(*of, names_));
    for (const auto& [there, of] : extras)
        if (isAbsent(there) && !here.contains(there))
            out.of.emplace(named(there, names_), named(of, names_));
    return out;
}

std::vector<MadeObject> StepNames::objects() const {
    std::map<Id, Id> back;
    for (const auto& [there, here] : names_) back.emplace(here, there);
    std::vector<MadeObject> out;
    for (const Row& row : rows_) {
        out.push_back(row.there);
        if (!row.of) continue;
        const auto there = back.find(*row.of);
        out.back().of = there != back.end()        ? there->second
                        : names_.contains(*row.of) ? absent(row.of->kind)
                                                   : *row.of;
    }
    return out;
}

}  // namespace supple::model
