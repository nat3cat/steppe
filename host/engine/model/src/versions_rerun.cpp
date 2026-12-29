// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "versions_rerun.h"

#include "replayed_chains.h"
#include "replayed_places.h"
#include "replayed_values.h"
#include "replayed_warps.h"
#include "step_result.h"
#include "version_objects.h"

#include <algorithm>
#include <iterator>
#include <optional>
#include <utility>

namespace supple::model {

RecordedTxn::RecordedTxn(std::vector<Invocation> invocations)
    : size(invocations.size()), minor(size ? invocations.front().minor : std::nullopt) {
    at = [all = std::move(invocations)](std::size_t k, const Created&) {
        return Result<Invocation>(all.at(k));
    };
}

// Runs a step's commands on `state`, where its branch's objects have other `names`. An error is why
// the step does not apply. `there` is what they made on the branch (StepNames).
Result<VersionStore::Rerun> VersionStore::rerun(const Version& v, const Session& state,
                                                std::uint64_t id, const Run& run,
                                                const std::map<Id, Id>& from, const Left& left,
                                                const std::vector<MadeObject>* there) const {
    std::map<Id, Id> remap = from;
    Replayed result{state, {}, {}};
    std::vector<Invocation> invocations;
    const Session& before = *previous(v)->session;
    const auto& recorded = v.txn.invocations;
    Left less = left;  // with what is found to be about what is gone
    // A merge may have passed over a command for a copy that its target never had. Here it is.
    std::set<std::size_t> again;
    for (std::size_t k = 0; k < recorded.size(); ++k)
        if (recorded[k].passed && std::ranges::any_of(idsIn(recorded[k].args), [&](Id used) {
                return isAbsent(used) && entryInfo(state, named(used, remap)).exists;
            }))
            again.insert(k);
    const auto passed = [&](std::size_t k) { return recorded[k].passed && !again.contains(k); };
    const auto runs = [&](std::size_t k) { return !passed(k) && !less.calls.contains(k); };
    const auto resolved = [&](std::size_t k) {
        Invocation i = recorded.at(k);
        if (const auto args = less.args.find(k); args != less.args.end()) i.args = args->second;
        if (const auto some = less.values.find(k); some != less.values.end())
            for (const std::string& name : some->second) i.args.asObject().erase(name);
        i.passed = !runs(k);
        i.extra.clear();
        const json::Value* schema = run.shapes ? run.shapes(i.command).args : nullptr;
        if (schema) i.args = remapIds(i.args, *schema, remap);
        return i;
    };
    std::optional<int> oldest;
    for (const Invocation& i : recorded)
        if (i.minor && (!oldest || *i.minor < *oldest)) oldest = i.minor;
    const bool older = !valuesAsNow(oldest);
    const bool idle = older && editedNothing(before, v);
    // The commands before the k-th that are not run stay in the record: they say which edits the
    // step stands for.
    const auto passOver = [&](std::size_t k) {
        while (invocations.size() < k) invocations.push_back(resolved(invocations.size()));
    };
    const auto lacking = [&](const Invocation& call) {
        std::string which;
        for (const Id used : idsIn(call.args))
            if (isAbsent(named(used, remap))) which += (which.empty() ? "" : ", ") + used.str();
        return Error("branch.replay", call.command + " uses " + which + std::string(kNotCopied));
    };
    // What was one transaction is one again: a batch may do in several commands what the rules
    // of the session allow only together. A step that was joined from several has several.
    StepNames called(v, before, state, id, there, remap);
    const auto isGone = [&](Id object) {
        const Id here = named(object, remap);
        return (*less.dead)(object) &&
               (isAbsent(here) || (!entryInfo(result.session, here).exists &&
                                   std::ranges::find(v.created, object) == v.created.end()));
    };
    // A command about what is gone is left out, and so is one about what that made.
    const auto leaveGone = [&](std::size_t k, bool alone) -> Status {
        const json::Value* schema = run.shapes ? run.shapes(recorded[k].command).args : nullptr;
        if (runs(k) && schema) {
            const auto given = less.args.find(k);
            const json::Value& args = given == less.args.end() ? recorded[k].args : given->second;
            auto rest = withoutGone(args, *schema, isGone);
            if (!rest)
                less.calls.insert(k);
            else if (!(*rest == args))
                less.args[k] = std::move(*rest);
        }
        return less.calls.contains(k) ? called.leave(k, alone, *less.dead) : okStatus();
    };
    std::size_t open = 0;
    for (std::size_t k = 0; k < recorded.size(); ++k) open += runs(k);
    bool taken = false;
    for (std::size_t first = 0, last = 0; !idle && first < recorded.size(); first = last) {
        std::vector<std::size_t> calls;
        for (last = first; last == first || (last < recorded.size() && recorded[last].joined);
             ++last) {
            if (less.dead && !passed(last)) SUPPLE_TRY(leaveGone(last, open < 2));
            if (runs(last)) calls.push_back(last);
        }
        if (calls.empty()) continue;
        RecordedTxn txn;
        txn.size = calls.size();
        txn.minor = recorded[first].minor;
        txn.from = &before;
        txn.to = v.session.get();
        txn.home = less.asked && less.asked->home;
        txn.original = [&remap](Id here) {
            const auto renamed =
                std::ranges::find(remap, here, &std::map<Id, Id>::value_type::second);
            return renamed == remap.end() ? here : renamed->first;
        };
        txn.at = [&](std::size_t k, const Created& created) -> Result<Invocation> {
            SUPPLE_TRY(called.next(created, calls.at(k)));
            passOver(calls.at(k));
            Invocation& call = invocations.emplace_back(resolved(calls[k]));
            if (std::ranges::any_of(idsIn(call.args), isAbsent)) return lacking(recorded[calls[k]]);
            return call;
        };
        txn.made = [&](const Created& created) { return called.made(created); };
        txn.makes = [&](const Created& created, Kind kind) -> std::optional<bool> {
            const auto known = run.made.find(v.id);
            const auto* by = known != run.made.end() && known->second ? &*known->second : nullptr;
            if (const auto sure = called.makes(created, kind, by)) return sure;
            if (!less.asked) return std::nullopt;
            less.asked->any = true;
            if (!less.asked->next) return std::nullopt;
            const auto next = called.made(created);
            return !next.empty() && next.front().kind == kind;
        };
        txn.found = [&](const Created& created, Id here) { called.found(created, here); };
        txn.namedLater = [&](Id object) {
            return std::any_of(recorded.begin() + static_cast<std::ptrdiff_t>(invocations.size()),
                               recorded.end(),
                               [&](const Invocation& i) { return names(i.args, object.str()); });
        };
        auto next = run.replay(result.session, txn, id);
        if (!next && next.error().code == kTakeResult) {
            taken = true;
            break;
        }
        if (!next) {
            if (less.failed && !invocations.empty()) *less.failed = invocations.size() - 1;
            return std::move(next).error();
        }
        SUPPLE_TRY(called.end(next->created));
        result.changes = coalesce(result.changes, next->changes);
        result.session = std::move(next->session);
    }
    if (taken) {
        remap = from;
        auto whole = resultOf(v, before, state, id, remap, run.moduleSize, less.dead);
        if (!whole) return std::move(whole).error();
        result = std::move(*whole);
        invocations.clear();
    } else if (!idle) {
        SUPPLE_TRY(called.finish(result.session));
        result.created = called.created();
    }
    passOver(recorded.size());
    if (result.session.version != id) {  // none of it was run
        auto same = EditTxn(state, id).commit();
        if (!same) return std::move(same).error();
        result.session = std::move(*same);
    }
    if (older && !taken) {
        const ReplayedStep at{before, *v.session, state, remap, oldest};
        SUPPLE_TRY(keepWarps(at, result));
        SUPPLE_TRY(keepValues(at, result));
        SUPPLE_TRY(keepPlaces(at, result));
    }
    Rerun out;
    out.taken = taken;
    out.objects = called.objects();
    if (less.dead && !taken) out.gone = {.calls = less.calls, .args = less.args};
    Version& made = out.made;
    made.id = id;
    made.txn = v.txn;
    nameEdits(versions_, v, invocations);
    if (!invocations.empty()) invocations.front().extra = std::move(result.created.of);
    made.txn.invocations = std::move(invocations);
    made.txn.coalesceKey.clear();  // a later edit never folds into a merged step
    made.squashedSteps = v.squashedSteps;
    for (const auto& [object, fields] : v.squashedFields)
        made.squashedFields[named(object, remap)] = fields;
    made.replayOf = v.id;
    made.changes = std::move(result.changes);
    made.created = std::move(result.created);
    made.session = std::make_shared<const Session>(std::move(result.session));
    // It is run again when this branch is merged, and the one it is from may be gone by then.
    keepNamedStates(made, made.txn.invocations, *v.session);
    made.mergeRemap = std::move(remap);
    return out;
}

namespace {
// What was done to `from`: the state it became, and the objects that differ.
struct Done {
    const Session& after;
    const std::vector<Change>& changes;
};

std::map<Id, Id> reversed(const std::map<Id, Id>& names) {
    std::map<Id, Id> out;
    for (const auto& [a, b] : names) out.emplace(b, a);
    return out;
}

// Whether both came to the same from one state. `names`: what the objects of `a` are called in `b`.
bool same(const Done& a, const Done& b, const std::map<Id, Id>& names) {
    std::set<Id> objects;
    for (const Change& c : a.changes) objects.insert(c.id);
    const auto back = reversed(names);
    for (const Change& c : b.changes) objects.insert(named(c.id, back));
    return std::ranges::all_of(objects, [&](Id id) {
        return withTargetIds(a.after, id, names) == objectJson(b.after, named(id, names));
    });
}

// The fields of an object that a step changed, with those that it changed and put back.
std::set<std::string> fieldsOf(const Version& v, const Session& before, Id id) {
    auto fields = changedFields(before, *v.session, id);
    if (const auto more = v.squashedFields.find(id); more != v.squashedFields.end())
        fields.insert(more->second.begin(), more->second.end());
    return fields;
}

// What a step changed on `state` of a merge's target that it left alone on its branch.
std::map<Id, std::set<std::string>> reachedFurther(const Version& v, const Session& before,
                                                   const Session& state, const Version& made) {
    std::map<Id, std::set<std::string>> out;
    const auto back = reversed(made.mergeRemap);
    for (const Change& c : made.changes) {
        if (c.op == Change::Op::Add) continue;
        auto here = changedFields(state, *made.session, c.id);
        if (here.empty()) continue;
        for (const auto& field : fieldsOf(v, before, named(c.id, back))) here.erase(field);
        if (!here.empty()) out.emplace(c.id, std::move(here));
    }
    for (auto& [id, fields] : movedFurther(before, v, state, made)) out[id].merge(fields);
    return out;
}

// The object whose values a command sets: the first that it has to name, the project if none. None
// when it is there neither `before` the step nor `after` it.
std::optional<Id> objectOf(const json::Value& args, const json::Value* schema,
                           const Session& before, const Session& after) {
    const json::Value* required = schema ? schema->find("required") : nullptr;
    bool some = false;
    if (required && required->isArray())
        for (const auto& name : required->asArray()) {
            const json::Value* value = args.find(name.asString());
            if (!value || !value->isString()) continue;
            const auto id = Id::parse(value->asString());
            if (id && (entryInfo(before, *id).exists || entryInfo(after, *id).exists)) return id;
            some = true;
        }
    return some ? std::nullopt : std::optional(kProject);
}

// The objects of a step that have what they are from others: that may be otherwise here.
std::set<Id> copiesIn(const std::vector<MadeObject>& made) {
    std::set<Id> out;
    for (const MadeObject& one : made)
        if (one.of) out.insert(one.id);
    return out;
}

// Whether a step that was joined from several sets later what an object that it created may have
// got by itself: that may be otherwise here.
bool setsWhatItMade(const Version& v, const CommandShapes& shapes, const Session& before,
                    const std::set<Id>& copies) {
    const auto& calls = v.txn.invocations;
    if (calls.empty()) return false;
    const auto later =
        std::ranges::find(calls.begin() + 1, calls.end(), false, &Invocation::joined);
    return std::any_of(later, calls.end(), [&](const Invocation& call) {
        const CommandShape shape = shapes ? shapes(call.command) : CommandShape{};
        const Id object = objectOf(call.args, shape.args, before, *v.session).value_or(kProject);
        return !entryInfo(before, object).exists &&
               std::ranges::any_of(shape.values, [&](const std::string_view value) {
                   const std::string name(value);
                   return (copies.contains(object) || chosenWhereMade(name)) &&
                          call.args.find(name);
               });
    });
}
}  // namespace

// What the commands of `v` name that was so on its branch already. That is known by running them
// there without it: the branch gets the same, also in what follows from a value and lies elsewhere.
VersionStore::Left VersionStore::leftOut(const Version& v, const Run& run) const {
    const Session& before = *previous(v)->session;
    const auto& calls = v.txn.invocations;
    const bool nothingDone = std::ranges::all_of(
        v.changes, [&](const Change& c) { return fieldsOf(v, before, c.id).empty(); });
    struct Named {
        std::size_t call;
        std::string value;  // empty: the whole command
    };
    std::vector<Named> maybe;
    std::map<std::size_t, std::size_t> given;  // how many values a command names
    std::map<Id, std::set<std::string>> changed;
    Left none;
    const auto* there = calls.size() > 1 ? madeThere(v, run) : nullptr;
    const auto copies = there ? copiesIn(*there) : std::set<Id>();
    for (std::size_t k = 0; k < calls.size(); ++k) {
        if (calls[k].passed) continue;
        const CommandShape shape = run.shapes ? run.shapes(calls[k].command) : CommandShape{};
        if (shape.whole) {
            if (!calls[k].moved && (nothingDone || calls.size() > 1)) maybe.push_back({k, {}});
            continue;
        }
        if (shape.values.empty()) {
            none.sure = false;
            continue;
        }
        const auto object = objectOf(calls[k].args, shape.args, before, *v.session);
        if (!object) continue;
        const bool created = !entryInfo(before, *object).exists;
        const auto [fields, fresh] = changed.try_emplace(*object);
        if (fresh && !created) fields->second = fieldsOf(v, before, *object);
        for (const std::string_view value : shape.values) {
            const std::string name(value);
            if (!calls[k].args.find(name)) continue;
            ++given[k];
            if (created ? copies.contains(*object) || chosenWhereMade(name)
                        : !fields->second.contains(name))
                maybe.push_back({k, name});
        }
    }
    const auto leaving = [&](const std::vector<Named>& some) {
        Left left = none;
        for (const Named& n : some)
            if (n.value.empty())
                left.calls.insert(n.call);
            else
                left.values[n.call].insert(n.value);
        for (const auto& [k, values] : given)  // a command that has nothing left to say
            if (const auto of = left.values.find(k);
                of != left.values.end() && of->second.size() == values) {
                left.values.erase(of);
                left.calls.insert(k);
            }
        return left;
    };
    if (maybe.empty()) return none;
    if (nothingDone && none.sure) return leaving(maybe);

    const auto without = [&](const std::vector<Named>& some) {
        const auto undo = run.attempt ? run.attempt() : std::function<void()>();
        auto made = rerun(v, before, v.id, run, {}, leaving(some), nullptr);
        if (undo) undo();
        return made && !made->taken ? std::optional(std::move(made->made)) : std::nullopt;
    };
    std::optional<Version> now;  // what the whole step comes to, where it is not what it was
    const auto idle = [&](const std::vector<Named>& some) {
        const auto made = without(some);
        if (!made) return false;
        const Done done{*made->session, made->changes};
        if (now)
            return now->created == made->created && same({*now->session, now->changes}, done, {});
        return same({*v.session, v.changes}, done, made->mergeRemap);
    };
    if (idle(maybe)) return leaving(maybe);
    // An older build's commands may have done something else, and what they used may be gone.
    if (!idle({})) {
        none.sure = false;
        if (!(now = without({})) || idle(maybe)) return now ? leaving(maybe) : none;
    }
    // One of them did something after all: by halves, as often as it is worth it.
    std::size_t tries = std::clamp<std::size_t>(2000 / calls.size(), 2, 32);
    std::vector<Named> left;
    const std::function<void(std::span<const Named>)> leave = [&](std::span<const Named> some) {
        if (tries == 0) {
            none.sure = false;
            return;
        }
        --tries;
        std::vector<Named> more = left;
        more.insert(more.end(), some.begin(), some.end());
        if (idle(more)) {
            left = std::move(more);
        } else if (some.size() > 1) {
            leave(some.first(some.size() / 2));
            leave(some.subspan(some.size() / 2));
        }
    };
    if (maybe.size() > 1) {
        const std::span<const Named> all(maybe);
        leave(all.first(all.size() / 2));
        leave(all.subspan(all.size() / 2));
    }
    return leaving(left);
}

// What the step made where it was done, known by running it there again. None: it comes to
// something else there by now.
const std::vector<MadeObject>* VersionStore::madeThere(const Version& v, const Run& run) const {
    const auto [found, fresh] = run.made.try_emplace(v.id);
    if (fresh) {
        const auto undo = run.attempt ? run.attempt() : std::function<void()>();
        std::optional<std::vector<MadeObject>> made;
        // On the same state a command does the same by itself, unless an older build did otherwise
        // or a merge made it do as on another branch.
        for (Left::Asked asked : {Left::Asked{.home = true}, {}, {.next = true}}) {
            Left whole;
            whole.asked = &asked;
            auto again = rerun(v, *previous(v)->session, v.id, run, {}, whole, nullptr);
            if (undo) undo();
            const bool ran = again && !again->taken;
            const bool right =
                ran && (!asked.any ||
                        same({*v.session, v.changes}, {*again->made.session, again->made.changes},
                             again->made.mergeRemap));
            if (ran && (right || !made)) made = std::move(again->objects);
            if (right || !asked.any) break;
        }
        found->second = std::move(made);
    }
    return found->second ? &*found->second : nullptr;
}

// Runs a step where a command may find more to copy than on its branch, or less, or a lane that it
// made there.
Result<VersionStore::Rerun> VersionStore::rerunCopies(const Version& v, const Session& state,
                                                      std::uint64_t id, const Run& run,
                                                      const std::map<Id, Id>& names,
                                                      const Left& left) const {
    const auto undo = run.attempt ? run.attempt() : std::function<void()>();
    const auto copies = [](const std::vector<MadeObject>& made) {
        return std::ranges::any_of(made, [](const MadeObject& one) { return one.of.has_value(); });
    };
    std::optional<Result<Rerun>> made;
    if (madeBy(v) == v.created) {  // else the order says nothing
        Left::Asked asked;
        Left first = left;
        first.asked = &asked;
        made = rerun(v, state, id, run, names, first, nullptr);
        if (asked.any && madeThere(v, run)) {
            if (undo) undo();
            made = rerun(v, state, id, run, names, left, nullptr);
        }
        if (*made && ((*made)->taken || !copies((*made)->objects))) return *std::move(made);
    }
    const auto* there = madeThere(v, run);
    const auto lanes = [](const MadeObject& one) { return one.id.kind == Kind::Envelope; };
    if (made && (!there || (*made ? (*made)->objects == *there
                                  : !copies(*there) && std::ranges::none_of(*there, lanes))))
        return *std::move(made);
    if (!there)
        return Error("branch.replay", "what the step copied on its branch is not known any more");
    if (undo) undo();
    return rerun(v, state, id, run, names, left, there);
}

// Runs a step about objects that the target has removed and its branch by now too (`dead`): only
// what is about others. What the rest did beside removing them is done as it was on the branch.
Result<VersionStore::Rerun> VersionStore::rerunAgreed(const Version& v, const Session& state,
                                                      std::uint64_t id, const Run& run,
                                                      const std::map<Id, Id>& names,
                                                      const Left& left, const IsGone& dead) const {
    const Session& before = *previous(v)->session;
    const auto& calls = v.txn.invocations;
    const auto undo = run.attempt ? run.attempt() : std::function<void()>();
    const auto* there = v.created.empty() ? nullptr : madeThere(v, run);
    // What the step does on its branch without some of its commands.
    struct Without {
        std::shared_ptr<const Session> session;
        std::map<Id, Id> names;
        std::vector<Id> objects;  // that it changes there, or the whole step
    };
    const auto without = [&](const Left& some) -> Result<Without> {
        Without out{previous(v)->session, {}, {}};
        for (const Change& c : v.changes) out.objects.push_back(c.id);
        bool any = false;
        for (std::size_t k = 0; k < calls.size(); ++k)
            any |= !calls[k].passed && !some.calls.contains(k);
        if (!any) {
            for (const Id made : madeBy(v)) out.names[made] = absent(made.kind);
            return out;
        }
        auto made = rerun(v, before, v.id, run, {}, some, there);
        if (undo) undo();
        if (!made) return std::move(made).error();
        out.session = made->made.session;
        out.names = made->made.mergeRemap;
        for (const Change& c : made->made.changes)
            if (const auto name =
                    std::ranges::find(out.names, c.id, [](const auto& n) { return n.second; });
                name == out.names.end())
                out.objects.push_back(c.id);
        std::ranges::sort(out.objects);
        out.objects.erase(std::ranges::unique(out.objects).begin(), out.objects.end());
        return out;
    };
    std::size_t failed = 0;
    Left less = left;
    less.dead = &dead;
    less.failed = &failed;
    for (;;) {
        if (undo) undo();
        failed = calls.size();
        auto made = rerun(v, state, id, run, names, less, there);
        if (!made) {
            // A command may also say where it is what it removes, such as a chord by its beat.
            Left some{.calls = less.calls, .values = left.values, .dead = &dead};
            if (failed == calls.size() || !some.calls.insert(failed).second) return made;
            const auto rest = without(some);
            const auto gone = [&](Id object) {
                return !entryInfo(*v.session, object).exists && dead(object) &&
                       entryInfo(*rest->session, named(object, rest->names)).exists &&
                       !entryInfo(state, named(object, names)).exists;
            };
            if (!rest || std::ranges::none_of(rest->objects, gone)) return made;
            less.calls.insert(failed);
            continue;
        }
        if (made->gone.calls.empty() && made->gone.args.empty()) return made;
        Left some = made->gone;
        some.values = left.values;
        some.dead = &dead;
        const auto rest = without(some);
        if (!rest) return rest.error();
        const auto more = lacking({*rest->session, *v.session, rest->names, rest->objects, dead},
                                  *made->made.session, made->made.mergeRemap);
        if (!more) return more.error();
        if (more->empty()) return made;
        SUPPLE_TRY(doRest(made->made, *more));
        // A merge further on finds the same again, by what the step was.
        for (std::size_t k = 0; k < calls.size(); ++k) {
            if (!made->gone.calls.contains(k) && !made->gone.args.contains(k)) continue;
            Invocation& call = made->made.txn.invocations.at(k);
            call.passed = calls[k].passed;
            call.args = calls[k].args;
            if (const auto* schema = run.shapes ? run.shapes(call.command).args : nullptr)
                call.args = remapIds(call.args, *schema, made->made.mergeRemap);
        }
        return made;
    }
}

// As a merge does it: without what the step names that was so on its branch already, if that would
// change more of the target than the step did there.
Result<VersionStore::Rerun> VersionStore::rerunStep(const Version& v, const Session& state,
                                                    std::uint64_t id, const Run& run,
                                                    const std::map<Id, Id>& names,
                                                    const IsGone& dead) const {
    const Session& before = *previous(v)->session;
    const auto undo = run.attempt ? run.attempt() : std::function<void()>();
    const auto gone = [&](Id object) {
        return dead(object) && !entryInfo(state, named(object, names)).exists;
    };
    // What it made may be gone by now too and still be what others were made from.
    if (madeBy(v).empty() && std::ranges::any_of(v.changes, [&](const Change& c) {
            return c.op != Change::Op::Add && gone(c.id);
        })) {
        // Often there is nothing else to it.
        std::vector<Id> objects;
        for (const Change& c : v.changes) objects.push_back(c.id);
        if (const auto rest =
                lacking({before, *v.session, {}, std::move(objects), dead}, state, names);
            rest && rest->empty()) {
            Left all;
            all.dead = &dead;
            for (std::size_t k = 0; k < v.txn.invocations.size(); ++k) all.calls.insert(k);
            return rerun(v, state, id, run, names, all, nullptr);
        }
    }
    const auto again = [&](const Left& left) {
        auto made = rerunCopies(v, state, id, run, names, left);
        if (!made)
            if (auto agreed = rerunAgreed(v, state, id, run, names, left, dead))
                made = std::move(agreed);
        if (made && !made->taken) made->further = reachedFurther(v, before, state, made->made);
        return made;
    };
    auto made = again({});
    if (made && made->further.empty() &&
        !setsWhatItMade(v, run.shapes, before, copiesIn(made->objects)))
        return made;
    const Left left = leftOut(v, run);
    if (!left.nothing()) {
        if (undo) undo();
        made = again(left);
    }
    if (made) made->sure = left.sure;
    return made;
}
}  // namespace supple::model
