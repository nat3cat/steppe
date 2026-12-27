// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/model/versions.h"

#include "replayed_places.h"
#include "replayed_values.h"
#include "replayed_warps.h"
#include "step_result.h"
#include "version_objects.h"

#include <algorithm>
#include <functional>
#include <iterator>
#include <optional>
#include <set>
#include "supple/model/schemas.h"

namespace supple::model {

VersionStore::HeldVersions VersionStore::heldVersions(std::uint64_t head) const {
    // The source versions the target already holds: on its own first-parent
    // history, or replayed there by earlier merges (also through merges of
    // merges), each with the remap from that version's IDs to the target's.
    HeldVersions result;
    auto& [held, replayed] = result;
    for (const Version* version = &versions_.at(head); version; version = previous(*version)) {
        const Version& v = *version;
        held.try_emplace(v.id);
        std::map<Id, Id> remap = v.mergeRemap;
        for (std::uint64_t of = v.replayOf; of;) {
            const auto it = versions_.find(of);
            if (it == versions_.end()) break;
            if (held.try_emplace(of, remap).second) replayed.insert(of);
            remap = compose(it->second.mergeRemap, remap);
            // Replays copy earlier steps; never follow a link that does not
            // go back (restore() refuses them, this keeps the walk finite).
            if (it->second.replayOf >= of) break;
            of = it->second.replayOf;
        }
    }
    return result;
}

const std::map<Id, Id>* VersionStore::HeldVersions::remap(const VersionStore& store,
                                                          std::uint64_t source) const {
    // A version also counts as held when a replayed step the target holds
    // descends from it on the same lineage: that replay applied it too, even
    // if budget squashing has since combined its own step into a later one.
    if (const auto found = versions.find(source); found != versions.end()) return &found->second;
    for (auto it = versions.rbegin(); it != versions.rend(); ++it)
        if (it->first > source && replayed.count(it->first) && store.descends(it->first, source))
            return &it->second;
    return nullptr;
}

std::optional<Id> VersionStore::Correspondence::match(Id original) const {
    if (auto it = remap.find(original); it != remap.end()) return it->second;
    if (!shared) return {};
    // First-parent branches never allocate an old item number again. Keep
    // the missing status of a recording removed before the clipboard copy,
    // even if the removal has since been squashed out of undo history.
    if (original.kind == Kind::Item && original.n && original.n < shared->next[Kind::Item])
        return original;
    return entryInfo(*shared, original).exists ? std::optional(original) : std::nullopt;
}

VersionStore::Correspondence VersionStore::correspondence(std::uint64_t from) const {
    const auto current = headVersion(current_);
    if (!version(from)) return {};
    if (descends(current, from)) return {versions_.at(from).session, {}};

    Correspondence out;
    const auto destination = heldVersions(current);
    for (auto* v = version(from); v; v = previous(*v))
        if (destination.versions.contains(v->id) && !destination.replayed.contains(v->id)) {
            out.shared = v->session;
            break;
        }

    // B can hold A's objects because it merged A into B, or because A
    // merged B. Use only objects present at the replay boundary, even if
    // the map also has entries allocated on a different line of history.
    auto matchReplay = [&](std::uint64_t head, const HeldVersions& other, bool inverse) {
        if (other.replayed.empty()) return;
        for (auto* v = version(head); v && v->session != out.shared; v = previous(*v)) {
            if (const auto* ids = other.remap(*this, v->id)) {
                forEachCollection(*v->session, [&](const auto& map) {
                    for (const auto& entry : map) {
                        auto it = ids->find(entry.id);
                        const auto mapped = it == ids->end() ? entry.id : it->second;
                        auto a = entry.id, b = mapped;
                        if (inverse) std::swap(a, b);
                        if (!out.match(a)) out.remap.emplace(a, b);
                    }
                });
                return;
            }
        }
    };
    matchReplay(from, destination, false);
    matchReplay(current, heldVersions(from), true);
    return out;
}

namespace {
Conflict invalid(std::string message, std::size_t step = 0, std::uint64_t version = 0) {
    return {Conflict::Kind::Invalid, step, version, std::nullopt, std::move(message)};
}

// Where a merge applies a step: the state it was forked from, the target's, and what the earlier
// steps' objects are called there.
struct MergeTarget {
    const Session& fork;
    const Session& head;
    std::string_view branch;
    const std::map<Id, Id>& remap;
};

// What both branches did to one object: null when that does not conflict. `v` is a step of the
// source, `before` the state it changed.
std::optional<std::string> concurrentEdit(const Version& v, const Session& before, const Change& c,
                                          const MergeTarget& to, Id target) {
    const auto atFork = entryInfo(to.fork, c.id);
    if (!atFork.exists) return {};  // created on the branch itself
    const auto onTarget = entryInfo(to.head, target);
    const std::string branch(to.branch);
    if (!onTarget.exists) return " was removed on " + branch + " since the fork";
    if (target == c.id && onTarget.rev == atFork.rev) return {};  // untouched there
    const auto now = objectJson(to.head, target);
    const auto theirs = changedFields(withTargetIds(to.fork, c.id, to.remap), now);
    if (c.op == Change::Op::Remove) {
        if (theirs.empty()) return {};  // as at the fork
        return " was changed on " + branch + " since the fork";
    }
    auto mine = changedFields(before, *v.session, c.id);
    if (auto touched = v.squashedFields.find(c.id); touched != v.squashedFields.end())
        mine.insert(touched->second.begin(), touched->second.end());
    std::string both;
    for (const auto& field : mine) {
        if (structural(field) || !theirs.count(field)) continue;
        if (c.id == kProject) {  // both may have set a project field to one value
            const auto ours = objectJson(*v.session, c.id);
            const auto *x = ours.find(field), *y = now.find(field);
            if (x && y && *x == *y) continue;
        }
        both += (both.empty() ? "" : ", ") + field;
    }
    if (both.empty()) return {};
    return ": both branches changed " + both;
}

// The objects a step changed that the target also changed since the fork, in the same
// (non-structural) field, or removed; and those it removes that the target changed.
void addConcurrentEdits(std::vector<Conflict>& conflicts, std::size_t step, const Version& v,
                        const Session& before, const MergeTarget& to) {
    for (const Change& c : v.changes) {
        if (c.op == Change::Op::Add) continue;
        const auto found = to.remap.find(c.id);
        const Id target = found == to.remap.end() ? c.id : found->second;
        if (auto why = concurrentEdit(v, before, c, to, target))
            conflicts.push_back(
                {Conflict::Kind::ConcurrentEdit, step, v.id, target, target.str() + *why});
    }
}
}  // namespace

RecordedTxn::RecordedTxn(std::vector<Invocation> invocations)
    : size(invocations.size()), minor(size ? invocations.front().minor : std::nullopt) {
    at = [all = std::move(invocations)](std::size_t k, const std::vector<Id>&) {
        return Result<Invocation>(all.at(k));
    };
}

namespace {
void call(std::map<Id, Id>& remap, Id original, Id here) {
    if (original != here)
        remap[original] = here;
    else
        remap.erase(original);
}

// Whether a command's arguments name an object.
bool names(const json::Value& args, const std::string& id) {
    if (args.isString()) return args.asString() == id;
    if (args.isArray())
        return std::ranges::any_of(args.asArray(), [&](const auto& v) { return names(v, id); });
    if (!args.isObject()) return false;
    return std::ranges::any_of(args.asObject(), [&](const auto& member) {
        return member.key == id || names(member.value, id);
    });
}
}  // namespace

// Runs one step's commands on `state`. `remap` follows what the source's objects are called on the
// target. An error is why the step does not apply.
Result<Version> VersionStore::replayStep(const Version& v, const Session& state, std::uint64_t id,
                                         const Replayer& replay, const ArgSchemas& schemas,
                                         std::map<Id, Id>& remap) const {
    Replayed result{state, {}, {}};
    std::vector<Invocation> invocations;
    const Session& before = *previous(v)->session;
    const auto& recorded = v.txn.invocations;
    const auto resolved = [&](Invocation i) {
        if (const json::Value* schema = schemas ? schemas(i.command) : nullptr)
            i.args = remapIds(i.args, *schema, remap);
        return i;
    };
    std::optional<int> oldest;
    for (const Invocation& i : recorded)
        if (i.minor && (!oldest || *i.minor < *oldest)) oldest = i.minor;
    const bool older = !valuesAsNow(oldest);
    const bool idle = older && editedNothing(before, v);
    if (idle) {
        std::ranges::transform(recorded, std::back_inserter(invocations), resolved);
        auto same = EditTxn(state, id).commit();
        if (!same) return std::move(same).error();
        result.session = std::move(*same);
    }
    // What was one transaction is one again: a batch may do in several commands what the rules
    // of the session allow only together. A step that was joined from several has several.
    std::size_t of = 0;  // how many of `v.created` those of the replay stand for
    const std::map<Id, Id> remapBefore = remap;
    bool taken = false;
    for (std::size_t first = 0, last = 0; !idle && first < recorded.size(); first = last) {
        for (last = first + 1; last < recorded.size() && recorded[last].joined;) ++last;
        std::size_t named = 0;  // how many of the transaction's `created` are in `remap`
        const auto name = [&](const std::vector<Id>& created) -> Status {
            for (; named < created.size(); ++named) {
                if (of == v.created.size())
                    return Error("branch.replay", "replay created more objects than the original");
                call(remap, v.created[of++], created[named]);
                result.created.push_back(created[named]);
            }
            return okStatus();
        };
        RecordedTxn txn;
        txn.size = last - first;
        txn.minor = recorded[first].minor;
        txn.from = &before;
        txn.to = v.session.get();
        txn.original = [&remap](Id here) {
            const auto renamed =
                std::ranges::find(remap, here, &std::map<Id, Id>::value_type::second);
            return renamed == remap.end() ? here : renamed->first;
        };
        txn.at = [&](std::size_t k, const std::vector<Id>& created) -> Result<Invocation> {
            SUPPLE_TRY(name(created));
            return invocations.emplace_back(resolved(recorded.at(first + k)));
        };
        txn.made = [&](const std::vector<Id>& created) {
            if (!name(created)) return std::vector<Id>();
            return std::vector<Id>(v.created.begin() + static_cast<std::ptrdiff_t>(of),
                                   v.created.end());
        };
        txn.found = [&](const std::vector<Id>& created, Id here) {
            if (name(created) && of < v.created.size()) call(remap, v.created[of++], here);
        };
        txn.namedLater = [&](Id there) {
            return std::any_of(recorded.begin() + static_cast<std::ptrdiff_t>(invocations.size()),
                               recorded.end(),
                               [&](const Invocation& i) { return names(i.args, there.str()); });
        };
        auto next = replay(result.session, txn, id);
        if (!next && next.error().code == kTakeResult) {
            taken = true;
            break;
        }
        if (!next) return std::move(next).error();
        SUPPLE_TRY(name(next->created));
        result.changes = coalesce(result.changes, next->changes);
        result.session = std::move(next->session);
    }
    if (taken) {
        remap = remapBefore;
        auto whole = resultOf(v, before, state, id, remap);
        if (!whole) return std::move(whole).error();
        result = std::move(*whole);
        invocations.clear();
        std::ranges::transform(recorded, std::back_inserter(invocations), resolved);
    } else if (of != v.created.size())
        return Error("branch.replay", "replay creation count differs from the original");
    if (older && !taken) {
        const ReplayedStep at{before, *v.session, state, remap, oldest};
        SUPPLE_TRY(keepWarps(at, result));
        SUPPLE_TRY(keepValues(at, result));
        SUPPLE_TRY(keepPlaces(at, result));
    }
    Version out;
    out.id = id;
    out.txn = v.txn;
    out.txn.invocations = std::move(invocations);
    out.txn.coalesceKey.clear();  // a later edit never folds into a merged step
    out.squashedSteps = v.squashedSteps;
    for (const auto& [object, fields] : v.squashedFields) {
        const auto renamed = remap.find(object);
        out.squashedFields[renamed == remap.end() ? object : renamed->second] = fields;
    }
    out.replayOf = v.id;
    out.mergeRemap = remap;
    out.changes = std::move(result.changes);
    out.created = std::move(result.created);
    out.session = std::make_shared<const Session>(std::move(result.session));
    return out;
}

MergeOutcome VersionStore::merge(std::string_view from, std::string_view into,
                                 const Replayer& replay, const ArgSchemas& schemas,
                                 std::uint64_t timeMs, const ReplayCheck& check) {
    MergeOutcome out;
    const Branch* src = lookup(from);
    const Branch* dstc = lookup(into);
    if (!src || !dstc) {
        out.conflicts.push_back(invalid("unknown branch " + std::string(src ? into : from)));
        return out;
    }
    Branch& dst = branches_.find(into)->second;
    out.head = dst.head;
    const std::uint64_t fork = forkPoint(src->head, dst.head);
    if (fork == src->head) {
        out.upToDate = true;
        return out;
    }
    const auto moveTo = [&](std::uint64_t head, const Counters& used) {
        dst.head = out.head = head;
        dst.view.reset();
        dst.redo.clear();
        dst.base = undoEnd(head, dst.base);
        for (std::size_t k = 0; k < kKindCount; ++k)
            dst.allocated.next[k] = std::max(dst.allocated.next[k], used.next[k]);
        collectionNeeded_ = true;
        enforceBudget();
    };
    if (fork == dst.head) {
        moveTo(src->head, src->allocated);
        out.fastForward = true;
        return out;
    }
    // The source's transactions since the fork, oldest first (first-parent chain).
    std::vector<const Version*> path;
    for (const Version* v = version(src->head); v->id != fork; v = previous(*v)) {
        if (v->parents.empty()) {
            // The source merged the target, which has gone on: its steps since then can be run
            // there, but not those of the source here, whose objects are named otherwise.
            const std::string source(from), target(into);
            out.conflicts.push_back(invalid(
                descends(dst.head, fork)
                    ? source + " has merged " + target + ", which has gone on since: merge " +
                          target + " into " + source + " again, then " + source + " into " + target
                    : "the fork point is not on the branch's first-parent history",
                0, v->id));
            return out;
        }
        path.push_back(v);
    }
    std::reverse(path.begin(), path.end());

    // Resume after the newest source step the destination already holds.
    const auto held = heldVersions(dst.head);
    std::uint64_t base = fork;
    const std::map<Id, Id>* seed = nullptr;
    for (std::size_t k = path.size(); k-- > 0 && !seed;)
        if ((seed = held.remap(*this, path[k]->id))) {
            base = path[k]->id;
            path.erase(path.begin(), path.begin() + static_cast<std::ptrdiff_t>(k) + 1);
        }
    if (!seed) seed = held.remap(*this, fork);
    if (seed) {
        // Whole, including objects since removed: an older branch may still
        // hold one. An entry another lineage made for an ID this branch
        // allocates again is replaced when the replay creates that object.
        out.remap = *seed;
    } else {
        // The fork reached the target only through history that is gone:
        // safe if no merge on the way gave any object another ID.
        for (std::uint64_t id : ancestors(dst.head))
            if (const Version* v = version(id); v && !v->mergeRemap.empty()) {
                out.conflicts.push_back(invalid(
                    "cannot match " + std::string(from) + "'s objects on " + std::string(into) +
                        ": the history of its earlier merge is no longer kept; continue "
                        "on a new branch from " +
                        std::string(into),
                    0, src->head));
                return out;
            }
    }
    if (path.empty()) {
        out.upToDate = true;  // every step is already on the target
        return out;
    }
    const MergeTarget target{*versions_.at(base).session, *versions_.at(dst.head).session, into,
                             out.remap};
    std::shared_ptr<const Session> state = head(into);
    std::vector<Version> staged;
    for (std::size_t step = 0; step < path.size(); ++step) {
        const Version& v = *path[step];
        addConcurrentEdits(out.conflicts, step, v, *previous(v)->session, target);
        if (!out.conflicts.empty()) return out;
        auto made = replayStep(v, *state, next_ + staged.size(), replay, schemas, out.remap);
        if (!made) {
            const Error& why = made.error();
            out.conflicts.push_back(
                invalid(why.code == "branch.replay" ? why.message : why.toString(), step, v.id));
            return out;
        }
        if (check)
            if (auto safe = check(v, *made->session, out.remap); !safe) {
                out.conflicts.push_back({Conflict::Kind::ConcurrentEdit, step, v.id, std::nullopt,
                                         safe.error().toString()});
                return out;
            }
        made->parents = {staged.empty() ? dst.head : staged.back().id};
        made->timeMs = timeMs;
        state = made->session;
        staged.push_back(std::move(*made));
    }
    // Success: the last step also records the source head as a parent, so a
    // later merge of the same branch finds nothing new.
    staged.back().parents.push_back(src->head);
    (void)retainedSize();
    for (auto& nv : staged) {
        const std::uint64_t id = nv.id;
        versions_.emplace(id, std::move(nv));
        account(versions_.at(id));
    }
    next_ += staged.size();
    const Counters used = state->next;
    state.reset();  // the budget may let its version go
    moveTo(next_ - 1, used);
    return out;
}

}  // namespace supple::model
