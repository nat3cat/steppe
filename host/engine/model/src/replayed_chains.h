// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The order of plug-ins in chains that two branches have added to.
#pragma once
#include <map>
#include <set>
#include <span>
#include <string>

#include "supple/model/versions.h"

namespace supple::model {

struct PathStep {
    const Session& before;
    const Version& step;
    bool common;  // the target has it as well
};

// A plug-in that a step put into a chain or moved there gets the place it has on the branch,
// between the same others: at the end, or at the same number, would be elsewhere in a chain that
// has more here. What was here already, in `state`, keeps its order. `line` is the step with those
// after it on its branch, and `made` the step here. What the common ones brought there later is
// between the same as well; `later` says what that is called here.
Status keepOrder(std::span<const PathStep> line, const std::map<Id, Id>& later,
                 const Session& state, Version& made);

// The chains in which `made`, the step on `state`, has moved a plug-in that `step` left in its
// place on its branch, where it had the state `before`: the fields of the target's objects.
std::map<Id, std::set<std::string>> movedFurther(const Session& before, const Version& step,
                                                 const Session& state, const Version& made);

}  // namespace supple::model
