// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Which of the objects that a step made on its branch each one is that it makes when a merge runs
// it again. The order in which they are made says so where the step makes the same on both sides. A
// command that copies what is there may make more here than on the branch, or less: then what each
// is a copy of says it (Created::of).
#pragma once
#include <cstddef>
#include <functional>
#include <map>
#include <optional>
#include <vector>

#include "supple/model/versions.h"

namespace supple::model {

struct MadeObject {
    Id id;
    std::optional<Id> of;  // Created::of
    std::size_t call = 0;  // which of the step's commands made it
    friend bool operator==(const MadeObject&, const MadeObject&) = default;
};

// What a step made by its own names, as if `there` was not known: `created` without what it does
// not have, and what it made beside that.
std::vector<Id> madeBy(const Version& step);
std::map<Id, Id> extrasOf(const Version& step);

class StepNames {
  public:
    // `there`: what the step made on its branch. Without it the order counts, and of each kind by
    // itself if a merge made the step, whose `created` has another order. `names` gets what the
    // branch's objects are called here. The step changes `before` on its branch and `state` here,
    // where it is the version `id`.
    StepNames(const Version& step, const Session& before, const Session& state, std::uint64_t id,
              const std::vector<MadeObject>* there, std::map<Id, Id>& names);

    // What the commands created until now, before the `call`-th runs.
    Status next(const Created& created, std::size_t call);
    // The `call`-th is left out: what it made on the branch is not here. An error if that is not
    // known, or there is something of it that is not `dead`.
    Status leave(std::size_t call, bool only, const std::function<bool(Id)>& dead);
    // What a transaction created. After it another may begin.
    Status end(const Created& created);
    // See RecordedTxn.
    std::vector<Id> made(const Created& created);
    // `there`: what the step made on its branch, if that is known.
    std::optional<bool> makes(const Created& created, Kind kind,
                              const std::vector<MadeObject>* there);
    void found(const Created& created, Id here);
    // Once all has run, on the state that is `here` now: what the branch has and this side lacks
    // gets no name here. A lane is made where a control has none: one that is here serves for it.
    Status finish(const Session& here);

    // Version::created, and Invocation::extra with what each is a copy of.
    Created created() const;
    // What was made, by the names of the branch. It has none for what only this side has.
    std::vector<MadeObject> objects() const;

  private:
    struct Row {
        MadeObject there;
        Id here;
        std::optional<Id> of;  // here
    };
    struct Beside {
        Id here, of;
        std::size_t call = 0;
    };
    enum class By : std::uint8_t { Order, Kind, Copies };
    Status ran(const Created& created);
    Status name(const Created& created);
    Status name(Id here, std::optional<Id> of);
    void call(MadeObject there, Id here, std::optional<Id> of);
    void pairChosen();
    void lack(const MadeObject& there);  // it is not made here

    const Version& step_;
    const Session &before_, &state_;
    const std::uint64_t id_;
    std::map<Id, Id>& names_;
    By by_;
    std::vector<MadeObject> waiting_;  // what of the branch's has no name here yet
    std::vector<Row> rows_;
    std::vector<Beside> beside_;              // copies that only this side has
    bool left_ = false;                       // some of what the branch made is not here
    std::map<Id, std::optional<Id>> lacked_;  // with MadeObject::of
    std::size_t named_ = 0;                   // of the running transaction's
    std::size_t call_ = 0;
    bool begun_ = false;
};

}  // namespace supple::model
