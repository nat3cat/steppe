// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/model/versions.h"

#include "version_objects.h"

#include <algorithm>
#include <functional>
#include <iterator>
#include <optional>
#include <set>
#include <utility>

namespace supple::model {

VersionStore::VersionStore(Session initial) {
    const std::uint64_t id = initial.version;
    Version v;
    v.id = id;
    v.session = std::make_shared<const Session>(std::move(initial));
    v.txn.label = "initial";
    versions_.emplace(id, std::move(v));
    branches_.emplace("main", Branch{id, id, {}, versions_.at(id).session->next});
    next_ = id + 1;
}

const VersionStore::Branch* VersionStore::lookup(std::string_view name) const {
    auto it = branches_.find(name);
    return it == branches_.end() ? nullptr : &it->second;
}

Result<VersionStore::Branch*> VersionStore::find(std::string_view name) {
    auto it = branches_.find(name);
    if (it == branches_.end()) {
        std::string names;
        for (const auto& [n, b] : branches_) names += (names.empty() ? "" : ", ") + n;
        return Error("branch.unknown", "no branch named \"" + std::string(name) + "\"", {},
                     "branches: " + names);
    }
    return &it->second;
}

IdMap<MediaSource> withKnownHashes(IdMap<MediaSource> media, const IdMap<MediaSource>& known) {
    if (media.sameStorage(known)) return media;
    // Rebuild only when something needs it: unchanged maps keep their shared
    // storage (history size estimates and change detection rely on it).
    std::optional<IdMap<MediaSource>::Builder> filled;
    for (const auto& entry : media) {
        const auto* hashed = entry.value->hash.empty() ? known.find(entry.id) : nullptr;
        if (!hashed || hashed->hash.empty() || !sameMediaFile(*entry.value, *hashed)) continue;
        if (!filled) filled.emplace(media);
        auto updated = std::make_shared<MediaSource>(*entry.value);
        updated->hash = hashed->hash;
        filled->put(entry.id, entry.rev, std::move(updated));
    }
    return filled ? filled->build() : media;
}

std::shared_ptr<const Session> VersionStore::head(std::string_view name) const {
    const Branch* b = lookup(name);
    if (!b) return nullptr;
    auto stored = versions_.at(b->head).session;
    if (stored->next == b->allocated) return stored;
    if (!b->view || b->view->version != stored->version || b->view->next != b->allocated) {
        auto out = std::make_shared<Session>(*stored);
        out->next = b->allocated;
        b->view = std::move(out);
    }
    return b->view;
}

bool hasMediaFile(const IdMap<MediaSource>& media, const MediaSource& file) {
    return std::any_of(media.begin(), media.end(),
                       [&](const auto& entry) { return sameMediaFile(*entry.value, file); });
}

bool VersionStore::updateMediaHash(const MediaSource& file, std::string_view hash,
                                   std::string_view branch) {
    const auto current = head(branch);
    if (hash.empty() || !current) return false;
    std::set<Id> sources;
    for (const auto& entry : current->media)
        if (sameMediaFile(*entry.value, file)) {
            if (!entry.value->hash.empty() && entry.value->hash != hash) return false;
            sources.insert(entry.id);
        }
    const bool used =
        std::any_of(current->items.begin(), current->items.end(), [&](const auto& item) {
            return std::ranges::any_of(item.value->takes, [&](Id id) {
                const auto* take = current->takes.find(id);
                return take && take->source && sources.contains(*take->source);
            });
        });
    if (!used) return false;
    auto hashed = std::make_shared<MediaSource>(file);
    hashed->hash = hash;
    const auto complete = [&](IdMap<MediaSource> media) {
        std::optional<IdMap<MediaSource>::Builder> filled;
        for (const auto& entry : media) {
            if (!entry.value->hash.empty() || !sameMediaFile(*entry.value, file)) continue;
            if (!filled) filled.emplace(media);
            filled->put(entry.id, entry.rev, hashed);
        }
        return filled ? filled->build() : media;
    };
    bool updated = false;
    (void)retainedSize();
    // Versions that follow each other mostly share their media, and go on doing so.
    IdMap<MediaSource> before, after;
    for (auto& [versionId, version] : versions_) {
        if (!version.session->media.sameStorage(before)) {
            before = version.session->media;
            after = complete(before);
        }
        if (after.sameStorage(before)) continue;
        if (version.session.use_count() > 1) metadataLeases_[versionId].push_back(version.session);
        auto session = std::make_shared<Session>(*version.session);
        session->media = after;
        unaccount(versionId);
        version.session = std::move(session);
        account(version);
        updated = true;
    }
    for (auto& [name, branchState] : branches_) branchState.view.reset();
    return updated;
}

VersionStore::Heads VersionStore::heads() const {
    Heads out{current_, {}};
    for (const auto& [name, b] : branches_) out.heads.emplace(name, b.head);
    return out;
}

std::uint64_t VersionStore::headVersion(std::string_view name) const {
    const Branch* b = lookup(name);
    return b ? b->head : 0;
}

const Version* VersionStore::version(std::uint64_t id) const {
    auto it = versions_.find(id);
    return it == versions_.end() ? nullptr : &it->second;
}

void VersionStore::forEachVersion(const std::function<void(const Version&)>& visit) const {
    for (const auto& [id, v] : versions_) visit(v);
}

std::shared_ptr<const Session> VersionStore::pin(std::uint64_t id) const {
    const auto* found = version(id);
    return found ? found->session : nullptr;
}

Result<std::uint64_t> VersionStore::commit(Session session, TxnRecord txn,
                                           std::vector<Change> changes, std::vector<Id> created,
                                           std::uint64_t timeMs) {
    if (session.version != next_)
        return Error("history.version", "the session was built as version " +
                                            std::to_string(session.version) + ", expected " +
                                            std::to_string(next_));
    Branch& b = branches_.at(current_);
    b.view.reset();
    for (std::size_t k = 0; k < kKindCount; ++k) {
        b.allocated.next[k] = std::max(b.allocated.next[k], session.next.next[k]);
        session.next.next[k] = b.allocated.next[k];
    }
    Version& head = versions_.at(b.head);
    // A transaction may have opened before a metadata completion. Retain
    // that completion when committing its still-unhashed copy of the source.
    session.media = withKnownHashes(std::move(session.media), head.session->media);
    (void)retainedSize();
    Version v;
    v.id = next_++;
    v.txn = std::move(txn);
    v.invocationBytes = invocationBytes(v);
    v.timeMs = timeMs;
    v.session = std::make_shared<const Session>(std::move(session));
    // A state that was there before and is gone after the step, which names it all the same.
    keepNamedStates(v, v.txn.invocations, *head.session);
    // The head may only be replaced when nothing else points at it: another
    // branch's head, base or redo stack, or a version built on it or run again from it.
    auto referencedElsewhere = [&](std::uint64_t id) {
        for (const auto& [name, other] : branches_) {
            if (name == current_) continue;
            if (other.head == id || other.base == id ||
                std::find(other.redo.begin(), other.redo.end(), id) != other.redo.end())
                return true;
        }
        for (const auto& [vid, ver] : versions_)
            if (ver.replayOf == id ||
                std::find(ver.parents.begin(), ver.parents.end(), id) != ver.parents.end())
                return true;
        return false;
    };
    const bool coalesceWithHead = !v.txn.coalesceKey.empty() && b.head != b.base &&
                                  b.redo.empty() && head.txn.coalesceKey == v.txn.coalesceKey &&
                                  !referencedElsewhere(b.head);
    if (coalesceWithHead) {
        collectionNeeded_ = true;
        // Replace the head: same parent, combined changes and invocations.
        v.parents = head.parents;
        v.gesture = head.gesture ? head.gesture : head.id;
        v.changes = coalesce(head.changes, changes);
        v.created = head.created;
        v.created.insert(v.created.end(), created.begin(), created.end());
        // The combined step takes the invocations over: no branch leads to the old head any
        // more, so whoever still holds it reads its session alone. A copy at every move would
        // make a fader held through a long pass slower and slower.
        takeNamedStates(v, head);
        v.invocationBytes += invocationBytes(head);
        head.invocationBytes = 0;
        std::vector<Invocation> inv = std::move(head.txn.invocations);
        inv.insert(inv.end(), std::make_move_iterator(v.txn.invocations.begin()),
                   std::make_move_iterator(v.txn.invocations.end()));
        v.txn.invocations = std::move(inv);
        head.replaced = true;
        b.head = v.id;
        versions_.emplace(v.id, std::move(v));
    } else {
        v.parents = {b.head};
        v.changes = std::move(changes);
        v.created = std::move(created);
        b.head = v.id;
        collectionNeeded_ |= !b.redo.empty();
        b.redo.clear();
        versions_.emplace(v.id, std::move(v));
    }
    account(versions_.at(b.head));
    enforceBudget();
    return b.head;
}

bool VersionStore::canUndo() const {
    const Branch& b = branches_.at(current_);
    return b.head != b.base;
}

bool VersionStore::canRedo() const { return !branches_.at(current_).redo.empty(); }

Status VersionStore::undo() {
    Branch& b = branches_.at(current_);
    b.view.reset();
    if (b.head == b.base || versions_.at(b.head).parents.empty())
        return Error("history.nothing_to_undo", "nothing to undo on branch " + current_);
    b.redo.push_back(b.head);
    b.head = versions_.at(b.head).parents.front();
    return okStatus();
}

Status VersionStore::redo() {
    Branch& b = branches_.at(current_);
    b.view.reset();
    if (b.redo.empty())
        return Error("history.nothing_to_redo", "nothing to redo on branch " + current_);
    b.head = b.redo.back();
    b.redo.pop_back();
    return okStatus();
}

std::vector<const Version*> VersionStore::history(std::size_t limit) const {
    std::vector<const Version*> out;
    const Branch& b = branches_.at(current_);
    for (const Version* v = version(b.head); v && out.size() < limit; v = previous(*v)) {
        out.push_back(v);
        if (v->id == b.base) break;
    }
    return out;
}

Status VersionStore::createBranch(const std::string& name, std::string_view from) {
    if (name.empty() || name.size() > 100)
        return Error("branch.name", "branch names are 1-100 characters", "/name");
    if (branches_.count(name))
        return Error("branch.exists", "branch \"" + name + "\" already exists", "/name",
                     "pick another name or switch to it");
    auto src = find(from);
    if (!src) return std::move(src).error();
    const std::uint64_t at = (*src)->head;
    branches_.emplace(name, Branch{at, at, {}, (*src)->allocated});
    return okStatus();
}

Status VersionStore::createBranchAt(const std::string& name, std::uint64_t version) {
    if (name.empty() || name.size() > 100)
        return Error("branch.name", "branch names are 1-100 characters", "/name");
    if (branches_.count(name))
        return Error("branch.exists", "branch \"" + name + "\" already exists", "/name",
                     "pick another name or switch to it");
    const auto at = versions_.find(version);
    if (at == versions_.end() || !at->second.session)
        return Error("history.version", "no version " + std::to_string(version), "/version",
                     "history.list shows the versions of the current branch");
    if (at->second.replaced)  // a branch could not say what was done
        return Error("history.version",
                     "version " + std::to_string(version) + " was a moment of a longer move",
                     "/version", "start from the version that the move ended in");
    // The current branch's history first, then any other branch's (a render
    // of another branch's head names that branch's version); the new branch
    // takes the ID counters of the lineage it starts from.
    const Branch* from = nullptr;
    if (const auto* current = lookup(current_); current && descends(current->head, version))
        from = current;
    for (const auto& [branchName, branch] : branches_)
        if (!from && descends(branch.head, version)) from = &branch;
    Counters allocated = from ? from->allocated : at->second.session->next;
    if (!from) {  // its branch is gone: past the IDs of what is left of that
        std::set<std::uint64_t> line{version};
        for (auto it = std::next(at); it != versions_.end(); ++it) {
            const Version& later = it->second;
            if (later.parents.empty() || !line.contains(later.parents.front())) continue;
            line.insert(later.id);
            for (std::size_t k = 0; later.session && k < kKindCount; ++k)
                allocated.next[k] = std::max(allocated.next[k], later.session->next.next[k]);
        }
    }
    branches_.emplace(name, Branch{version, version, {}, allocated});
    return okStatus();
}

Status VersionStore::switchBranch(std::string_view name) {
    auto b = find(name);
    if (!b) return std::move(b).error();
    current_ = std::string(name);
    return okStatus();
}

Status VersionStore::deleteBranch(std::string_view name) {
    if (name == "main") return Error("branch.protected", "main cannot be deleted");
    if (name == current_)
        return Error("branch.current", "cannot delete the current branch", {}, "switch first");
    auto b = find(name);
    if (!b) return std::move(b).error();
    branches_.erase(branches_.find(name));
    collectionNeeded_ = true;
    enforceBudget();
    return okStatus();
}

std::vector<std::string> VersionStore::branches() const {
    std::vector<std::string> out;
    for (const auto& [n, b] : branches_) out.push_back(n);
    return out;
}

const Version* VersionStore::previous(const Version& v) const {
    return v.parents.empty() ? nullptr : version(v.parents.front());
}

std::set<std::uint64_t> VersionStore::ancestors(std::uint64_t start) const {
    return reachableFrom(versions_, {start});
}

std::set<std::uint64_t> VersionStore::stillRead(bool undo) const {
    std::set<std::uint64_t> read;
    std::map<std::uint64_t, std::set<std::uint64_t>> edits;  // of the lines to these heads
    const auto has = [&](std::uint64_t head, const Version& step) {
        const auto [line, fresh] = edits.try_emplace(head);
        for (const Version* v = fresh ? version(head) : nullptr; v; v = previous(*v))
            for (const auto& edit : editsOf(versions_, *v)) line->second.insert(edit.version);
        const auto own = editsOf(versions_, step);
        return !own.empty() && std::ranges::all_of(own, [&](const auto& edit) {
            return line->second.contains(edit.version);
        });
    };
    // Unless the line to `other` has what the step did.
    const auto addThose = [&](const Version& step, std::uint64_t other = 0) {
        for (const Invocation& call : step.txn.invocations) {
            if (call.command != kPasteStep) continue;
            const json::Value* named = call.args.find("version");
            if (!named || !named->isInt()) continue;
            const auto id = static_cast<std::uint64_t>(named->asInt());
            if (versions_.contains(id) && !(other && has(other, step))) read.insert(id);
        }
    };
    const Branch& main = branches_.at("main");
    const auto ofMain = ancestors(main.head);
    for (const auto& [name, b] : branches_) {
        if (name == "main") continue;
        // A branch of a branch may have unmerged steps from before its own base.
        bool merged = false, past = false;
        for (const Version* v = version(b.head); v; v = previous(*v)) {
            merged |= ofMain.contains(v->id);
            past |= merged && v->id <= b.base;
            if (undo ? past : merged) break;
            addThose(*v, undo ? 0 : main.head);
        }
        // The branch can be given main's steps after the last that it has. It need not have steps
        // of its own yet: once it has, they are run again.
        const auto ofBranch = ancestors(undo ? b.base : b.head);
        for (const Version* v = version(main.head); v && !ofBranch.contains(v->id);
             v = previous(*v))
            addThose(*v, undo ? 0 : b.head);
        if (!undo) continue;
        for (const std::uint64_t id : b.redo) addThose(versions_.at(id));
        for (const std::uint64_t id : main.redo) addThose(versions_.at(id));
    }
    return read;
}

bool VersionStore::descends(std::uint64_t from, std::uint64_t ancestor) const {
    // First parents only: along them a lineage keeps its IDs, while a merge's
    // source parent has IDs of its own (parents are older, smaller IDs).
    std::uint64_t id = from;
    while (id > ancestor) {
        const Version* v = version(id);
        if (!v || v->parents.empty()) return false;
        id = v->parents.front();
    }
    return id == ancestor;
}

std::uint64_t VersionStore::lastMove(std::uint64_t id) const {
    const Version* v = version(id);
    if (!v) return id;
    const std::uint64_t first = v->gesture ? v->gesture : id;
    // The later one is newer than what it replaced, and a note is mostly of the last step or two.
    for (auto it = versions_.rbegin(); it != versions_.rend() && it->first > id; ++it)
        if (it->second.gesture == first) return it->first;
    return id;
}

std::uint64_t VersionStore::undoEnd(std::uint64_t head, std::uint64_t base) const {
    const Version* v = version(base);
    while (v && !descends(head, v->id)) v = previous(*v);
    if (v) return v->id;
    std::uint64_t root = head;
    while (const Version* before = previous(versions_.at(root))) root = before->id;
    return root;
}

std::uint64_t VersionStore::forkPoint(std::uint64_t a, std::uint64_t b) const {
    const auto ofA = ancestors(a), ofB = ancestors(b);
    std::uint64_t best = 0;
    bool found = false;
    for (std::uint64_t id : ofA)
        if (ofB.count(id) && (!found || id > best)) {
            best = id;
            found = true;
        }
    return best;
}

}  // namespace supple::model
