// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Objects of a session by id, whatever their kind, and the steps between versions: what
// VersionStore's parts share.
#pragma once
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "supple/model/versions.h"

namespace supple::model {
bool sameMediaFile(const MediaSource& a, const MediaSource& b);

// Coalesces two change lists (a then b) per object, like EditTxn does.
std::vector<Change> coalesce(const std::vector<Change>& a, const std::vector<Change>& b);

// The entry for `id` in whichever collection holds its kind.
struct EntryInfo {
    bool exists = false;
    std::uint64_t rev = 0;
};
EntryInfo entryInfo(const Session& s, Id id);

// The object's JSON form (null when absent), for field-level comparisons.
json::Value objectJson(const Session& s, Id id);
// Makes the object `id` of the transaction's session what objectJson() says.
Status putObject(EditTxn& txn, Id id, const json::Value& object);
void removeObject(EditTxn& txn, Id id);
// Changes the state that a version stands for, as a part of its step.
Status amend(Version& made, const std::function<Status(EditTxn&)>& change);
std::set<std::string> changedFields(const json::Value& a, const json::Value& b);
std::set<std::string> changedFields(const Session& before, const Session& after, Id id);

// Structural lists that a replayed command recomputes on the target (a track
// added on each side appends to the parent's children on both): never a
// conflict by themselves.
bool structural(const std::string& field);

// `here` with what a step added to such a list and without what it took out: before it was `was`,
// after it `now`. What the step put at the end goes there, and else behind what it follows on its
// branch.
json::Value listWith(const json::Value* here, const json::Value* was, const json::Value* now);

// What a command that creates an object chooses by what is free where it runs: in a merge that says
// nothing until somebody sets it.
bool chosenWhereMade(const std::string& field);

// Whether a command's arguments name an object.
bool names(const json::Value& args, const std::string& id);

// Every ID in a command's arguments, also that of a module in the name of its port.
std::set<Id> idsIn(const json::Value& args);

// absent() for the `nth` object that the step `id` of a merge does not make: nothing else in the
// store is called that, so a merge further on knows which it is where that is not absent.
Id lackedBy(std::uint64_t id, std::size_t nth, Kind kind);

// Said of an object of a branch that has absent() as its name on the target.
inline constexpr std::string_view kNotCopied =
    " of its branch, a copy of something that is not here";

// What `id` is called by `names`, which has only what changes its name.
Id named(Id id, const std::map<Id, Id>& names);
// `inner`, then `outer`.
std::map<Id, Id> compose(const std::map<Id, Id>& inner, const std::map<Id, Id>& outer);

// An object of `s` as JSON, its ID fields (not names or other text) rewritten
// through `remap`: a branch object as it reads with the target's IDs.
json::Value withTargetIds(const Session& s, Id id, const std::map<Id, Id>& remap);

// Drops the plug-in states that no plug-in of `s` has. With `before`, the session that `s` was
// made from, one that it lacks stays: a step names every state it brought, also one it then
// replaced, and a merge runs the step again.
void dropUnusedStates(Session& s, const Session* before = nullptr);
// Gives `step` the states of `from` that `calls` name, which it lacks.
void keepNamedStates(Version& step, const std::vector<Invocation>& calls, const Session& from);
// `folded` goes into `step`, which takes its invocations over, and with them the states they name.
// `step` may name one itself that only `folded` has.
void takeNamedStates(Version& step, const Version& folded);

// The edits that `step` stands for, oldest first. None: an older build joined them, and which they
// were is not known.
std::vector<Invocation::Edit> editsOf(const std::map<std::uint64_t, Version>& versions,
                                      const Version& step);
// Writes them on the step's invocations, before these go into another step.
void nameEdits(const std::map<std::uint64_t, Version>& versions, const Version& step,
               std::vector<Invocation>& invocations);

// `from` and every version they descend from, by any parent. An id `versions` no longer holds is
// included, and ends its line.
std::set<std::uint64_t> reachableFrom(const std::map<std::uint64_t, Version>& versions,
                                      std::vector<std::uint64_t> from);

// Combines each unprotected linear step into its only child, oldest first,
// while `more()` holds. The child keeps its end snapshot and takes the
// combined replay log, changes, created IDs and the fields both touched.
// Roots, merges and `exact` children (leased snapshots) stay as they are, and a
// step that a merge ran is not joined with one that was done here.
// The states that the log names go with it if a merge may `rerun` it. `heads` are the branches'.
void squashSteps(std::map<std::uint64_t, Version>& versions, bool rerun,
                 const std::set<std::uint64_t>& heads, const std::set<std::uint64_t>& protectedIds,
                 const std::function<bool(const Version&)>& exact,
                 const std::function<bool()>& more,
                 const std::function<void(std::uint64_t)>& dropped,
                 const std::function<void(const Version&)>& added);
}  // namespace supple::model
