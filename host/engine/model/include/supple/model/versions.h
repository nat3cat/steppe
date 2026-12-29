// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Versions, undo/redo, branches and merge by replay
// (docs/specs/session-model.md#versions-and-undo). Every committed transaction is a Version holding
// the resulting immutable Session plus what produced it (the resolved command invocations, for
// replay) and what it changed.
//
// Branches (`main`, `agent/<agent>/<topic>`, user branches) each have a head,
// the version they started from (undo stops there) and a redo stack.
// Merging replays those of the source branch's transactions that the target
// lacks onto the target: IDs the branch created are remapped to whatever the
// replay created (matched by creation order, or by what each is a copy of
// where the target has more to copy, or less), and an object that the target
// changed otherwise is a concurrent-edit conflict. On any conflict the target
// is left untouched.
#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "supple/json/json.h"
#include "supple/model/session.h"

namespace supple::model {

struct Invocation {
    std::string command;
    json::Value args;
    // It ran in one transaction with the one before it, as the steps of a batch do.
    bool joined = false;
    // The minor version of the project format when an older build recorded it, for what
    // the command does otherwise now. None: this build.
    std::optional<int> minor = {};
    // On the first invocation of each edit in a step that ran edits of other branches again or
    // was joined from several: the version that the edit made when it was done, and how many
    // objects it created. By these a merge knows what both branches have.
    struct Edit {
        std::uint64_t version = 0, created = 0;
    };
    std::optional<Edit> edit = {};
    // A merge that ran the step again passed over it: it had only named what was so on its branch
    // already, or was about something that both sides have removed. A later merge does the same,
    // unless it finds a copy that this side never had, and that `args` name as absent().
    bool passed = false;
    // It moved a plug-in, but where a merge ran it here that was in this place already. It is an
    // edit all the same: on the next target the plug-in may lie elsewhere.
    bool moved = false;
    // On the first invocation of a step that a merge ran, by what each is a copy of: the copies
    // that it made here of what its branch did not have, and as absent() those that it did not.
    std::map<Id, Id> extra = {};
};
// Whether the build that recorded a step of this Invocation::minor aligned the racks it made, and
// refused a send the channels that its destination lacks.
constexpr bool racksAsNow(std::optional<int> minor) { return !minor || *minor >= 30; }
// Whether that build played the stretch markers of a loop, made a bundle of the copies of a whole
// warp bundle, and joined and crossfaded the warped takes of a comp.
constexpr bool warpsAsNow(std::optional<int> minor) { return !minor || *minor >= 32; }
// Whether that build played the gain of MIDI on the track's instrument, and said which of a
// plug-in's values its state has as an envelope moved them.
constexpr bool valuesAsNow(std::optional<int> minor) { return !minor || *minor >= 33; }
// Whether in that build an item that was moved or copied took the automation of its takes'
// plug-ins along, and what was drawn on a take went with the sound under it.
constexpr bool lanesAsNow(std::optional<int> minor) { return !minor || *minor >= 33; }

// A step that pastes items as they were in the version its `version` argument names. A merge that
// replays the step reads them there again.
inline constexpr std::string_view kPasteStep = "item.paste.commit";

struct TxnRecord {
    std::string label;
    std::string origin;                   // "mcp:claude-code", "gui", "lua:tidy.lua", …
    std::vector<Invocation> invocations;  // resolved (IDs, not selectors), in order
    // Consecutive commits with the same non-empty key replace the head
    // instead of stacking (one fader gesture = one undo step).
    std::string coalesceKey;
};

struct Version {
    std::uint64_t id = 0;
    std::vector<std::uint64_t> parents;  // none (root), one, or two (the last step of a merge)
    std::shared_ptr<const Session> session;
    TxnRecord txn;
    std::uint64_t invocationBytes = 0;  // txn.invocations' share of retainedBytes(); 0: not summed
    std::vector<Change> changes;        // relative to parents[0]
    // IDs this version added, in creation order. In a step that a merge ran, one for each of the
    // source's: a media file that was here already stands where the source added it, and absent()
    // where the source copied what is not here. Invocation::extra has what it added beside them.
    std::vector<Id> created;
    std::uint64_t timeMs = 0;
    std::uint64_t squashedSteps = 0;  // represented by one earlier-history step
    // Fields touched by the combined steps, including edits later reverted.
    std::map<Id, std::set<std::string>> squashedFields;
    // On the steps a merge replays: the source version this step replays,
    // and source ID -> target ID for every object the merge (and the earlier
    // merge it continued) has given a different ID so far. absent(): the target has none.
    std::uint64_t replayOf = 0;
    std::map<Id, Id> mergeRemap;
    // The first move of the gesture this is a later move of, 0 for any other step. A move takes the
    // place of the one before, which stays here while somebody reads it. A file keeps the last
    // move alone, so this isn't saved.
    std::uint64_t gesture = 0;
    // A later move of the gesture took its place and its commands: only its session is left to
    // read. Not saved either.
    bool replaced = false;
};

struct Conflict {
    enum class Kind : std::uint8_t { Invalid, ConcurrentEdit };
    Kind kind;
    std::size_t step = 0;       // index into the replayed transactions
    std::uint64_t version = 0;  // the branch version being replayed
    std::optional<Id> object;   // the contested object (on the target), if any
    std::string message;
};

struct MergeOutcome {
    bool fastForward = false;  // the target is on the source's line now, with what it had itself
    bool upToDate = false;     // nothing to merge
    std::uint64_t head = 0;    // the target's head afterwards (unchanged on conflicts)
    std::vector<Conflict> conflicts;
    std::map<Id, Id> remap;  // branch ID -> ID on the target, including earlier merges'
    // The target's own objects that are called otherwise since it went over to the source's line:
    // ID before -> ID now.
    std::map<Id, Id> renumbered;
};

// A branch as a project file keeps it.
struct SavedBranch {
    std::string name;
    std::uint64_t head = 0, base = 0;
    std::vector<std::uint64_t> redo;  // oldest first, as Branch keeps it
    Counters allocated;
};

// What a project file keeps of a VersionStore: the versions, oldest first,
// every branch and the current one. Without full history this is every
// branch head, the steps of each branch since the last that main has too
// (exact) and what merges still need behind them, squashed.
struct SavedHistory {
    std::map<std::uint64_t, Version> versions;
    std::vector<SavedBranch> branches;  // main first
    std::string current = "main";
    std::uint64_t next = 1;
};

// The invocations of one transaction, to be run again in one.
struct RecordedTxn {
    // As they are.
    RecordedTxn(std::vector<Invocation> invocations);  // NOLINT(google-explicit-constructor)
    RecordedTxn() = default;
    std::size_t size = 0;
    // The k-th, asked for when those before it have run and `created` objects: only then is
    // it known what the ones it names are called.
    std::function<Result<Invocation>(std::size_t k, const Created& created)> at;
    std::optional<int> minor;  // theirs
    // On a merge: what the step began with and what it left on its own branch, and what an object
    // that it names here is called there.
    const Session* from = nullptr;
    const Session* to = nullptr;
    std::function<Id(Id here)> original;
    // What the branch made in the step from where this transaction is, which has `created` so far:
    // first what the command that runs makes, in the same order. One that made nothing there gets
    // what later ones made (makes()).
    std::function<std::vector<Id>(const Created& created)> made;
    // The step runs again on its own branch: the command does as it would by itself, as far as
    // makes() doesn't say otherwise.
    bool home = false;
    // Whether the command that runs made an object of this kind on its branch: what it does may
    // depend on what is there. None: it isn't known which of the step's commands made what, and
    // the command does as it would by itself.
    std::function<std::optional<bool>(const Created& created, Kind kind)> makes;
    // The first of these is not made again: it is `here`, which the target has already.
    std::function<void(const Created& created, Id here)> found;
    // Whether a later command of the step names one of the branch's objects, and so may have
    // changed what it was when this one was done.
    std::function<bool(Id there)> namedLater;
};
// Re-executes a transaction's invocations on `base` (the command layer
// provides this), building the result as `version`.
struct Replayed {
    Session session;
    std::vector<Change> changes;
    Created created;
};
using Replayer = std::function<Result<Replayed>(const Session& base, const RecordedTxn& recorded,
                                                std::uint64_t version)>;
// A Replayer's error for a command that can't be run again to the same end, since what it used is
// not recorded or not there. On a merge the target then gets what the whole step left on its
// branch.
inline constexpr std::string_view kTakeResult = "branch.take_result";
// What the command layer says of a command.
struct CommandShape {
    // Its arguments' JSON Schema, null for an unknown command. Merges rewrite only what it declares
    // as IDs.
    const json::Value* args = nullptr;
    // For one that says how something is to be. What a step names that was so on its branch already
    // is left out when a merge runs it again: the target may have changed it since. These arguments
    // say one thing each, and a command without them leaves it as it is.
    std::vector<std::string_view> values = {};
    // Its arguments say one thing together: all of them are left out, or none.
    bool whole = false;

    CommandShape() = default;
    CommandShape(const json::Value* a) : args(a) {}  // NOLINT(google-explicit-constructor)
};
using CommandShapes = std::function<CommandShape(std::string_view command)>;
// A step can replay successfully against an object with a different meaning
// (for instance, a plug-in with a different knob under the same key). Let
// the host compare the resolved objects before making any step permanent.
using ReplayCheck = std::function<Status(const Version& source, const Session& replayed,
                                         const std::map<Id, Id>& remap)>;
// How wide and high a rack module is, which its type says and the model doesn't know.
using ModuleSize = std::function<std::pair<double, double>(const RackModule&)>;

struct MadeObject;

class VersionStore {
  public:
    // `initial` becomes version `initial.version` on branch "main".
    explicit VersionStore(Session initial);
    // A store as a project file kept it; checks that the graph is whole
    // (`history.saved` errors name the version or branch).
    static Result<VersionStore> restore(SavedHistory saved);
    // The store as a project file keeps it. `fullHistory` keeps every version
    // still retained, the bases and the redo steps; otherwise undo stops at
    // each head, but every branch's steps since it left main stay exact and
    // undoable, and so does what they copied from. Leases are not saved.
    SavedHistory saved(bool fullHistory) const;
    // All that saved(fullHistory) reads, for another thread to write. Its sessions are copies: one
    // shared with this store would count as leased here, and change what enforceBudget() joins.
    VersionStore snapshot(bool fullHistory) const;
    // What a project file's content follows: every branch's head and the
    // current branch. Equal when nothing a save keeps has changed (an undo
    // back to the saved head included); media metadata completions, which
    // are recomputed, do not count.
    struct Heads {
        std::string current;
        std::map<std::string, std::uint64_t, std::less<>> heads;
        friend bool operator==(const Heads&, const Heads&) = default;
    };
    Heads heads() const;

    const std::string& branch() const { return current_; }
    std::shared_ptr<const Session> head() const { return head(current_); }
    std::shared_ptr<const Session> head(std::string_view branch) const;
    std::uint64_t headVersion(std::string_view branch) const;
    // The version number the next commit must use (EditTxn(base, nextVersion())).
    std::uint64_t nextVersion() const { return next_; }
    // From here on no commit gets `named` or a number before it: somebody outside of the store goes
    // by that one. A number too far ahead for a program to have come to is damage, and passed over.
    void leaveOut(std::uint64_t named) {
        if (named >= next_ && named - next_ < (std::uint64_t{1} << 32)) next_ = named + 1;
    }

    // Commits on the current branch. `session.version` must be nextVersion().
    Result<std::uint64_t> commit(Session session, TxnRecord txn, std::vector<Change> changes,
                                 std::vector<Id> created, std::uint64_t timeMs = 0);

    // Model-thread metadata completion: no version, revision or undo step.
    // Drop if branch no longer has an item using the file. Update every stored version that has
    // it, whatever a merge called its source there; leased snapshots remain immutable.
    bool updateMediaHash(const MediaSource& file, std::string_view hash, std::string_view branch);

    bool canUndo() const;
    bool canRedo() const;
    Status undo();  // history.nothing_to_undo
    Status redo();  // history.nothing_to_redo
    // The current branch's versions, newest first (up to `limit`).
    std::vector<const Version*> history(std::size_t limit = 50) const;
    const Version* version(std::uint64_t id) const;
    // The versions `start` came from, itself included, through merges too.
    std::set<std::uint64_t> ancestors(std::uint64_t start) const;
    // Model-thread lease for a render/clipboard snapshot. Holding it keeps the
    // version addressable even after its branch/redo tail is discarded.
    std::shared_ptr<const Session> pin(std::uint64_t id) const;
    std::uint64_t retainedBytes() const;  // estimate of unique retained objects/payloads
    // Cumulative snapshot measurements, for deterministic work diagnostics.
    std::uint64_t accountingVisits() const { return accountingVisits_; }
    bool historyTruncated() const;
    void enforceBudget();  // model thread; leases and branch/merge boundaries survive
    void collectUnused();  // reclaim unreachable versions without active leases
    // Every version on every branch, oldest first.
    void forEachVersion(const std::function<void(const Version&)>& visit) const;

    Status createBranch(const std::string& name, std::string_view from);  // at from's head
    // At any version that is there. It takes the ID counters of the current branch if that has the
    // version in its first-parent history, else those of another that has. A deleted branch's
    // version may still be there, for a merge or because somebody holds it.
    Status createBranchAt(const std::string& name, std::uint64_t version);
    Status switchBranch(std::string_view name);
    Status deleteBranch(std::string_view name);  // not "main", not the current branch
    std::vector<std::string> branches() const;

    // Objects from another version that have a known identity on the current branch.
    // The match survives edits and removals. IDs allocated independently after the
    // shared history have no match, even where their numbers happen to coincide.
    struct Correspondence {
        std::shared_ptr<const Session> shared;
        std::map<Id, Id> remap;
        std::optional<Id> match(Id original) const;
        // For an ID that somebody holds on to: what `head`, the current branch's session, calls
        // the object. One that is gone keeps its ID, as an undo brings it back; there is none
        // where something else has it.
        std::optional<Id> now(const Session& head, Id noted) const;
    };
    Correspondence correspondence(std::uint64_t from) const;
    // The same on version `to`, wherever that is: what the objects of `from` are called there.
    Correspondence correspondence(std::uint64_t from, std::uint64_t to) const;
    // Whether every object of that version that the current branch has is called the same there,
    // and nothing else has the ID of one that it hasn't: IDs noted then need no translating.
    bool sameIds(std::uint64_t from) const;

    // Steps may be run whose result is dropped. Before that `attempt` is called, and then what it
    // returned, to undo what they made outside of the model since.
    using Attempt = std::function<std::function<void()>()>;
    MergeOutcome merge(std::string_view from, std::string_view into, const Replayer& replay,
                       const CommandShapes& shapes, std::uint64_t timeMs = 0,
                       const ReplayCheck& check = {}, const Attempt& attempt = {},
                       const ModuleSize& moduleSize = {});

  private:
    struct HeldVersions {
        std::map<std::uint64_t, std::map<Id, Id>> versions;
        std::set<std::uint64_t> replayed;
        const std::map<Id, Id>* remap(const VersionStore&, std::uint64_t source) const;
    };
    HeldVersions heldVersions(std::uint64_t head) const;
    struct Edits;
    Edits edits(std::uint64_t head, const HeldVersions& other) const;
    struct OwnEdits;
    OwnEdits ownEdits(std::uint64_t head, const HeldVersions& other, const Edits& has) const;
    struct Staged;
    // What a merge runs steps with.
    struct Run {
        const Replayer& replay;
        const CommandShapes& shapes;
        const ReplayCheck& check;
        const Attempt& attempt;
        const ModuleSize& moduleSize;
        // madeThere() of the steps that were asked for.
        std::map<std::uint64_t, std::optional<std::vector<MadeObject>>>& made;
    };
    // The steps of `from` that `into` lacks, run on the head of `into`.
    Staged stage(std::string_view from, std::string_view into, const Run& run,
                 std::uint64_t timeMs) const;
    struct Left;
    struct Rerun;
    Result<Rerun> rerun(const Version& step, const Session& state, std::uint64_t id, const Run& run,
                        const std::map<Id, Id>& names, const Left& left,
                        const std::vector<MadeObject>* there) const;
    const std::vector<MadeObject>* madeThere(const Version& step, const Run& run) const;
    Result<Rerun> rerunCopies(const Version& step, const Session& state, std::uint64_t id,
                              const Run& run, const std::map<Id, Id>& names,
                              const Left& left) const;
    Result<Rerun> rerunAgreed(const Version& step, const Session& state, std::uint64_t id,
                              const Run& run, const std::map<Id, Id>& names, const Left& left,
                              const std::function<bool(Id)>& dead) const;
    // `dead`: whether the branch does not have an object any more.
    Result<Rerun> rerunStep(const Version& step, const Session& state, std::uint64_t id,
                            const Run& run, const std::map<Id, Id>& names,
                            const std::function<bool(Id)>& dead) const;
    Left leftOut(const Version& step, const Run& run) const;
    friend struct VersionStoreAccountingTest;
    VersionStore() = default;  // restore() fills it
    struct Branch {
        std::uint64_t head = 0, base = 0;
        std::vector<std::uint64_t> redo;
        Counters allocated;  // high-water marks in this branch lineage
        mutable std::shared_ptr<const Session> view = {};
    };
    Result<Branch*> find(std::string_view name);
    const Branch* lookup(std::string_view name) const;
    // The version before `v` on its own line (its first parent), or null.
    const Version* previous(const Version& v) const;
    // What the pastes on the branches and on main copied from, for a merge to read there again;
    // often nothing else leads to such a version. It is that of every step that main or a branch
    // does not have and could still be given. With `undo` it is also that of the steps in redo and
    // of merged ones, for a merge undone and made again.
    std::set<std::uint64_t> stillRead(bool undo) const;
    // The last move of the gesture that version is a move of, else the version itself. A later move
    // starts from what the one before made: what either has goes by the same ID.
    std::uint64_t lastMove(std::uint64_t id) const;
    bool descends(std::uint64_t from, std::uint64_t ancestor) const;  // by first parents
    std::uint64_t forkPoint(std::uint64_t a, std::uint64_t b) const;
    // `base`, or if the line to `head` does not pass it, where the two lines part: a branch that
    // took another's line over is undone to there.
    std::uint64_t undoEnd(std::uint64_t head, std::uint64_t base) const;

    std::map<std::uint64_t, Version> versions_;
    // Metadata replacements must keep versions addressable while an older
    // immutable snapshot is still leased.
    std::map<std::uint64_t, std::vector<std::weak_ptr<const Session>>> metadataLeases_;
    std::map<std::string, Branch, std::less<>> branches_;
    std::string current_ = "main";
    std::uint64_t next_ = 1;
    mutable std::uint64_t accountingVisits_ = 0;
    struct RetainedSize;
    RetainedSize& retainedSize() const;
    static std::uint64_t invocationBytes(const Version& version);
    void account(const Version& version);
    void unaccount(std::uint64_t id);
    mutable std::shared_ptr<RetainedSize> retainedSize_;
    bool collectionNeeded_ = false;
};

// `media` with the hashes that `known` has of the same files, where it has none. A recording's
// arrives after the edit that added it.
IdMap<MediaSource> withKnownHashes(IdMap<MediaSource> media, const IdMap<MediaSource>& known);

// Whether a source of `media` is this file, by all but its hash.
bool hasMediaFile(const IdMap<MediaSource>& media, const MediaSource& file);

// Rewrites every JSON string equal to a remapped ID (used for replayed
// arguments): IDs have a unique textual form, so exact string matches are IDs.
// Rewrites the IDs in `args` through `remap`, guided by the arguments' JSON
// Schema: only strings (and object keys) whose schema pattern is an ID pattern
// ("^tr_[0-9]+$", "^[a-z]{2}_[0-9]+$") change; names, notes and other text that
// happen to look like IDs stay as written.
json::Value remapIds(const json::Value& args, const json::Value& schema,
                     const std::map<Id, Id>& remap);

}  // namespace supple::model
