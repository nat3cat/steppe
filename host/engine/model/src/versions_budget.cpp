// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What the kept versions cost in memory, and which go when they cost too much.
#include "supple/model/versions.h"

#include "version_objects.h"

#include <algorithm>
#include <functional>
#include <optional>
#include <set>
#include <unordered_map>

namespace supple::model {

void VersionStore::collectUnused() {
    const auto read = stillRead(true);
    std::vector<std::uint64_t> pending(read.begin(), read.end());
    for (const auto& [name, branch] : branches_) {
        pending.push_back(branch.head);
        pending.push_back(branch.base);
        pending.insert(pending.end(), branch.redo.begin(), branch.redo.end());
    }
    for (const auto& [id, version] : versions_)
        if (version.session.use_count() > 1) pending.push_back(id);
    for (auto& [id, leases] : metadataLeases_) {
        std::erase_if(leases, [](const auto& lease) { return lease.expired(); });
        if (!leases.empty()) pending.push_back(id);
    }
    std::erase_if(metadataLeases_, [](const auto& entry) { return entry.second.empty(); });
    const auto kept = reachableFrom(versions_, std::move(pending));
    (void)retainedSize();
    std::erase_if(versions_, [&](const auto& entry) {
        if (kept.contains(entry.first)) return false;
        unaccount(entry.first);
        return true;
    });
    // Only a leased unreachable tail can become garbage without a graph edit.
    // Reachability from branch refs ignores leases for this check.
    pending.assign(read.begin(), read.end());
    for (const auto& [name, branch] : branches_) {
        pending.push_back(branch.head);
        pending.push_back(branch.base);
        pending.insert(pending.end(), branch.redo.begin(), branch.redo.end());
    }
    collectionNeeded_ = reachableFrom(versions_, std::move(pending)).size() != versions_.size();
}

namespace {
std::uint64_t jsonBytes(const json::Value& v) {
    std::uint64_t bytes = sizeof(v);
    if (v.isString()) bytes += v.asString().size();
    if (v.isArray())
        for (const auto& x : v.asArray()) bytes += jsonBytes(x);
    if (v.isObject())
        for (const auto& x : v.asObject()) bytes += x.key.size() + jsonBytes(x.value);
    return bytes;
}
// What a sequence holds outside its own struct.
std::uint64_t sequenceHeapBytes(const midi::Sequence& s) {
    std::uint64_t bytes = s.notes.size() * sizeof(midi::Note) +
                          s.controls.size() * sizeof(midi::Control) +
                          s.sysex.size() * sizeof(midi::Sysex);
    std::set<const midi::Knob*> seen;
    for (const auto& note : s.notes) {
        bytes += note.turns.size() * sizeof(midi::Turn);
        for (const auto& turn : note.turns)
            if (turn.knob && seen.insert(turn.knob.get()).second)
                bytes += sizeof(midi::Knob) + turn.knob->name.size() + turn.knob->key.size();
    }
    for (const auto& event : s.sysex) bytes += event.bytes.size();
    return bytes;
}
template <class T>
std::uint64_t objectBytes(const T& v) {
    std::uint64_t bytes = sizeof(v);
    if constexpr (requires { v.name; }) bytes += v.name.size();
    if constexpr (requires { v.points; }) bytes += v.points.size() * sizeof(EnvPoint);
    if constexpr (requires { v.children; }) bytes += v.children.size() * sizeof(Id);
    if constexpr (requires { v.chain; }) bytes += v.chain.size() * sizeof(Id);
    if constexpr (requires { v.inputChain; }) bytes += v.inputChain.size() * sizeof(Id);
    if constexpr (requires { v.takes; }) bytes += v.takes.size() * sizeof(Id);
    if constexpr (requires { v.warpPeers; }) {
        bytes += v.warpPeers.size() * sizeof(Id) + v.warpedWith.size() * sizeof(StretchedFile) +
                 v.stretchMarkers.size() * sizeof(StretchMarker);
        if (v.transients)
            bytes += v.transients->positions.size() * sizeof(double) +
                     v.transients->sourceHash.size() + v.transients->algorithm.size();
    }
    if constexpr (requires { v.prints; }) {
        bytes += v.prints.size() * sizeof(PrintedAudio);
        for (const auto& part : v.prints)
            bytes += part.pitchMode.size() + part.stretchMarkers.size() * sizeof(StretchMarker);
    }
    if constexpr (requires { v.music; })
        if (v.music) {
            bytes += v.music->language.size() + v.music->source.size() + v.music->outputHash.size();
            bytes += sizeof(TempoPointObj) * v.music->tempo.size();
            if (v.music->input) bytes += v.music->input->hash.size();
            if (v.music->part) bytes += sequenceHeapBytes(v.music->part->sequence);
            for (const auto& c : v.music->controls) bytes += sizeof(c) + c.name.size();
        }
    if constexpr (requires { v.rackCapture; })
        if (v.rackCapture) {
            const auto& link = *v.rackCapture;
            bytes += sizeof(link) + link.kind.size() + link.outputHash.size() +
                     (link.notes ? link.notes->size() : 0) + 4 * 71;
            for (const auto& [role, port] : link.ports) bytes += 64 + role.size() + port.size();
        }
    if constexpr (requires { v.patch; })
        if (v.patch) bytes += jsonBytes(*v.patch);
    return bytes;
}
std::uint64_t objectBytes(const MidiSource& v) {
    return sizeof(v) + sequenceHeapBytes(v.sequence) +
           (v.musicBase ? sequenceHeapBytes(*v.musicBase) : 0);
}
std::uint64_t objectBytes(const Project& v) {
    return sizeof(v) + v.name.size() + v.title.size() + v.author.size() + v.notes.size() +
           v.mediaDir.size() + v.masters.size() * sizeof(Id) + jsonBytes(v.render);
}
}  // namespace

std::uint64_t VersionStore::invocationBytes(const Version& version) {
    if (version.invocationBytes) return version.invocationBytes;
    std::uint64_t bytes = 0;
    for (const auto& invocation : version.txn.invocations)
        bytes += sizeof(invocation) + invocation.command.size() + jsonBytes(invocation.args) +
                 invocation.extra.size() * sizeof(std::pair<const Id, Id>);
    return bytes;
}

// Pointer identity counts persistent containers and immutable payloads once.
// No MIDI events/blob bytes are traversed or serialized to estimate them.
struct VersionStore::RetainedSize {
    std::unordered_map<const void*, std::pair<std::size_t, std::uint64_t>> payloads;
    std::unordered_map<std::uint64_t, std::vector<const void*>> byVersion;
    std::unordered_map<std::uint64_t, std::uint64_t> metadataBytes;
    std::unordered_map<const void*, std::vector<std::pair<const void*, std::uint64_t>>> containers;
    std::uint64_t bytes = 0;
    void add(std::uint64_t id, const void* key, std::uint64_t size) {
        auto& [count, stored] = payloads[key];
        if (count++ == 0) {
            stored = size;
            bytes += size;
        }
        byVersion[id].push_back(key);
    }
    template <class T>
    std::uint64_t measured(const std::shared_ptr<const T>& object) const {
        const auto cached = payloads.find(object.get());
        return cached == payloads.end() ? objectBytes(*object) : cached->second.second;
    }
    template <class T>
    void map(std::uint64_t id, const IdMap<T>& objects) {
        if (objects.empty()) return;
        const void* storage = &*objects.begin();
        add(id, storage, objects.size() * sizeof(typename IdMap<T>::Entry));
        auto [cached, fresh] = containers.try_emplace(storage);
        if (fresh)
            for (const auto& e : objects)
                cached->second.emplace_back(e.value.get(), measured(e.value));
        for (const auto& [key, bytesHeld] : cached->second) add(id, key, bytesHeld);
    }
    void add(const Version& v) {
        const auto& s = *v.session;
        std::uint64_t metadata = sizeof(v) + sizeof(s) + v.changes.size() * sizeof(Change) +
                                 v.created.size() * sizeof(Id) + v.txn.label.size() +
                                 v.txn.origin.size() + v.txn.coalesceKey.size();
        metadata += invocationBytes(v);
        for (const auto& [id, fields] : v.squashedFields) {
            metadata += sizeof(id) + sizeof(fields);
            for (const auto& field : fields) metadata += sizeof(field) + field.size();
        }
        metadata += v.mergeRemap.size() * sizeof(std::pair<const Id, Id>);
        metadataBytes.emplace(v.id, metadata);
        bytes += metadata;
        if (s.extraSections) add(v.id, s.extraSections.get(), jsonBytes(*s.extraSections));
        add(v.id, s.project.get(), measured(s.project));
        forEachCollection(s, [&](const auto& objects) { map(v.id, objects); });
        for (const auto& [hash, blob] : s.blobs)
            add(v.id, blob.get(), sizeof(Blob) + blob->data.size());
    }
    void drop(std::uint64_t id) {
        bytes -= metadataBytes.at(id);
        metadataBytes.erase(id);
        for (const void* key : byVersion.at(id)) {
            auto& [count, size] = payloads.at(key);
            if (--count == 0) {
                bytes -= size;
                payloads.erase(key);
                containers.erase(key);  // storage may be reused after its last owner leaves
            }
        }
        byVersion.erase(id);
    }
};

VersionStore::RetainedSize& VersionStore::retainedSize() const {
    // Payload identities survive store copies/moves; version metadata uses
    // IDs rather than map-node addresses. Mutations detach a copied cache.
    if (retainedSize_ && retainedSize_.use_count() != 1)
        retainedSize_ = std::make_shared<RetainedSize>(*retainedSize_);
    if (!retainedSize_) {
        retainedSize_ = std::make_shared<RetainedSize>();
        for (const auto& [id, v] : versions_) {
            ++accountingVisits_;
            retainedSize_->add(v);
        }
    }
    return *retainedSize_;
}
void VersionStore::account(const Version& version) {
    ++accountingVisits_;
    retainedSize().add(version);
}
void VersionStore::unaccount(std::uint64_t id) { retainedSize().drop(id); }
std::uint64_t VersionStore::retainedBytes() const {
    return retainedSize_ ? retainedSize_->bytes : retainedSize().bytes;
}

bool VersionStore::historyTruncated() const {
    const auto& b = branches_.at(current_);
    for (auto id : b.redo)
        if (versions_.at(id).squashedSteps) return true;
    for (const Version* v = version(b.head); v; v = previous(*v)) {
        if (v->squashedSteps) return true;
        if (v->id == b.base) break;
    }
    return false;
}

void squashSteps(std::map<std::uint64_t, Version>& versions, bool rerun,
                 const std::set<std::uint64_t>& heads, const std::set<std::uint64_t>& protectedIds,
                 const std::function<bool(const Version&)>& exact,
                 const std::function<bool()>& more,
                 const std::function<void(std::uint64_t)>& dropped,
                 const std::function<void(const Version&)>& added) {
    std::map<std::uint64_t, std::vector<std::uint64_t>> children;
    for (const auto& [id, v] : versions)
        for (auto parent : v.parents) children[parent].push_back(id);
    // Of a joined step a merge can only tell that another branch has all of it or nothing. So two
    // are joined only if every line that has one has the other next to it, and what was done here
    // is not joined with what a merge ran.
    std::map<std::uint64_t, std::uint64_t> following, preceding;  // of an edit; 0: several
    const auto note = [](auto& beside, std::uint64_t edit, std::uint64_t other) {
        const auto [found, fresh] = beside.try_emplace(edit, other);
        if (!fresh && found->second != other) found->second = 0;
    };
    const auto follows = [&](std::uint64_t edit, std::uint64_t next) {
        if (edit) note(following, edit, next);
        if (next) note(preceding, next, edit);
    };
    if (rerun)
        for (const auto& [id, v] : versions) {
            const auto edits = editsOf(versions, v);
            for (std::size_t k = 1; k < edits.size(); ++k)
                follows(edits[k - 1].version, edits[k].version);
            const auto last = edits.empty() ? 0 : edits.back().version;
            // A branch that ends here may go on otherwise than another, or than what it can redo.
            if (heads.contains(id)) follows(last, 0);
            bool ends = true;
            for (const auto child : children[id]) {
                const Version& next = versions.at(child);
                if (next.parents.front() != id) continue;
                const auto then = editsOf(versions, next);
                follows(last, then.empty() ? 0 : then.front().version);
                ends = false;
            }
            if (ends) follows(last, 0);
        }
    const auto together = [&](const Version& v, const Version& child) {
        if (!v.replayOf != !child.replayOf) return false;
        if (!rerun) return true;
        const auto first = editsOf(versions, v), then = editsOf(versions, child);
        return first.empty() || then.empty() ||
               (following.at(first.back().version) == then.front().version &&
                preceding.at(then.front().version) == first.back().version);
    };
    for (auto it = versions.begin(); it != versions.end() && more();) {
        const auto id = it->first;
        auto& v = it->second;
        auto next = std::next(it);
        if (!protectedIds.contains(id) && v.parents.size() == 1 && children[id].size() == 1) {
            auto& child = versions.at(children[id].front());
            if (child.parents.size() == 1 && !exact(child) && together(v, child)) {
                dropped(child.id);
                dropped(id);
                auto remember = [&](const Version& step) {
                    for (const auto& [object, fields] : step.squashedFields)
                        child.squashedFields[object].insert(fields.begin(), fields.end());
                    const auto& before = *versions.at(step.parents.front()).session;
                    for (const auto& change : step.changes) {
                        if (change.op != Change::Op::Update) continue;
                        auto fields = changedFields(before, *step.session, change.id);
                        child.squashedFields[change.id].insert(fields.begin(), fields.end());
                    }
                };
                remember(child);
                remember(v);
                if (rerun) takeNamedStates(child, v);
                child.parents = v.parents;
                const bool known =
                    !editsOf(versions, v).empty() && !editsOf(versions, child).empty();
                nameEdits(versions, v, v.txn.invocations);
                nameEdits(versions, child, child.txn.invocations);
                auto inv = std::move(v.txn.invocations);
                inv.insert(inv.end(), child.txn.invocations.begin(), child.txn.invocations.end());
                if (!known)
                    for (auto& call : inv) call.edit.reset();
                child.txn.invocations = std::move(inv);
                child.invocationBytes = 0;
                child.changes = coalesce(v.changes, child.changes);
                auto created = std::move(v.created);
                created.insert(created.end(), child.created.begin(), child.created.end());
                child.created = std::move(created);
                child.squashedSteps += v.squashedSteps + 1;
                child.txn.label = "earlier history";
                child.txn.coalesceKey.clear();
                auto& siblings = children[v.parents.front()];
                std::replace(siblings.begin(), siblings.end(), id, child.id);
                added(child);
                versions.erase(it);
            }
        }
        it = next;
    }
}

void VersionStore::enforceBudget() {
    if (collectionNeeded_) collectUnused();
    auto& size = retainedSize();
    const auto budget =
        versions_.at(branches_.at(current_).head).session->project->historyBudgetBytes;
    if (size.bytes <= budget) return;
    for (auto& [id, leases] : metadataLeases_)
        std::erase_if(leases, [](const auto& lease) { return lease.expired(); });
    std::erase_if(metadataLeases_, [](const auto& entry) { return entry.second.empty(); });
    std::set<std::uint64_t> protectedIds = stillRead(true), heads;
    for (const auto& [name, b] : branches_) {
        heads.insert(b.head);
        protectedIds.insert(b.head);
        protectedIds.insert(b.base);
        protectedIds.insert(b.redo.begin(), b.redo.end());
    }
    auto leased = [&](const Version& v) {
        return v.session.use_count() > 1 || metadataLeases_.contains(v.id);
    };
    for (const auto& [id, v] : versions_)
        if (leased(v)) protectedIds.insert(id);
    // Oldest first, independently across branch lineages. Forks, merge nodes,
    // redo steps, leases and what a merge will read remain exact. Without another branch there is
    // no merge, and the states of plug-ins are what costs most: kept, they would leave nothing to
    // undo.
    squashSteps(
        versions_, branches_.size() > 1, heads, protectedIds, leased,
        [&] { return size.bytes > budget; }, [&](std::uint64_t id) { size.drop(id); },
        [&](const Version& v) { account(v); });
}

}  // namespace supple::model
