// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The steps of a branch that an older build made, run again by this one: in a build
// before 2.33 a take that did not keep its pitch did not play its stretch markers, and in one
// before 2.32 (warpsAsNow) neither did a loop, and each part of a warped take was stretched by
// itself.
#pragma once

#include <map>

#include "supple/model/versions.h"

namespace supple::model {

// Where a step is run again: from `branchBefore` to `branchAfter` there, from
// `before` to `step` here. `remap` says what the branch's objects are called here.
struct ReplayedStep {
    const Session& branchBefore;
    const Session& branchAfter;
    const Session& before;
    const std::map<Id, Id>& remap;
    std::optional<int> minor;  // Invocation::minor of its oldest command
    // What the branch's `there` is called here.
    Id here(Id there) const {
        const auto found = remap.find(there);
        return found == remap.end() ? there : found->second;
    }
};
// Ends a transaction that began with what the step made: its changes are the step's too.
Status changeStep(Replayed& step, EditTxn& txn);
// Whether the step left its branch as it was: it edited stretch markers that nobody heard. Those
// are nowhere any more, and so it cannot run.
bool editedNothing(const Session& branchBefore, const Version& step);
// Makes the takes sound as they do on the branch, whose states are read as an older
// file's (migration.cpp): takes the stretch markers off those that no longer played them after
// the step, gives them back to those that play them again, and marks the files of those that are
// not to be stretched as one (kRecordingUnknown), or takes the mark off when the step did.
Status keepWarps(const ReplayedStep& at, Replayed& step);

}  // namespace supple::model
