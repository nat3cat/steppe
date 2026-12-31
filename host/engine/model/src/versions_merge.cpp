// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/model/versions.h"

#include "replayed_chains.h"
#include "version_objects.h"
#include "versions_rerun.h"

#include <algorithm>
#include <functional>
#include <iterator>
#include <optional>
#include <set>
#include <utility>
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
    if (auto it = remap.find(original); it != remap.end())
        return isAbsent(it->second) ? std::nullopt : std::optional(it->second);
    if (!shared) return {};
    // First-parent branches never allocate an old item number again. Keep
    // the missing status of a recording removed before the clipboard copy,
    // even if the removal has since been squashed out of undo history.
    if (original.kind == Kind::Item && original.n && original.n < shared->next[Kind::Item])
        return original;
    return entryInfo(*shared, original).exists ? std::optional(original) : std::nullopt;
}

std::optional<Id> VersionStore::Correspondence::now(const Session& head, Id noted) const {
    if (const auto here = match(noted)) return here;
    return entryInfo(head, noted).exists ? std::nullopt : std::optional(noted);
}

bool VersionStore::sameIds(std::uint64_t from) const {
    const auto current = headVersion(current_);
    const auto* then = version(from);
    if (const auto move = lastMove(from); descends(current, move) || descends(move, current))
        return true;
    if (!then) return false;
    const auto ids = correspondence(from);
    const Session& now = *versions_.at(current).session;
    bool same = true;
    forEachCollection(*then->session, [&](const auto& objects) {
        for (const auto& entry : objects) same = same && ids.now(now, entry.id) == entry.id;
    });
    return same;
}

VersionStore::Correspondence VersionStore::correspondence(std::uint64_t from) const {
    return correspondence(from, headVersion(current_));
}

VersionStore::Correspondence VersionStore::correspondence(std::uint64_t from,
                                                          std::uint64_t to) const {
    if (!version(to)) return {};
    const auto there = versions_.at(to).session;
    if (!version(from)) {
        // What a merge took from it is told by that merge.
        const auto held = heldVersions(to);
        const auto* ids = held.remap(*this, from);
        if (!ids) return {};
        return {to == headVersion(current_) ? head() : there, *ids};
    }
    to = lastMove(to);
    const auto noted = versions_.at(from).session;
    from = lastMove(from);
    if (descends(to, from)) return {noted, {}};
    if (descends(from, to)) return {there, {}};

    Correspondence out;
    const auto destination = heldVersions(to);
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
                        if (isAbsent(mapped)) continue;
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
    matchReplay(to, heldVersions(from), true);
    return out;
}

namespace {
Conflict invalid(std::string message, std::size_t step = 0, std::uint64_t version = 0) {
    return {Conflict::Kind::Invalid, step, version, std::nullopt, std::move(message)};
}

// What the source calls an object of the target. None: the target alone has it.
std::optional<Id> onSource(Id target, const std::map<Id, Id>& remap) {
    const auto renamed = std::ranges::find(remap, target, &std::map<Id, Id>::value_type::second);
    if (renamed != remap.end()) return renamed->first;
    return remap.contains(target) ? std::nullopt : std::optional(target);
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
    IsGone dead;  // whether the source has removed it by now
    // It as both had it, by the target's names; null if a step of both made it.
    std::function<json::Value(Id onSource)> was;

    bool gone(Id there) const { return !entryInfo(head, there).exists; }
    // What the target changed but for what followed from objects that it has removed.
    std::set<std::string> kept(Id here, Id there, const IsGone& removed) const {
        auto fields = changed(here, there);
        if (fields.empty()) return fields;
        const json::Value before = was(here), now = objectJson(head, there);
        if (before.isObject())
            std::erase_if(fields, [&](const auto& field) {
                return onlyLost(before.find(field), now.find(field), removed);
            });
        return fields;
    }
};

// What both branches did to one object: null when that does not conflict. `v` is a step of the
// source, `before` the state it changed. `agreed`: both have removed something that it changed, and
// what followed from that is no conflict.
std::optional<std::string> concurrentEdit(const Version& v, const Session& before, const Change& c,
                                          const MergeTarget& to, Id target, bool agreed) {
    if (!to.knows(c.id) && !isAbsent(target)) return {};  // created on the branch itself
    const std::string branch(to.branch);
    const auto mine = [&] {
        auto fields = changedFields(before, *v.session, c.id);
        if (auto touched = v.squashedFields.find(c.id); touched != v.squashedFields.end())
            fields.insert(touched->second.begin(), touched->second.end());
        return fields;
    };
    // What the step itself removed. From something else that is gone by now it was taken for a
    // reason.
    const auto lost = [&](Id id) {
        return entryInfo(before, id).exists && !entryInfo(*v.session, id).exists && to.dead(id) &&
               to.gone(named(id, to.remap));
    };
    const auto followed = [&](const std::string& field) {
        return onlyLost(objectJson(before, c.id).find(field),
                        objectJson(*v.session, c.id).find(field), lost);
    };
    if (to.gone(target)) {
        // Only named, or what both have removed was taken out of it.
        if (c.op == Change::Op::Update && std::ranges::all_of(mine(), followed)) return {};
        if (isAbsent(target)) return std::string(kNotCopied);
        return " was removed on " + branch + " since the fork";
    }
    if (c.op == Change::Op::Remove) {
        if (to.kept(c.id, target, [&](Id id) { return to.gone(id); }).empty()) return {};
        return " was changed on " + branch + " since the fork";
    }
    const auto theirs = agreed ? to.kept(c.id, target,
                                         [&](Id id) {
                                             const auto here = onSource(id, to.remap);
                                             return to.gone(id) && here && to.dead(*here);
                                         })
                               : to.changed(c.id, target);
    if (theirs.empty()) return {};
    std::string both;
    for (const auto& field : mine()) {
        if (structural(field) || !theirs.count(field)) continue;
        if (c.id == kProject || agreed) {  // both may have set a project field to one value
            const auto ours = withTargetIds(*v.session, c.id, to.remap),
                       now = objectJson(to.head, target);
            const auto *x = ours.find(field), *y = now.find(field);
            if (x && y ? *x == *y : agreed && !x && !y) continue;
            if (agreed && followed(field)) continue;
        }
        both += (both.empty() ? "" : ", ") + field;
    }
    if (both.empty()) return {};
    return ": both branches changed " + both;
}

// The objects a step changed that the target also changed since the fork, in the same
// (non-structural) field, or removed; and those it removes that the target changed. `agreed` gets
// those that the source has removed as well by now: they are none unless the step can't do without.
void addConcurrentEdits(std::vector<Conflict>& conflicts, std::vector<Conflict>& agreed,
                        std::size_t step, const Version& v, const Session& before,
                        const MergeTarget& to) {
    const auto removedToo = [&](const Change& c) {
        return c.op != Change::Op::Add && to.dead(c.id) && to.gone(named(c.id, to.remap));
    };
    const bool any = std::ranges::any_of(v.changes, removedToo);
    for (const Change& c : v.changes) {
        if (c.op == Change::Op::Add) continue;
        const Id target = named(c.id, to.remap);
        const auto why = concurrentEdit(v, before, c, to, target, any);
        if (!why) continue;
        Conflict out{Conflict::Kind::ConcurrentEdit, step, v.id, target, target.str() + *why};
        if (isAbsent(target)) {
            out.object.reset();
            out.message = c.id.str() + *why;
        }
        (removedToo(c) ? agreed : conflicts).push_back(std::move(out));
    }
}

// What a step removes takes along what is on it, on the target also what the source never had
// there. `made` is the step on the target.
void addTakenAlong(std::vector<Conflict>& conflicts, std::size_t step, const Version& v,
                   const MergeTarget& to, const Version& made) {
    for (const Change& c : made.changes) {
        if (c.op != Change::Op::Remove || !entryInfo(to.head, c.id).exists) continue;
        const auto source = onSource(c.id, made.mergeRemap);
        const bool known = source && to.knows(*source);
        if (known && to.kept(*source, c.id, [&](Id id) { return to.gone(id); }).empty()) continue;
        conflicts.push_back(
            {Conflict::Kind::ConcurrentEdit, step, v.id, c.id,
             c.id.str() + " was " + (known ? "changed" : "added") + " on " +
                 std::string(to.branch) +
                 " since the fork, and the other branch removed what it belongs to"});
    }
    // An item or a clip stands for its takes and what they play.
    const auto part = [](const Conflict& one) {
        const Kind kind = one.object->kind;
        return kind == Kind::Take || kind == Kind::Media || kind == Kind::Midi;
    };
    if (!std::ranges::all_of(conflicts, part)) std::erase_if(conflicts, part);
}

// What a step sets may be as it was on the source, although it is not known that it only names it
// (VersionStore::leftOut): what the target made of it stays. `v` is a step of the source, `before`
// the state it changed; `made` is the step on `state` of the target.
Status keepTheirs(const Version& v, const Session& before, const Session& state,
                  const MergeTarget& to, Version& made) {
    std::map<Id, json::Value> kept;
    for (const Change& c : made.changes) {
        if (c.op != Change::Op::Update) continue;
        const auto source = onSource(c.id, made.mergeRemap);
        if (!source) continue;
        const auto theirs = to.knows(*source) ? to.changed(*source, c.id) : std::set<std::string>();
        const auto was = objectJson(state, c.id);
        json::Value now = objectJson(*made.session, c.id);
        const auto there = withTargetIds(*v.session, *source, made.mergeRemap);
        const auto mine = changedFields(before, *v.session, *source);
        const auto fromBranch = changedFields(there, now), notYet = changedFields(there, was);
        bool any = false;
        for (const auto& field : changedFields(was, now)) {
            if (structural(field) || mine.contains(field)) continue;
            // Where it became something else than on the branch, it follows from the rest. Where it
            // was as it is there after the step, it stays.
            if (notYet.contains(field) && (!theirs.contains(field) || fromBranch.contains(field)))
                continue;
            any = true;
            if (const auto* value = was.find(field))
                now[field] = *value;
            else
                now.asObject().erase(field);
        }
        if (any) kept.emplace(c.id, std::move(now));
    }
    if (kept.empty()) return okStatus();
    return amend(made, [&](EditTxn& txn) -> Status {
        for (const auto& [id, object] : kept) SUPPLE_TRY(putObject(txn, id, object));
        return okStatus();
    });
}
}  // namespace

namespace {
// An object's ID without its number, or a rack module's knob or port without the module's.
std::string unnumbered(const std::string& text) {
    const auto end = text.find('.');
    const auto id = Id::parse(text.substr(0, end));
    return !id ? text : text.substr(0, 3) + (end == std::string::npos ? "" : text.substr(end));
}

// Whether two commands' arguments may be the same but for what each branch calls its objects. One
// may lack some (VersionStore::leftOut).
bool alike(const json::Value& a, const json::Value& b) {
    if (a.isString() && b.isString()) return unnumbered(a.asString()) == unnumbered(b.asString());
    if (a.isArray() && b.isArray()) return std::ranges::equal(a.asArray(), b.asArray(), alike);
    if (!a.isObject() || !b.isObject()) return a == b;
    return std::ranges::all_of(a.asObject(), [&](const auto& member) {
        const auto* other = b.find(member.key);
        return !other || alike(member.value, *other);
    });
}
bool sameCall(const Invocation& a, const Invocation& b) {
    return a.command == b.command && alike(a.args, b.args);
}

// Whether `joined`, which stands for several steps, may have `step` among them.
bool mayHold(const Version& joined, const Version& step) {
    const auto& all = joined.txn.invocations;
    auto at = all.begin();
    for (const Invocation& call : step.txn.invocations) {
        at = std::find_if(at, all.end(), [&](const auto& one) { return sameCall(one, call); });
        if (at == all.end()) return false;
        ++at;
    }
    return true;
}
bool mayShare(const Version& a, const Version& b) {
    return std::ranges::any_of(a.txn.invocations, [&](const auto& call) {
        return std::ranges::any_of(b.txn.invocations,
                                   [&](const auto& other) { return sameCall(call, other); });
    });
}
}  // namespace

// The edits on a branch's line, for what another has of them.
struct VersionStore::Edits {
    struct Made {
        const Version* in;
        std::size_t first;  // of the edit's objects among those that `in` created
        std::uint64_t created;
    };
    const std::map<std::uint64_t, Version>& versions;
    std::map<std::uint64_t, Made> made;
    // The steps since the two lines parted, and whether a merge ran any of them. Of some
    // that were joined it isn't known which edits they were.
    struct Own {
        const Version* step;
        bool known;
    };
    std::vector<Own> steps;
    bool merged = false;

    enum class Has : std::uint8_t { None, All, Unclear };
    // What a branch has of a step that another has too.
    struct Same {
        std::map<Id, Id> names;          // of the objects that the step created
        std::vector<const Version*> in;  // the branch's steps that did it
    };
    // Whether the branch has what `step` of another did.
    Has has(const Version& step, Same* same = nullptr) const {
        const auto edits = editsOf(versions, step);
        if (edits.empty()) {
            // The two can have the same only from a merge, which ran the same commands.
            const bool some =
                (merged || step.replayOf) && std::ranges::any_of(steps, [&](const Own& own) {
                    return own.known ? mayHold(step, *own.step) : mayShare(step, *own.step);
                });
            return some ? Has::Unclear : Has::None;
        }
        std::size_t found = 0, at = 0;
        for (const auto& edit : edits) {
            const auto here = made.find(edit.version);
            if (here != made.end() && here->second.created == edit.created) {
                ++found;
                const Version& in = *here->second.in;
                for (std::size_t k = 0; same && k < edit.created; ++k)
                    same->names.emplace(step.created[at + k], in.created[here->second.first + k]);
                if (same) same->in.push_back(&in);
            }
            at += edit.created;
        }
        if (found == edits.size()) return Has::All;
        if (found) return Has::Unclear;
        const bool some = step.replayOf && std::ranges::any_of(steps, [&](const Own& own) {
                              return !own.known && mayHold(*own.step, step);
                          });
        return some ? Has::Unclear : Has::None;
    }
};

VersionStore::Edits VersionStore::edits(std::uint64_t head, const HeldVersions& other) const {
    Edits out{versions_, {}, {}};
    bool parted = true;
    for (const Version* v = version(head); v; v = previous(*v)) {
        parted = parted && (!other.versions.contains(v->id) || other.replayed.contains(v->id));
        const auto of = editsOf(versions_, *v);
        if (parted) {
            out.steps.push_back({v, !of.empty()});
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
    struct Agreed {
        const Session* made = nullptr;  // that in which a step of both made the object
        std::map<std::string, const Session*> fields;
        const Session* of(const std::string& field) const {
            const auto at = fields.find(field);
            return at == fields.end() ? made : at->second;
        }
    };
    std::map<Id, Agreed> agreed;
    const Session* common = nullptr;

    // The fields that are otherwise now than when both had the same.
    std::set<std::string> changed(Id id, const Session& now) const {
        std::set<std::string> out;
        const auto touched = fields.find(id);
        if (touched == fields.end()) return out;
        const auto later = agreed.find(id);
        std::map<const Session*, std::set<std::string>> since;
        for (const auto& field : touched->second) {
            const Session* then = later == agreed.end() ? nullptr : later->second.of(field);
            if (!then) then = common;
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
            if (both && c.op == Change::Op::Add)
                out.agreed[c.id] = {step.session.get(), {}};
            else if (both)
                for (const auto& field : fields)
                    out.agreed[c.id].fields[field] = step.session.get();
            else
                out.fields[c.id].insert(fields.begin(), fields.end());
        }
    }
    return out;
}

// A merge before any of it counts.
struct VersionStore::Staged {
    std::vector<Version> steps;             // to follow the target's head, oldest first
    std::vector<const Version*> lacked;     // the source's that they are, and those not run yet
    std::shared_ptr<const Session> result;  // the state after them
    std::map<Id, Id> remap;
    std::vector<Conflict> conflicts;
    // The source has steps between its own that the target has too, or its line does not lead
    // to one that the target has.
    bool mixed = false;
    // Then what was heard on the source may be heard otherwise: a value of the target followed from
    // one that the source had set before they could.
    bool reordered = false;
    // Or a step that both have copied something on the source and not on the target, which got the
    // original later.
    bool fewer = false;
};

VersionStore::Staged VersionStore::stage(std::string_view from, std::string_view into,
                                         const Run& run, std::uint64_t timeMs) const {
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
        std::optional<Edits::Same> there;  // the target has it
    };
    std::vector<Step> path;
    const Version* base = version(src.head);
    const std::map<Id, Id>* seed = nullptr;
    const auto heldHere = heldVersions(src.head);
    const Edits onTarget = edits(dst.head, heldHere);
    while (!(seed = held.remap(*this, base->id))) {
        Edits::Same same;
        const auto has = onTarget.has(*base, &same);
        if (has == Edits::Has::None && base->id == fork) break;
        path.push_back({base, {}});
        if (has == Edits::Has::All) path.back().there = std::move(same);
        out.mixed |= has != Edits::Has::None;
        if (has == Edits::Has::Unclear) {
            const std::string source(from), here(into);
            out.conflicts.push_back(invalid("cannot tell which steps of " + source + " are on " +
                                                here + " already; continue on a new branch from " +
                                                here,
                                            0, base->id));
            return out;
        }
        base = previous(*base);
        if (!base) {
            out.mixed = true;
            unmatched();
            return out;
        }
    }
    std::reverse(path.begin(), path.end());
    for (const Step& step : path)
        if (!step.there) out.lacked.push_back(step.version);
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
    std::optional<OwnEdits> known;
    const auto theirs = [&]() -> const OwnEdits& {
        if (!known) known = ownEdits(dst.head, heldHere, edits(src.head, held));
        return *known;
    };
    std::set<Id> taken;  // what the steps that the target has too created
    const Session& asThere = *versions_.at(src.head).session;
    const IsGone dead = [&](Id id) { return !entryInfo(asThere, id).exists; };
    const MergeTarget target{
        *before,
        into,
        out.remap,
        [&](Id id) {
            return isAbsent(id) || entryInfo(*base->session, id).exists || taken.contains(id);
        },
        [&](Id here, Id there) -> std::set<std::string> {
            if (out.mixed) return theirs().changed(there, *before);
            if (here == there &&
                entryInfo(*before, there).rev == entryInfo(*base->session, here).rev)
                return {};
            auto fields = changedFields(withTargetIds(*base->session, here, out.remap),
                                        objectJson(*before, there));
            // A step may have left something else here than on the source, such as a free place or
            // name. Only what the target made of that is its change.
            if (!fields.empty() && !held.replayed.empty()) {
                const auto own = theirs().changed(there, *before);
                std::erase_if(fields, [&](const auto& field) { return !own.contains(field); });
            }
            return fields;
        },
        dead,
        [&](Id here) { return withTargetIds(*base->session, here, out.remap); }};
    std::size_t common = path.size();  // the steps up to the last one that the target has too
    while (common > 0 && !path[common - 1].there) --common;
    std::map<Id, std::set<std::string>>
        further;  // what those before it did more than on the source
    std::vector<PathStep> line;
    std::map<Id, Id> later;  // what the common steps to come have created is called
    for (const Step& step : path) {
        line.push_back({*previous(*step.version)->session, *step.version, step.there.has_value()});
        if (step.there) later.insert(step.there->names.begin(), step.there->names.end());
    }
    // What the target calls the copies that a merge made on the source beside those of the step it
    // ran: it may have made them here as well.
    const auto copiesOnBoth = [&](const Version& v, const Edits::Same& same) {
        const auto beside = [](const Version& step) {
            auto extras = extrasOf(step);
            for (const Id id : step.created) extras.erase(id);
            return extras;
        };
        std::map<Id, Id> names, here;
        for (const Version* in : same.in) here.merge(beside(*in));
        const auto copies = beside(v);
        std::size_t lacked = v.created.size() + copies.size();  // after those that `v` lacks
        for (const auto& [copy, of] : copies) {
            const auto found = std::ranges::find_if(here, [&](const auto& other) {
                return other.first.kind == copy.kind && other.second == named(of, out.remap);
            });
            names.emplace(copy, found != here.end() ? found->first
                                : isAbsent(copy)    ? copy
                                                    : lackedBy(v.id, ++lacked, copy.kind));
            if (found != here.end())
                here.erase(found);
            else  // the source has more of what both have
                out.fewer |= entryInfo(asThere, copy).exists &&
                             entryInfo(*out.result, named(of, out.remap)).exists;
        }
        return names;
    };
    for (std::size_t k = 0; k < path.size(); ++k) {
        const Version& v = *path[k].version;
        if (path[k].there) {
            for (const auto& names : {path[k].there->names, copiesOnBoth(v, *path[k].there)})
                for (const auto& [here, name] : names) {
                    taken.insert(here);
                    if (here != name)
                        out.remap[here] = name;
                    else
                        out.remap.erase(here);
                }
            continue;
        }
        const std::size_t step = out.steps.size();
        std::vector<Conflict> agreed;
        addConcurrentEdits(out.conflicts, agreed, step, v, *previous(v)->session, target);
        if (!out.conflicts.empty()) return out;
        auto again = rerunStep(v, *out.result, next_ + step, run, out.remap, dead);
        if (!again && !agreed.empty()) {
            out.conflicts = std::move(agreed);
            return out;
        }
        if (!again) {
            const Error& why = again.error();
            out.conflicts.push_back(
                invalid(why.code == "branch.replay" ? why.message : why.toString(), step, v.id));
            return out;
        }
        Version& made = again->made;
        out.remap = made.mergeRemap;
        addTakenAlong(out.conflicts, step, v, target, made);
        if (!out.conflicts.empty()) return out;
        if (k < common)
            for (auto& [id, fields] : again->further) further[id].merge(fields);
        if (!again->sure)
            if (auto kept = keepTheirs(v, *previous(v)->session, *out.result, target, made);
                !kept) {
                out.conflicts.push_back(invalid(kept.error().toString(), step, v.id));
                return out;
            }
        if (auto kept = keepOrder(std::span(line).subspan(k), later, *out.result, made); !kept) {
            out.conflicts.push_back(invalid(kept.error().toString(), step, v.id));
            return out;
        }
        if (run.check)
            if (auto safe = run.check(v, *made.session, out.remap); !safe) {
                out.conflicts.push_back({Conflict::Kind::ConcurrentEdit, step, v.id, std::nullopt,
                                         safe.error().toString()});
                return out;
            }
        made.parents = {out.steps.empty() ? dst.head : out.steps.back().id};
        made.timeMs = timeMs;
        out.result = made.session;
        out.steps.push_back(std::move(made));
    }
    if (!out.steps.empty()) out.steps.back().mergeRemap = out.remap;  // it stands for the head
    // A step may have made copies on one of the two that the other lacks. A field that names one,
    // such as the take that is heard, is otherwise there.
    const auto namesLacking = [&](const json::Value& object, const std::string& field) {
        const auto* value = object.find(field);
        return value && std::ranges::any_of(idsIn(*value), [&](Id id) {
                   const auto there = onSource(id, out.remap);
                   return isAbsent(id) || !there || !entryInfo(asThere, *there).exists;
               });
    };
    // The target had the common steps before the source's own, not between them. What they
    // changed has to come out as on the source, but for what the target did to it.
    std::set<Id> compared;
    for (std::size_t k = 0; k < common; ++k)
        for (const Change& c : path[k].version->changes) {
            if (!compared.insert(c.id).second) continue;
            const Id there = named(c.id, out.remap);
            const bool here = entryInfo(asThere, c.id).exists;
            bool same = here == entryInfo(*out.result, there).exists;
            if (same && here) {
                const auto own = theirs().changed(there, *before);
                // What a new object got by itself, and still has, says nothing.
                const bool added = c.op == Change::Op::Add;
                const auto since = added ? changedFields(*path[k].version->session, asThere, c.id)
                                         : std::set<std::string>();
                const auto source = withTargetIds(asThere, c.id, out.remap),
                           result = objectJson(*out.result, there);
                // Nor what neither has changed: an earlier merge left them with a value each.
                const auto newThere = changedFields(*base->session, asThere, c.id),
                           newHere = changedFields(*before, *out.result, there);
                for (const auto& field : changedFields(source, result))
                    same &= structural(field) || own.contains(field) ||
                            (!newThere.contains(field) && !newHere.contains(field)) ||
                            namesLacking(source, field) || namesLacking(result, field) ||
                            (added && chosenWhereMade(field) && !since.contains(field));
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
    std::map<Id, Id> back;
    for (const auto& [a, b] : out.remap) back.emplace(b, a);
    for (const auto& [there, fields] : further) {
        const Id here = named(there, back);
        if (!target.knows(here) || !entryInfo(asThere, here).exists) continue;
        const auto own = theirs().changed(there, *before);
        for (const auto& field :
             changedFields(withTargetIds(asThere, here, out.remap), objectJson(*out.result, there)))
            out.reordered |= fields.contains(field) && !structural(field) && !own.contains(field);
    }
    return out;
}

MergeOutcome VersionStore::merge(std::string_view from, std::string_view into,
                                 const Replayer& replay, const CommandShapes& shapes,
                                 std::uint64_t timeMs, const ReplayCheck& check,
                                 const Attempt& attempt, const ModuleSize& moduleSize) {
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
    // What `names` calls the target's objects otherwise, for a target that goes over to the
    // source's line.
    const auto renumber = [&](const std::map<Id, Id>& names) {
        for (const auto& [was, is] : names)
            if (was != is && !isAbsent(is) &&
                entryInfo(*versions_.at(dst.head).session, was).exists)
                out.renumbered.emplace(was, is);
    };
    if (fork == dst.head) {
        const auto held = heldVersions(src->head);
        if (const auto* names = held.remap(*this, dst.head)) renumber(*names);
        moveTo(src->head, src->allocated);
        out.fastForward = true;
        return out;
    }
    std::map<std::uint64_t, std::optional<std::vector<MadeObject>>> objects;
    const Run run{replay, shapes, check, attempt, moduleSize, objects};
    const auto startOver = attempt ? attempt() : std::function<void()>();
    Staged staged = stage(from, into, run, timeMs);
    std::uint64_t merged = src->head;
    const auto differs = [](const Staged& one) { return one.reordered || one.fewer; };
    if (staged.mixed && (!staged.conflicts.empty() || differs(staged))) {
        // The order matters. As it was on the source, the target's own steps come last: it goes
        // on from the source's head, like a target that has nothing of its own.
        if (startOver) startOver();
        Staged turned = stage(into, from, run, timeMs);
        // A copy that the target has made must not go for that.
        if (turned.conflicts.empty() &&
            !(staged.conflicts.empty() ? differs(turned) : turned.fewer)) {
            merged = dst.head;
            out.fastForward = true;
            staged = std::move(turned);
            renumber(std::exchange(staged.remap, {}));
        } else if (staged.conflicts.empty()) {  // neither has it all as it was
            if (startOver) startOver();
            staged = stage(from, into, run, timeMs);
        } else if (staged.conflicts.front().kind == Conflict::Kind::Invalid &&
                   !turned.conflicts.empty() && turned.conflicts.front().object &&
                   turned.conflicts.front().kind == Conflict::Kind::ConcurrentEdit) {
            // What both changed says more. It is told as for the merge that was asked for: by the
            // target's names, and as the source's step.
            staged.conflicts = std::move(turned.conflicts);
            for (Conflict& c : staged.conflicts) {
                const Id there = *c.object;
                c.object = onSource(there, turned.remap);
                if (c.object) c.message.replace(0, there.str().size(), c.object->str());
                const auto step = std::ranges::find_if(staged.lacked, [&](const Version* v) {
                    return std::ranges::find(v->changes, there, &Change::id) != v->changes.end();
                });
                if (step == staged.lacked.end()) continue;
                c.step = static_cast<std::size_t>(step - staged.lacked.begin());
                c.version = (*step)->id;
            }
        }
    }
    out.remap = std::move(staged.remap);
    std::erase_if(out.remap, [](const auto& name) { return isAbsent(name.second); });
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
