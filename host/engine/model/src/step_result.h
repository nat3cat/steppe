// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A step of a branch brought over by what it left there, for one whose commands can't be run again
// to the same end (kTakeResult).
#pragma once

#include "replayed_removals.h"
#include "supple/model/versions.h"

namespace supple::model {

// Does to `target` what `step`, made from `before`, did to its objects: adds, changes and removes
// them, each field that the step changed as the branch has it. Of a list to which both sides add,
// such as a track's effects, it takes over what the step added and removed. New modules go beside
// those that the target has put where they were on the branch, as far as `size` tells. `remap`
// follows what the branch's objects are called on the target, and gets the new ones. With `dead`,
// the target has removed something that by now the branch does not have either: then what it does
// not have is left out.
Result<Replayed> resultOf(const Version& step, const Session& before, const Session& target,
                          std::uint64_t version, std::map<Id, Id>& remap, const ModuleSize& size,
                          const IsGone* dead = nullptr);

}  // namespace supple::model
