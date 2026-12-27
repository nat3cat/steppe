// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include "supple/cmd/bus.h"
#include "supple/engine/app_env.h"
#include "supple/engine/recording_types.h"
#include "supple/model/versions.h"

namespace supple::engine {
// How the head became another version.
enum class HeadMove {
    Edit,     // a transaction added to it
    Merge,    // a merge did
    Jump,     // undo, redo or another branch
    Project,  // another project
};

// The open project's versions and the transaction open on them. Everything that moves the head
// goes through here, so everything that follows it is told once (Client::headMoved). Model thread.
class EditHistory {
  public:
    // What the history asks of the app around it.
    class Client {
      public:
        // What a replayed command runs in.
        virtual cmd::Context makeContext(const cmd::Origin& origin) = 0;
        // Before a replay, whose commands may write media. Names what it makes (noteCreated).
        virtual Status replayAllowed() = 0;
        // Refuses a merge whose replay leaves something of `source` without what it needs.
        virtual Status replayFits(const model::Version& source, const model::Session& replayed,
                                  const std::map<model::Id, model::Id>& remap) = 0;
        // Its width and height, for a merge that takes modules over (model::ModuleSize).
        virtual std::pair<double, double> moduleSize(const model::RackModule& module) = 0;
        // The head goes on from another line of versions than `before`: its objects may have other
        // ids, and others theirs. headMoved() follows.
        virtual void lineChanged(const model::Session& before) = 0;
        virtual void headMoved(HeadMove move) = 0;

      protected:
        ~Client() = default;
    };
    // State outside the model that changes with an edit.
    class Companion {
      public:
        // What puts the state back as it is now, for a transaction or an invocation that is undone.
        virtual std::function<void()> saved() = 0;
        // The transaction committed as `version`; 0: it changed nothing.
        virtual void committed(std::uint64_t version) { (void)version; }
        // A merge has given objects of the head other ids: before -> now.
        virtual void renumbered(const std::map<model::Id, model::Id>& ids) { (void)ids; }

      protected:
        ~Companion() = default;
    };

    EditHistory(const AppEnv& env, Client& client) : env_(env), client_(client) {}
    EditHistory(const EditHistory&) = delete;
    EditHistory& operator=(const EditHistory&) = delete;
    void follow(Companion& companion) { companions_.push_back(&companion); }

    // Another project's versions. No transaction may be open.
    void replace(model::VersionStore store);
    // What files beside the project call versions of it. A program that ended without saving gave
    // out numbers that the project does not know of: they are not given out again, and idsOf()
    // takes the branch as the project had it.
    void notesFound(const std::vector<ProjectVersion>& notes);
    bool empty() const { return !store_; }  // before the first project
    const model::VersionStore& versions() const { return *store_; }
    // For what moves no head: adding and deleting branches, media hashes.
    model::VersionStore& store() { return *store_; }
    const model::Session& head() const { return *store_->head(); }
    model::Session view() const;  // the open transaction's preview, else the head
    // The version that view() is, or will be once its transaction commits.
    ProjectVersion viewed() const;
    // What the head calls the objects of `in`. Without anything to go by, as when an older build
    // wrote where an id came from, they are called what they were.
    model::VersionStore::Correspondence idsOf(const ProjectVersion& in) const;

    // --- the open transaction
    bool open() const { return open_ != nullptr; }
    model::EditTxn& txn();
    Result<std::uint64_t> begin(const cmd::Origin& origin, std::string_view label);
    // As begin(), for work that ends the gesture of `origin`: it joins the gesture's step, under
    // that step's label. `label` is for when another edit came in between.
    Result<std::uint64_t> beginEnd(const cmd::Origin& origin, std::string_view label);
    // Who opened the open transaction.
    const cmd::Origin& origin() const { return open_->origin; }
    // Records one version, or none when nothing changed. A failure undoes the transaction.
    Status commit(std::uint64_t id);
    void rollback(std::uint64_t id);
    // Puts the open transaction back as it is now. Empty without one.
    std::function<void()> savepoint();
    // Adds a step to the record a merge replays. Ignored without a transaction, as is onRollback.
    void record(std::string command, json::Value args);
    // Work that undoes what a command did outside the model (a file it wrote): run, newest first,
    // when the transaction is undone or an invocation savepoint restores to before it.
    void onRollback(std::function<void()> undo);

    // --- moving through history
    Status undo();
    Status redo();
    Status switchBranch(std::string_view name);
    model::MergeOutcome merge(const cmd::Registry& registry, std::string_view from,
                              std::string_view into);

    // --- replay
    // Whether a saved step may run at all: it names an edit of the session, with arguments that
    // fit it. A project file says what steps its branches replay, and may come from anyone.
    static Status replayable(const cmd::Registry& registry, const model::Invocation& step);
    // Runs recorded steps on `base` as `version`, in a transaction of its own.
    Result<model::Replayed> replay(const cmd::Registry& registry, const model::Session& base,
                                   const model::RecordedTxn& recorded, std::uint64_t version);
    // True while replay() runs steps: an edit that would otherwise write outside the project
    // refuses instead.
    bool replaying() const { return replaying_ != nullptr; }
    // What it runs, else null.
    const model::RecordedTxn* replayed() const { return replaying_; }
    // The same when a merge runs it, which knows what the step did on its branch.
    const model::RecordedTxn* merged() const {
        return replaying_ && replaying_->to ? replaying_ : nullptr;
    }
    // For a command whose result depends on `what`, which its arguments don't say: what lies on a
    // clipboard, or in a preset of which an older build recorded only the name. An error when a
    // merge runs it, which then takes what the step left on its branch (model::kTakeResult).
    Status unrecorded(std::string_view what) const;
    // A file or folder a replayed edit is about to create. A merge removes them, newest first, if
    // it fails or drops what that edit made.
    void noteCreated(const std::filesystem::path& path) {
        if (created_) created_->push_back(path);
    }

  private:
    struct Open {
        std::uint64_t id = 0;
        cmd::Origin origin;
        model::EditTxn txn;
        model::TxnRecord record;
        std::vector<std::function<void()>> undo;        // onRollback's
        std::vector<std::function<void()>> companions;  // their state as it opened
    };
    Result<std::uint64_t> commit(Open& open);
    static void undoWork(Open& open, std::size_t keep);
    static void undoAll(Open& open);

    const AppEnv& env_;
    Client& client_;
    std::vector<Companion*> companions_;
    std::unique_ptr<model::VersionStore> store_;
    // As the project was opened: the branches, and the first version that is this program's own.
    model::VersionStore::Heads opened_;
    std::uint64_t firstOwn_ = 0;
    std::unique_ptr<Open> open_;
    std::uint64_t lastId_ = 0;
    const model::RecordedTxn* replaying_ = nullptr;
    std::vector<std::filesystem::path>* created_ = nullptr;
};
}  // namespace supple::engine
