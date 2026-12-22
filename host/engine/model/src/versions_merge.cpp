// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/model/versions.h"

#include "version_objects.h"

#include <algorithm>
#include <functional>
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
    for (std::uint64_t id = head;;) {
        const Version& v = versions_.at(id);
        held.try_emplace(id);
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
        if (v.parents.empty()) break;
        id = v.parents.front();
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
    for (auto* v = version(from); v; v = version(v->parents.front())) {
        if (destination.versions.contains(v->id) && !destination.replayed.contains(v->id)) {
            out.shared = v->session;
            break;
        }
        if (v->parents.empty()) break;
    }

    // B can hold A's objects because it merged A into B, or because A
    // merged B. Use only objects present at the replay boundary, even if
    // the map also has entries allocated on a different line of history.
    auto matchReplay = [&](std::uint64_t head, const HeldVersions& other, bool inverse) {
        if (other.replayed.empty()) return;
        for (auto* v = version(head); v && v->session != out.shared;
             v = version(v->parents.front())) {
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
            if (v->parents.empty()) break;
        }
    };
    matchReplay(from, destination, false);
    matchReplay(current, heldVersions(from), true);
    return out;
}

MergeOutcome VersionStore::merge(std::string_view from, std::string_view into,
                                 const Replayer& replay, const ArgSchemas& schemas,
                                 std::uint64_t timeMs, const ReplayCheck& check) {
    MergeOutcome out;
    const Branch* src = lookup(from);
    const Branch* dstc = lookup(into);
    if (!src || !dstc) {
        out.conflicts.push_back({Conflict::Kind::Invalid, 0, 0, std::nullopt,
                                 "unknown branch " + std::string(src ? into : from)});
        return out;
    }
    Branch& dst = branches_.find(into)->second;
    out.head = dst.head;
    const std::uint64_t fork = forkPoint(src->head, dst.head);
    if (fork == src->head) {
        out.upToDate = true;
        return out;
    }
    if (fork == dst.head) {
        dst.head = src->head;
        dst.view.reset();
        for (std::size_t k = 0; k < kKindCount; ++k)
            dst.allocated.next[k] = std::max(dst.allocated.next[k], src->allocated.next[k]);
        dst.redo.clear();
        out.head = dst.head;
        out.fastForward = true;
        collectionNeeded_ = true;
        enforceBudget();
        return out;
    }
    // The source's transactions since the fork, oldest first (first-parent chain).
    std::vector<const Version*> path;
    for (std::uint64_t id = src->head; id != fork;) {
        const Version& v = versions_.at(id);
        if (v.parents.empty()) {
            out.conflicts.push_back({Conflict::Kind::Invalid, 0, id, std::nullopt,
                                     "the fork point is not on the branch's first-parent history"});
            return out;
        }
        path.push_back(&v);
        id = v.parents.front();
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
    const Session& forkState = *versions_.at(base).session;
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
                out.conflicts.push_back(
                    {Conflict::Kind::Invalid, 0, src->head, std::nullopt,
                     "cannot match " + std::string(from) + "'s objects on " + std::string(into) +
                         ": the history of its earlier merge is no longer kept; continue on a "
                         "new branch from " +
                         std::string(into)});
                return out;
            }
    }
    if (path.empty()) {
        out.upToDate = true;  // every step is already on the target
        return out;
    }
    const Session& targetHead = *versions_.at(dst.head).session;
    auto onTargetId = [&](Id id) {
        const auto found = out.remap.find(id);
        return found == out.remap.end() ? id : found->second;
    };
    std::shared_ptr<const Session> state = head(into);
    std::vector<Version> staged;
    std::uint64_t nextId = next_;
    std::uint64_t parent = dst.head;
    for (std::size_t step = 0; step < path.size(); ++step) {
        const Version& v = *path[step];
        // Concurrent edits: objects this transaction changed that the target
        // also changed since the fork — in the same (non-structural) field — or
        // removed; or objects the transaction removes that the target changed.
        const Session& before = *versions_.at(v.parents.front()).session;
        for (const Change& c : v.changes) {
            if (c.op == Change::Op::Add) continue;
            const auto atFork = entryInfo(forkState, c.id);
            if (!atFork.exists) continue;  // created on the branch itself
            const Id target = onTargetId(c.id);
            const auto onTarget = entryInfo(targetHead, target);
            if (target == c.id && onTarget.exists && onTarget.rev == atFork.rev)
                continue;  // untouched on target
            std::string why;
            const auto theirs = onTarget.exists
                                    ? changedFields(withTargetIds(forkState, c.id, out.remap),
                                                    objectJson(targetHead, target))
                                    : std::set<std::string>{};
            if (!onTarget.exists) {
                why = " was removed on " + std::string(into) + " since the fork";
            } else if (c.op == Change::Op::Remove) {
                if (theirs.empty()) continue;  // as at the fork
                why = " was changed on " + std::string(into) + " since the fork";
            } else {
                auto mine = changedFields(before, *v.session, c.id);
                if (auto touched = v.squashedFields.find(c.id); touched != v.squashedFields.end())
                    mine.insert(touched->second.begin(), touched->second.end());
                std::string both;
                for (const auto& f : mine)
                    if (!structural(f) && theirs.count(f)) {
                        const auto mineValue = objectJson(*v.session, c.id);
                        const auto theirsValue = objectJson(targetHead, target);
                        const auto* x = mineValue.find(f);
                        const auto* y = theirsValue.find(f);
                        if (c.id != kProject || !x || !y || *x != *y)
                            both += (both.empty() ? "" : ", ") + f;
                    }
                if (both.empty()) continue;
                why = ": both branches changed " + both;
            }
            out.conflicts.push_back(
                {Conflict::Kind::ConcurrentEdit, step, v.id, target, target.str() + why});
        }
        if (!out.conflicts.empty()) {
            out.head = dst.head;
            return out;
        }
        std::vector<Invocation> inv;
        Replayed result{*state, {}, {}};
        for (const auto& i : v.txn.invocations) {
            const json::Value* schema = schemas ? schemas(i.command) : nullptr;
            Invocation resolved{i.command, schema ? remapIds(i.args, *schema, out.remap) : i.args};
            auto next = replay(result.session, {resolved}, nextId);
            if (!next || result.created.size() + next->created.size() > v.created.size()) {
                out.conflicts.push_back({Conflict::Kind::Invalid, step, v.id, std::nullopt,
                                         next ? "replay created more objects than the original"
                                              : next.error().toString()});
                return out;
            }
            for (Id fresh : next->created) {
                const Id original = v.created[result.created.size()];
                if (original != fresh)
                    out.remap[original] = fresh;
                else
                    out.remap.erase(original);
                result.created.push_back(fresh);
            }
            result.changes = coalesce(result.changes, next->changes);
            result.session = std::move(next->session);
            inv.push_back(std::move(resolved));
        }
        if (result.created.size() != v.created.size()) {
            out.conflicts.push_back({Conflict::Kind::Invalid, step, v.id, std::nullopt,
                                     "replay creation count differs from the original"});
            return out;
        }
        if (check) {
            if (auto safe = check(v, result.session, out.remap); !safe) {
                out.conflicts.push_back({Conflict::Kind::ConcurrentEdit, step, v.id, std::nullopt,
                                         safe.error().toString()});
                return out;
            }
        }
        Version nv;
        nv.id = nextId++;
        nv.parents = {parent};
        nv.txn = v.txn;
        nv.txn.coalesceKey.clear();  // a later edit never folds into a merged step
        nv.squashedSteps = v.squashedSteps;
        for (const auto& [object, fields] : v.squashedFields) {
            const auto remappedId = out.remap.find(object);
            nv.squashedFields[remappedId == out.remap.end() ? object : remappedId->second] = fields;
        }
        nv.txn.invocations = std::move(inv);
        nv.replayOf = v.id;
        nv.mergeRemap = out.remap;
        nv.changes = std::move(result.changes);
        nv.created = std::move(result.created);
        nv.timeMs = timeMs;
        nv.session = std::make_shared<const Session>(std::move(result.session));
        state = nv.session;
        parent = nv.id;
        staged.push_back(std::move(nv));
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
    next_ = nextId;
    dst.head = parent;
    for (std::size_t k = 0; k < kKindCount; ++k)
        dst.allocated.next[k] = std::max(dst.allocated.next[k], state->next.next[k]);
    dst.redo.clear();
    out.head = dst.head;
    dst.view.reset();
    state.reset();
    collectionNeeded_ = true;
    enforceBudget();
    return out;
}

}  // namespace supple::model
