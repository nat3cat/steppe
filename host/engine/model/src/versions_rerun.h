// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// How a merge runs one step of a branch again: what the VersionStore's parts share.
#pragma once
#include <cstddef>
#include <map>
#include <set>
#include <string>

#include "replayed_names.h"
#include "replayed_removals.h"
#include "supple/json/json.h"
#include "supple/model/versions.h"

namespace supple::model {

// What of a step's commands, by their place in it, is not run again.
struct VersionStore::Left {
    std::set<std::size_t> calls;                          // whole commands
    std::map<std::size_t, std::set<std::string>> values;  // arguments of others
    // The step is known to name nothing else that was so on its branch already.
    bool sure = true;
    // What the target has removed, and by now the branch too (`dead`): a command about nothing else
    // is left out as well, and what it made on the branch is dead as it was. Of several objects it
    // has those that are there.
    const IsGone* dead = nullptr;
    std::map<std::size_t, json::Value> args = {};  // of commands without what is gone
    std::size_t* failed = nullptr;                 // gets the command that did not run
    // For RecordedTxn::makes() where it isn't known which command made what.
    struct Asked {
        bool home = false;  // RecordedTxn::home
        bool next = false;  // the answer: it made what the step made next. Else there is none
        bool any = false;   // gets whether a command asked
    };
    Asked* asked = nullptr;
    bool nothing() const { return calls.empty() && values.empty(); }
};

struct VersionStore::Rerun {
    // Its mergeRemap says what the source's objects are called from then on.
    Version made;
    // The target got what the step left on its branch: its commands were not run.
    bool taken = false;
    bool sure = true;  // Left::sure
    // What it changed of the target's objects that it left alone on its branch.
    std::map<Id, std::set<std::string>> further = {};
    std::vector<MadeObject> objects = {};  // StepNames::objects
    Left gone = {};                        // `calls` and `args`, by what was `dead` too
};

}  // namespace supple::model
