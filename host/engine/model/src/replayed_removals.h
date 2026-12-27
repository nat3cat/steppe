// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Steps of a branch about objects that the target of a merge has removed. If the branch has removed
// them as well by now, the two agree: such a step has nothing left to do about them, or only what
// went with it beside them.
#pragma once
#include <functional>
#include <map>
#include <optional>
#include <vector>

#include "supple/model/versions.h"

namespace supple::model {

using IsGone = std::function<bool(Id)>;

// Whether all that happened to a field is that it lost what is gone. What stands now for one that
// is, such as the take that is heard, was not chosen either.
bool onlyLost(const json::Value* was, const json::Value* now, const IsGone& gone);

// A command's arguments without what is gone, where they list several objects. None: it is about
// one that is gone, or about none but such.
std::optional<json::Value> withoutGone(const json::Value& args, const json::Value& schema,
                                       const IsGone& gone);

// What a step did to `objects` between two states of its branch. `names` are what those of `to` are
// called in `from`; `dead` are those that the branch does not have any more.
struct StepDone {
    const Session& from;
    const Session& to;
    const std::map<Id, Id>& names;
    std::vector<Id> objects;
    const IsGone& dead;
};

// What of it `here` lacks, where the branch's objects have other `names`: each object as it should
// be, null for one to remove. An error if the branch still has something that is missing here.
Result<std::map<Id, json::Value>> lacking(const StepDone& done, const Session& here,
                                          const std::map<Id, Id>& names);
// Does that, as a part of the step that a merge `made`.
Status doRest(Version& made, const std::map<Id, json::Value>& rest);

}  // namespace supple::model
