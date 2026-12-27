// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The versions a project file keeps (ADR-0008).
#include "supple/model/versions.h"

#include "version_objects.h"

#include <algorithm>
#include <functional>
#include <optional>
#include <set>

namespace supple::model {

SavedHistory VersionStore::saved(bool fullHistory) const {
    SavedHistory out;
    out.current = current_;
    out.next = next_;
    const Branch& main = branches_.at("main");
    auto addBranch = [&](const std::string& name, const Branch& b) {
        SavedBranch sb{name, b.head, b.head, {}, b.allocated};
        if (fullHistory) {
            sb.base = b.base;
            sb.redo = b.redo;
        }
        out.branches.push_back(std::move(sb));
    };
    addBranch("main", main);
    for (const auto& [name, b] : branches_)
        if (name != "main") addBranch(name, b);

    // Only what the branches reach: leased snapshots are not saved.
    auto reached = [&](const std::map<std::uint64_t, Version>& versions) {
        std::vector<std::uint64_t> pending;
        for (const auto& b : out.branches) {
            pending.push_back(b.head);
            pending.push_back(b.base);
            pending.insert(pending.end(), b.redo.begin(), b.redo.end());
        }
        return reachableFrom(versions, std::move(pending));
    };
    for (const auto id : reached(versions_)) out.versions.emplace(id, versions_.at(id));
    for (auto& [id, v] : out.versions)
        v.txn.coalesceKey.clear();  // nothing folds into a saved step
    // What a merge will read is saved even if no branch leads there (an undone step that was
    // copied from): then by itself, as a state without a past.
    const auto read = stillRead(fullHistory);
    const auto addRead = [&] {
        for (const std::uint64_t id : read) {
            const auto [at, alone] = out.versions.try_emplace(id);
            if (!alone) continue;
            const Version& v = versions_.at(id);
            at->second.id = id;
            at->second.session = v.session;
            at->second.txn.label = v.txn.label;
            at->second.txn.origin = v.txn.origin;
            at->second.timeMs = v.timeMs;
        }
    };
    if (fullHistory) {
        addRead();
        return out;
    }

    // Each branch's steps since it left main stay exact and undoable: they
    // are its proposal. Its base moves up to that fork when it was below it
    // (the part behind was merged already).
    std::set<std::uint64_t> keep;
    for (auto& sb : out.branches) {
        keep.insert(sb.head);
        if (sb.name == "main") continue;
        const Branch& b = branches_.at(sb.name);
        const std::uint64_t fork = forkPoint(b.head, main.head);
        std::uint64_t last = b.head;
        bool baseOnPath = false;
        for (std::uint64_t id = b.head; id >= fork;) {
            keep.insert(id);
            last = id;
            if (id == b.base) baseOnPath = true;
            const Version& v = versions_.at(id);
            if (id == fork || v.parents.empty()) break;
            id = v.parents.front();
        }
        sb.base = baseOnPath ? b.base : last;
    }
    // A merge's source parent matters only while a branch still continues
    // from it without holding the merge (the next merge of that branch starts
    // there). Otherwise the merged lineage behind it goes.
    std::vector<std::set<std::uint64_t>> lineages;
    for (const auto& sb : out.branches) lineages.push_back(ancestors(sb.head));
    for (auto& [id, v] : out.versions) {
        if (v.parents.size() != 2) continue;
        const auto source = v.parents[1];
        const bool needed = std::any_of(lineages.begin(), lineages.end(), [&](const auto& held) {
            return held.contains(source) && !held.contains(id);
        });
        if (!needed) v.parents.pop_back();
    }
    const auto reachable = reached(out.versions);
    std::erase_if(out.versions, [&](const auto& e) { return !reachable.contains(e.first); });
    addRead();
    keep.insert(read.begin(), read.end());

    std::set<std::uint64_t> protectedIds = keep;
    for (const auto& sb : out.branches) protectedIds.insert(sb.base);
    squashSteps(
        out.versions, true, protectedIds, [](const Version&) { return false; }, [] { return true; },
        [](std::uint64_t) {}, [](const Version&) {});
    // Nothing undoes past a base, so the root behind the oldest needed
    // version goes; that version becomes the root.
    for (bool cut = true; cut;) {
        cut = false;
        for (auto it = out.versions.begin(); it != out.versions.end(); ++it) {
            if (!it->second.parents.empty() || protectedIds.contains(it->first)) continue;
            std::vector<std::uint64_t> children;
            for (const auto& [id, v] : out.versions)
                if (std::find(v.parents.begin(), v.parents.end(), it->first) != v.parents.end())
                    children.push_back(id);
            if (children.size() != 1) continue;
            Version& child = out.versions.at(children.front());
            if (child.parents.size() != 1) continue;
            child.parents.clear();
            child.changes.clear();
            child.created.clear();
            child.txn.invocations.clear();
            child.invocationBytes = 0;
            child.squashedFields.clear();
            out.versions.erase(it);
            cut = true;
            break;
        }
    }
    return out;
}

VersionStore VersionStore::snapshot(bool fullHistory) const {
    // Of main alone, nothing behind the head is saved.
    if (!fullHistory && branches_.size() == 1) return VersionStore(*head("main"));
    VersionStore out;
    out.versions_ = versions_;
    for (auto& [id, v] : out.versions_) v.session = std::make_shared<const Session>(*v.session);
    out.branches_ = branches_;
    for (auto& [name, b] : out.branches_) b.view.reset();
    out.current_ = current_;
    out.next_ = next_;
    return out;
}

Result<VersionStore> VersionStore::restore(SavedHistory saved) {
    auto bad = [](std::string message, std::string path) {
        return Error("history.saved", std::move(message), std::move(path),
                     "the branches section is damaged; main still opens without it");
    };
    if (saved.versions.empty()) return bad("no versions", "/branches/versions");
    for (const auto& [id, v] : saved.versions) {
        const std::string path = "/branches/versions/" + std::to_string(id);
        if (!v.session || v.session->version != id || v.id != id)
            return bad("version " + std::to_string(id) + " has no state of its own", path);
        if (v.parents.size() > 2) return bad("more than two parents", path + "/parents");
        for (const auto parent : v.parents)
            if (parent >= id || !saved.versions.contains(parent))
                return bad("parent " + std::to_string(parent) + " is not an earlier saved version",
                           path + "/parents");
        if (id >= saved.next)
            return bad("next_version must be past every version", "/branches/next_version");
        // A replay copies an earlier step: merges walk these links back.
        if (v.replayOf != 0 && v.replayOf >= id)  // 0: not a replay
            return bad("replay_of " + std::to_string(v.replayOf) + " is not an earlier version",
                       path + "/replay_of");
    }
    VersionStore store;
    store.versions_ = std::move(saved.versions);
    store.next_ = saved.next;
    for (auto& sb : saved.branches) {
        const std::string path = json::pointerJoin("/branches/refs", sb.name);
        if (store.branches_.contains(sb.name)) return bad("branch listed twice", path);
        if (sb.name.empty() || sb.name.size() > 100)
            return bad("branch names are 1-100 characters", path);
        if (!store.versions_.contains(sb.head))
            return bad("head " + std::to_string(sb.head) + " is not a saved version",
                       path + "/head");
        // Older builds left a branch that took another's line over with a base beside it.
        if (store.ancestors(sb.head).contains(sb.base)) sb.base = store.undoEnd(sb.head, sb.base);
        if (!store.descends(sb.head, sb.base))
            return bad("base " + std::to_string(sb.base) + " is not behind the head",
                       path + "/base");
        // Redo is the way back up: its last step continues the head, each
        // earlier one the step after it (undo then walks back down).
        std::uint64_t below = sb.head;
        for (auto it = sb.redo.rbegin(); it != sb.redo.rend(); ++it) {
            const auto found = store.versions_.find(*it);
            if (found == store.versions_.end())
                return bad("redo step " + std::to_string(*it) + " is not a saved version",
                           path + "/redo");
            if (found->second.parents.empty() || found->second.parents.front() != below)
                return bad("redo step " + std::to_string(*it) + " does not continue " +
                               std::to_string(below),
                           path + "/redo");
            below = *it;
        }
        // The mark is the file's, raised to the counters of every version this branch
        // can reach: its head's history and the steps waiting in redo. A file an older
        // build rewrote has no counter for a kind it does not know, and each version
        // then holds a counter derived from its own highest id; without this the branch
        // could be handed an id that its redo steps or a fork of it still hold.
        Counters allocated = sb.allocated;
        {
            std::vector<std::uint64_t> pending{sb.head};
            pending.insert(pending.end(), sb.redo.begin(), sb.redo.end());
            std::set<std::uint64_t> seen;
            while (!pending.empty()) {
                const std::uint64_t at = pending.back();
                pending.pop_back();
                if (!seen.insert(at).second) continue;
                const auto found = store.versions_.find(at);
                if (found == store.versions_.end()) continue;
                const auto& counters = found->second.session->next;
                for (std::size_t k = 0; k < kKindCount; ++k)
                    allocated.next[k] = std::max(allocated.next[k], counters.next[k]);
                for (const auto parent : found->second.parents) pending.push_back(parent);
            }
        }
        store.branches_.emplace(sb.name, Branch{sb.head, sb.base, std::move(sb.redo), allocated});
    }
    if (!store.branches_.contains("main")) return bad("there is no main branch", "/branches/refs");
    if (!store.branches_.contains(saved.current))
        return bad("the current branch " + saved.current + " is not listed", "/branches/current");
    store.current_ = std::move(saved.current);
    // Squashed steps shared before the save may be reached from one branch now.
    store.collectUnused();
    return store;
}

}  // namespace supple::model
