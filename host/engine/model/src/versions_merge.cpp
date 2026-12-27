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
        held.try_emplace(version->id);
        std::map<Id, Id> remap;
        for (const Version* step = version; step && step->replayOf;) {
            remap = compose(step->mergeRemap, remap);
            // The last step of a merge stands for the source's head, which it need not replay:
            // the target may have had what followed.
            for (const std::uint64_t of :
                 {step->replayOf, step->parents.size() == 2 ? step->parents[1] : 0})
                if (of && held.try_emplace(of, remap).second) replayed.insert(of);
            // Replays copy earlier steps; never follow a link that does not
            // go back (restore() refuses them, this keeps the walk finite).
            step = step->replayOf < step->id ? this->version(step->replayOf) : nullptr;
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
Id named(Id id, const std::map<Id, Id>& names) {
    const auto found = names.find(id);
    return found == names.end() ? id : found->second;
}

Conflict invalid(std::string message, std::size_t step = 0, std::uint64_t version = 0) {
    return {Conflict::Kind::Invalid, step, version, std::nullopt, std::move(message)};
}

// Where a merge applies a step.
struct MergeTarget {
    const Session& head;
    std::string_view branch;
    const std::map<Id, Id>& remap;  // what the earlier steps' objects are called there
    // Whether the target has or had the object, by its name on the source.
    std::function<bool(Id)> knows;
    // The fields of it that the target changed and the source does not have.
    std::function<std::set<std::string>(Id onSource, Id onTarget)> changed;
};

// What both branches did to one object: null when that does not conflict. `v` is a step of the
// source, `before` the state it changed.
std::optional<std::string> concurrentEdit(const Version& v, const Session& before, const Change& c,
                                          const MergeTarget& to, Id target) {
    if (!to.knows(c.id)) return {};  // created on the branch itself
    const std::string branch(to.branch);
    if (!entryInfo(to.head, target).exists) return " was removed on " + branch + " since the fork";
    const auto theirs = to.changed(c.id, target);
    if (theirs.empty()) return {};
    if (c.op == Change::Op::Remove) return " was changed on " + branch + " since the fork";
    auto mine = changedFields(before, *v.session, c.id);
    if (auto touched = v.squashedFields.find(c.id); touched != v.squashedFields.end())
        mine.insert(touched->second.begin(), touched->second.end());
    std::string both;
    for (const auto& field : mine) {
        if (structural(field) || !theirs.count(field)) continue;
        if (c.id == kProject) {  // both may have set a project field to one value
            const auto ours = objectJson(*v.session, c.id), now = objectJson(to.head, target);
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
        const Id target = named(c.id, to.remap);
        if (auto why = concurrentEdit(v, before, c, to, target))
            conflicts.push_back(
                {Conflict::Kind::ConcurrentEdit, step, v.id, target, target.str() + *why});
    }
}

// For each of the steps that `v` ran again, the fields in which `now` is not what the object `id`
// was after it. In the others it is what the command sets, also where a merge kept that away.
std::vector<std::set<std::string>> notAsFirstRun(const std::map<std::uint64_t, Version>& versions,
                                                 const Version& v, Id id, const json::Value& now) {
    std::vector<std::set<std::string>> out;
    for (const Version* at = &v; at->replayOf && at->replayOf < at->id;) {
        const auto from =
            std::ranges::find(at->mergeRemap, id, &std::map<Id, Id>::value_type::second);
        if (from != at->mergeRemap.end()) id = from->first;
        const auto source = versions.find(at->replayOf);
        if (source == versions.end()) break;
        at = &source->second;
        out.push_back(changedFields(objectJson(*at->session, id), now));
    }
    return out;
}

// A command may also set what it leaves as it was, with all of a dialog's values for instance. That
// changed nothing on the branch, and so what the target made of it stays. `v` is a step of the
// source, `before` the state it changed; `made` is the step on `state` of the target.
Status keepTheirs(const std::map<std::uint64_t, Version>& versions, const Version& v,
                  const Session& before, const Session& state, const MergeTarget& to,
                  Version& made) {
    std::map<Id, json::Value> kept;
    for (const Change& c : made.changes) {
        if (c.op != Change::Op::Update) continue;
        const auto renamed =
            std::ranges::find(to.remap, c.id, &std::map<Id, Id>::value_type::second);
        const Id source = renamed == to.remap.end() ? c.id : renamed->first;
        const auto theirs = to.knows(source) ? to.changed(source, c.id) : std::set<std::string>();
        if (theirs.empty() && !v.replayOf) continue;
        const auto was = objectJson(state, c.id),
                   there = withTargetIds(*v.session, source, to.remap);
        json::Value now = objectJson(*made.session, c.id);
        const auto mine = changedFields(before, *v.session, source);
        const auto fromBranch = changedFields(there, now), wasOther = changedFields(there, was);
        const auto first = notAsFirstRun(versions, v, source, now);
        bool any = false;
        for (const auto& field : changedFields(was, now)) {
            if (structural(field) || mine.contains(field)) continue;
            // Where it became something else than on the branch, it follows from the rest. But a
            // step that was kept from it in an earlier merge still has the command.
            const bool undone =
                theirs.contains(field) &&
                (!fromBranch.contains(field) || std::ranges::any_of(first, [&](const auto& other) {
                    return !other.contains(field);
                }));
            if (!undone && !(v.replayOf && !wasOther.contains(field))) continue;
            any = true;
            if (const auto* value = was.find(field))
                now[field] = *value;
            else
                now.asObject().erase(field);
        }
        if (any) kept.emplace(c.id, std::move(now));
    }
    if (kept.empty()) return okStatus();
    EditTxn txn(*made.session, made.id);
    for (const auto& [id, object] : kept) SUPPLE_TRY(putObject(txn, id, object));
    made.changes = coalesce(made.changes, txn.changes());
    auto session = txn.commit();
    if (!session) return std::move(session).error();
    made.session = std::make_shared<const Session>(std::move(*session));
    return okStatus();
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
                                         std::map<Id, Id>& remap,
                                         const ModuleSize& moduleSize) const {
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
            if (!name(created) || of == v.created.size()) return;
            call(remap, v.created[of++], here);
            result.created.push_back(here);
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
        auto whole = resultOf(v, before, state, id, remap, moduleSize);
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
    nameEdits(versions_, v, invocations);
    out.txn.invocations = std::move(invocations);
    out.txn.coalesceKey.clear();  // a later edit never folds into a merged step
    out.squashedSteps = v.squashedSteps;
    for (const auto& [object, fields] : v.squashedFields)
        out.squashedFields[named(object, remap)] = fields;
    out.replayOf = v.id;
    out.mergeRemap = remap;
    out.changes = std::move(result.changes);
    out.created = std::move(result.created);
    out.session = std::make_shared<const Session>(std::move(result.session));
    // It is run again when this branch is merged, and the one it is from may be gone by then.
    keepNamedStates(out, out.txn.invocations, *v.session);
    return out;
}

// The edits on a branch's line, for what another has of them.
struct VersionStore::Edits {
    struct Made {
        const Version* in;
        std::size_t first;  // of the edit's objects among those that `in` created
        std::uint64_t created;
    };
    const std::map<std::uint64_t, Version>& versions;
    std::map<std::uint64_t, Made> made;
    // Among the steps that the other branch may lack is one of whose edits nothing is known, and
    // one that a merge ran.
    bool unknown = false, merged = false;

    enum class Has : std::uint8_t { None, All, Unclear };
    // Whether the branch has what `step` of another did, and what it calls the objects that the
    // step created.
    Has has(const Version& step, std::map<Id, Id>* names = nullptr) const {
        const auto edits = editsOf(versions, step);
        if (edits.empty()) return merged || step.replayOf ? Has::Unclear : Has::None;
        std::size_t found = 0, at = 0;
        for (const auto& edit : edits) {
            const auto here = made.find(edit.version);
            if (here != made.end() && here->second.created == edit.created) {
                ++found;
                for (std::size_t k = 0; names && k < edit.created; ++k)
                    names->emplace(step.created[at + k],
                                   here->second.in->created[here->second.first + k]);
            }
            at += edit.created;
        }
        if (found == edits.size()) return Has::All;
        return found || (unknown && step.replayOf) ? Has::Unclear : Has::None;
    }
};

VersionStore::Edits VersionStore::edits(std::uint64_t head, const HeldVersions& other) const {
    Edits out{versions_, {}};
    bool shared = false;
    for (const Version* v = version(head); v; v = previous(*v)) {
        shared = shared || other.remap(*this, v->id);
        const auto of = editsOf(versions_, *v);
        if (!shared) {
            out.unknown |= of.empty();
            out.merged |= v->replayOf != 0;
        }
        std::size_t first = 0;
        for (const auto& edit : of) {
            out.made.try_emplace(edit.version, Edits::Made{v, first, edit.created});
            first += edit.created;
        }
    }
    return out;
}

// What a branch did that another lacks, by its own names.
struct VersionStore::OwnEdits {
    std::map<Id, std::set<std::string>> fields;
    // The last state in which both had the same in a field, where that is later than `common`.
    std::map<Id, std::map<std::string, const Session*>> agreed;
    const Session* common = nullptr;

    // The fields that are otherwise now than when both had the same.
    std::set<std::string> changed(Id id, const Session& now) const {
        std::set<std::string> out;
        const auto touched = fields.find(id);
        if (touched == fields.end()) return out;
        const auto later = agreed.find(id);
        std::map<const Session*, std::set<std::string>> since;
        for (const auto& field : touched->second) {
            const Session* then = common;
            if (later != agreed.end())
                if (const auto at = later->second.find(field); at != later->second.end())
                    then = at->second;
            const auto [found, fresh] = since.try_emplace(then);
            if (fresh) found->second = then ? changedFields(*then, now, id) : touched->second;
            if (found->second.contains(field)) out.insert(field);
        }
        return out;
    }
};

VersionStore::OwnEdits VersionStore::ownEdits(std::uint64_t head, const HeldVersions& other,
                                              const Edits& has) const {
    OwnEdits out;
    std::vector<const Version*> steps;
    const Version* v = version(head);
    for (; v && !other.remap(*this, v->id); v = previous(*v)) steps.push_back(v);
    if (v) out.common = v->session.get();
    for (auto it = steps.rbegin(); it != steps.rend(); ++it) {
        const Version& step = **it;
        const Version* before = previous(step);
        if (!before) continue;
        const bool both = has.has(step) == Edits::Has::All;
        for (const Change& c : step.changes) {
            auto fields = changedFields(*before->session, *step.session, c.id);
            if (const auto more = step.squashedFields.find(c.id); more != step.squashedFields.end())
                fields.insert(more->second.begin(), more->second.end());
            if (both)
                for (const auto& field : fields) out.agreed[c.id][field] = step.session.get();
            else
                out.fields[c.id].insert(fields.begin(), fields.end());
        }
    }
    return out;
}

// A merge before any of it counts.
struct VersionStore::Staged {
    std::vector<Version> steps;             // to follow the target's head, oldest first
    std::shared_ptr<const Session> result;  // the state after them
    std::map<Id, Id> remap;
    std::vector<Conflict> conflicts;
    // The source has steps between its own that the target has too, or its line does not lead
    // to one that the target has.
    bool mixed = false;
};

VersionStore::Staged VersionStore::stage(std::string_view from, std::string_view into,
                                         const Replayer& replay, const ArgSchemas& schemas,
                                         std::uint64_t timeMs, const ReplayCheck& check,
                                         const ModuleSize& moduleSize) const {
    Staged out;
    const Branch &src = *lookup(from), &dst = *lookup(into);
    const auto held = heldVersions(dst.head);
    const std::uint64_t fork = forkPoint(src.head, dst.head);
    const auto unmatched = [&] {
        out.conflicts.push_back(
            invalid("cannot match " + std::string(from) + "'s objects on " + std::string(into) +
                        ": the history of its earlier merge is no longer kept; continue "
                        "on a new branch from " +
                        std::string(into),
                    0, src.head));
    };
    // The source's transactions since the newest that the target has (first-parent chain).
    struct Step {
        const Version* version;
        std::optional<std::map<Id, Id>> there;  // the target has it, and calls what it made so
    };
    std::vector<Step> path;
    const Version* base = version(src.head);
    const std::map<Id, Id>* seed = nullptr;
    const auto heldHere = heldVersions(src.head);
    const Edits onTarget = edits(dst.head, heldHere);
    while (!(seed = held.remap(*this, base->id))) {
        std::map<Id, Id> names;
        const auto has = onTarget.has(*base, &names);
        if (has == Edits::Has::None && base->id == fork) break;
        path.push_back({base, {}});
        if (has == Edits::Has::All) path.back().there = std::move(names);
        out.mixed |= has != Edits::Has::None;
        base = has == Edits::Has::Unclear ? nullptr : previous(*base);
        if (!base) {
            out.mixed = true;
            unmatched();
            return out;
        }
    }
    std::reverse(path.begin(), path.end());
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
                unmatched();
                return out;
            }
    }

    out.result = head(into);
    const std::shared_ptr<const Session> before = versions_.at(dst.head).session;
    OwnEdits theirs;
    if (out.mixed) theirs = ownEdits(dst.head, heldHere, edits(src.head, held));
    std::set<Id> taken;  // what the steps that the target has too created
    const MergeTarget target{
        *before, into, out.remap,
        [&](Id id) { return entryInfo(*base->session, id).exists || taken.contains(id); },
        [&](Id here, Id there) -> std::set<std::string> {
            if (out.mixed) return theirs.changed(there, *before);
            if (here == there &&
                entryInfo(*before, there).rev == entryInfo(*base->session, here).rev)
                return {};
            return changedFields(withTargetIds(*base->session, here, out.remap),
                                 objectJson(*before, there));
        }};
    std::size_t common = 0;  // the steps up to the last one that the target has too
    for (std::size_t k = 0; k < path.size(); ++k) {
        const Version& v = *path[k].version;
        if (path[k].there) {
            common = k + 1;
            for (const auto& [here, name] : *path[k].there) {
                taken.insert(here);
                if (here != name)
                    out.remap[here] = name;
                else
                    out.remap.erase(here);
            }
            continue;
        }
        const std::size_t step = out.steps.size();
        addConcurrentEdits(out.conflicts, step, v, *previous(v)->session, target);
        if (!out.conflicts.empty()) return out;
        auto made =
            replayStep(v, *out.result, next_ + step, replay, schemas, out.remap, moduleSize);
        if (!made) {
            const Error& why = made.error();
            out.conflicts.push_back(
                invalid(why.code == "branch.replay" ? why.message : why.toString(), step, v.id));
            return out;
        }
        if (auto kept = keepTheirs(versions_, v, *previous(v)->session, *out.result, target, *made);
            !kept) {
            out.conflicts.push_back(invalid(kept.error().toString(), step, v.id));
            return out;
        }
        if (check)
            if (auto safe = check(v, *made->session, out.remap); !safe) {
                out.conflicts.push_back({Conflict::Kind::ConcurrentEdit, step, v.id, std::nullopt,
                                         safe.error().toString()});
                return out;
            }
        made->parents = {out.steps.empty() ? dst.head : out.steps.back().id};
        made->timeMs = timeMs;
        out.result = made->session;
        out.steps.push_back(std::move(*made));
    }
    if (!out.steps.empty()) out.steps.back().mergeRemap = out.remap;  // it stands for the head
    // The target had the common steps before the source's own, not between them. What they
    // changed has to come out as on the source, but for what the target did to it.
    const Session& asThere = *versions_.at(src.head).session;
    std::set<Id> compared;
    for (std::size_t k = 0; k < common; ++k)
        for (const Change& c : path[k].version->changes) {
            if (!compared.insert(c.id).second) continue;
            const Id there = named(c.id, out.remap);
            const bool here = entryInfo(asThere, c.id).exists;
            bool same = here == entryInfo(*out.result, there).exists;
            if (same && here) {
                auto own = theirs.changed(there, *before);
                // A new object is called, coloured and put by what is free where it is made. That
                // it is still so says nothing.
                if (c.op == Change::Op::Add) {
                    const auto since = changedFields(*path[k].version->session, asThere, c.id);
                    for (const char* chosen : {"name", "color", "x", "y"})
                        if (!since.contains(chosen)) own.insert(chosen);
                }
                for (const auto& field : changedFields(withTargetIds(asThere, c.id, out.remap),
                                                       objectJson(*out.result, there)))
                    same &= structural(field) || own.contains(field);
            }
            // Where it is not, though it was, the target removed it.
            if (same || (here && target.knows(c.id) && !entryInfo(*before, there).exists)) continue;
            out.conflicts.push_back(invalid(there.str() + " depends on the order in which " +
                                                std::string(from) + " and " + std::string(into) +
                                                " changed it",
                                            0, path[k].version->id));
            out.conflicts.back().object = there;
            return out;
        }
    return out;
}

MergeOutcome VersionStore::merge(std::string_view from, std::string_view into,
                                 const Replayer& replay, const ArgSchemas& schemas,
                                 std::uint64_t timeMs, const ReplayCheck& check,
                                 const std::function<void()>& startOver,
                                 const ModuleSize& moduleSize) {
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
    Staged staged = stage(from, into, replay, schemas, timeMs, check, moduleSize);
    std::uint64_t merged = src->head;
    if (staged.mixed && !staged.conflicts.empty()) {
        // The order matters. As it was on the source, the target's own steps come last: it goes
        // on from the source's head, like a target that has nothing of its own.
        if (startOver) startOver();
        Staged turned = stage(into, from, replay, schemas, timeMs, check, moduleSize);
        if (turned.conflicts.empty()) {
            merged = dst.head;
            out.fastForward = true;
            staged = std::move(turned);
            staged.remap.clear();
        } else if (staged.conflicts.front().kind == Conflict::Kind::Invalid) {
            staged.conflicts = std::move(turned.conflicts);
        }
    }
    out.remap = std::move(staged.remap);
    out.conflicts = std::move(staged.conflicts);
    if (!out.conflicts.empty()) return out;
    if (staged.steps.empty()) {
        if (out.fastForward)
            moveTo(src->head, src->allocated);
        else
            out.upToDate = true;  // every step is already on the target
        return out;
    }
    // The last step also records the merged head as a parent, so a later merge of the same
    // branch finds nothing new.
    staged.steps.back().parents.push_back(merged);
    (void)retainedSize();
    for (auto& nv : staged.steps) {
        const std::uint64_t id = nv.id;
        versions_.emplace(id, std::move(nv));
        account(versions_.at(id));
    }
    next_ += staged.steps.size();
    const Counters used = staged.result->next;
    staged.result.reset();  // the budget may let its version go
    moveTo(next_ - 1, used);
    return out;
}

}  // namespace supple::model
