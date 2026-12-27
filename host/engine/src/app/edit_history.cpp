// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/engine/edit_history.h"

#include <cassert>
#include <utility>

namespace supple::engine {
namespace fs = std::filesystem;

namespace {
std::string originText(const cmd::Origin& o) {
    static constexpr const char* kTypes[] = {"ui",   "lua",      "mcp",  "rpc",
                                             "test", "internal", "agent"};
    std::string s = kTypes[static_cast<int>(o.type)];
    if (!o.client.empty()) s += ":" + o.client;
    if (!o.agent.empty()) s += "/" + o.agent;
    return s;
}

// Scoped by origin, so two clients' gestures never merge into one step.
std::string gestureKey(const cmd::Origin& origin) {
    return origin.gesture.empty() ? std::string() : originText(origin) + "|" + origin.gesture;
}
}  // namespace

void EditHistory::replace(model::VersionStore store) {
    assert(!open_);
    store_ = std::make_unique<model::VersionStore>(std::move(store));
    opened_ = store_->heads();
    firstOwn_ = store_->nextVersion();
}

void EditHistory::notesFound(const std::vector<ProjectVersion>& notes) {
    for (const ProjectVersion& note : notes) store_->leaveOut(note.version);
    firstOwn_ = store_->nextVersion();
}

model::Session EditHistory::view() const { return open_ ? open_->txn.preview() : head(); }

model::EditTxn& EditHistory::txn() {
    assert(open_ && "edit command outside a transaction");
    return open_->txn;
}

Result<std::uint64_t> EditHistory::begin(const cmd::Origin& origin, std::string_view label) {
    if (open_)
        return Error(
            "history.nested", "a transaction is already open", {},
            "commit or roll back the open transaction before beginning another transaction");
    model::TxnRecord record{std::string(label), originText(origin), {}, {}};
    record.coalesceKey = gestureKey(origin);
    open_.reset(new Open{.id = ++lastId_,
                         .origin = origin,
                         .txn = model::EditTxn(head(), store_->nextVersion()),
                         .record = std::move(record)});
    for (Companion* companion : companions_) open_->companions.push_back(companion->saved());
    return open_->id;
}

Result<std::uint64_t> EditHistory::beginEnd(const cmd::Origin& origin, std::string_view label) {
    const auto key = gestureKey(origin);
    const model::Version* last = store_->version(head().version);
    const std::string joined =
        last && !key.empty() && last->txn.coalesceKey == key ? last->txn.label : std::string(label);
    return begin(origin, joined);
}

Result<std::uint64_t> EditHistory::commit(Open& open) {
    auto changes = open.txn.changes();
    auto created = open.txn.created();
    if (changes.empty() && !open.txn.projectChanged() && created.empty()) return std::uint64_t{0};
    auto session = open.txn.commit(model::EditTxn::Source::Command);
    if (!session) return std::move(session).error();
    return store_->commit(std::move(*session), std::move(open.record), std::move(changes),
                          std::move(created), env_.clockMs());
}

Status EditHistory::commit(std::uint64_t id) {
    if (!open_ || id != open_->id)
        return Error(
            "history.transaction", "no such open transaction", {},
            "use the id returned by beginTransaction while that transaction is still open");
    const std::unique_ptr<Open> open = std::move(open_);
    env_.wake();  // resume work deferred by this transaction
    auto version = commit(*open);
    if (!version) {
        undoAll(*open);
        return std::move(version).error();
    }
    for (Companion* companion : companions_) companion->committed(*version);
    if (*version != 0) client_.headMoved(HeadMove::Edit);
    return okStatus();
}

void EditHistory::rollback(std::uint64_t id) {
    if (!open_ || id != open_->id) return;
    const std::unique_ptr<Open> open = std::move(open_);
    undoAll(*open);
    env_.wake();
}

void EditHistory::undoWork(Open& open, std::size_t keep) {
    while (open.undo.size() > keep) {
        auto undo = std::move(open.undo.back());
        open.undo.pop_back();
        undo();
    }
}

void EditHistory::undoAll(Open& open) {
    undoWork(open, 0);
    for (const auto& restore : open.companions) restore();
}

std::function<void()> EditHistory::savepoint() {
    if (!open_) return {};
    std::vector<std::function<void()>> companions;
    for (Companion* companion : companions_) companions.push_back(companion->saved());
    return [this, txn = open_->txn, steps = open_->record.invocations.size(),
            undo = open_->undo.size(), companions = std::move(companions)]() mutable {
        open_->txn = std::move(txn);
        // Invocations append. Keep all earlier JSON in place.
        open_->record.invocations.resize(steps);
        undoWork(*open_, undo);
        for (const auto& restore : companions) restore();
    };
}

ProjectVersion EditHistory::viewed() const {
    const bool edited = open_ && !open_->txn.changes().empty();
    return {store_->branch(), edited ? store_->nextVersion() : head().version};
}

model::VersionStore::Correspondence EditHistory::idsOf(const ProjectVersion& in) const {
    if (in.branch.empty()) return store_->correspondence(head().version);
    const auto heads = store_->heads().heads;
    const auto branch = heads.find(in.branch);
    const bool gone = branch == heads.end();
    const bool own = in.version >= firstOwn_;
    // A build that did not look for notes gave such a number out again, on another branch too.
    const bool taken = !own && !gone && store_->version(in.version) &&
                       !store_->ancestors(branch->second).contains(in.version);
    if (!taken) {
        auto ids = store_->correspondence(in.version);
        if (ids.shared || !ids.remap.empty()) return ids;
    }
    if (gone) return {};
    // The edit is still open, or the version was never saved, or is part of a later one by now:
    // its branch has gone on from it.
    const auto then = opened_.heads.find(in.branch);
    return store_->correspondence(own || then == opened_.heads.end() ? branch->second
                                                                     : then->second);
}

void EditHistory::record(std::string command, json::Value args) {
    if (!open_) return;
    auto& steps = open_->record.invocations;
    steps.push_back({std::move(command), std::move(args), !steps.empty()});
}

void EditHistory::onRollback(std::function<void()> undo) {
    if (open_ && undo) open_->undo.push_back(std::move(undo));
}

Status EditHistory::undo() {
    SUPPLE_TRY(store_->undo());
    client_.headMoved(HeadMove::Jump);
    return okStatus();
}

Status EditHistory::redo() {
    SUPPLE_TRY(store_->redo());
    client_.headMoved(HeadMove::Jump);
    return okStatus();
}

Status EditHistory::switchBranch(std::string_view name) {
    const auto before = store_->pin(head().version);
    SUPPLE_TRY(store_->switchBranch(name));
    client_.lineChanged(*before);
    client_.headMoved(HeadMove::Jump);
    return okStatus();
}

Status EditHistory::replayable(const cmd::Registry& registry, const model::Invocation& step) {
    auto refuse = [&](std::string why) {
        return Error("history.command", step.command + ": " + why, "/command",
                     "a branch may replay only edits of the session");
    };
    const cmd::CommandInfo* info = registry.find(step.command);
    if (!info) return refuse("not a command of this program");
    if (info->kind != cmd::Kind::Edit || step.command == "batch")
        return refuse("not an edit of the session, so a saved step may not run it");
    if (Status fits = info->validate(step.args); !fits)
        return refuse("its arguments do not fit the command: " + fits.error().message);
    return okStatus();
}

Status EditHistory::unrecorded(std::string_view what) const {
    if (!merged()) return okStatus();
    return Error(std::string(model::kTakeResult), std::string(what) + " is not recorded");
}

namespace {
// Whether a command of a branch's step failed for something that says nothing against the step:
// it needs a module type or a plug-in that is not installed, which the branch has all the same, or
// an older build did what is refused by now.
bool failsOnlyHere(const model::RecordedTxn& step, std::string_view code) {
    if (code == "rack.unknown_type" || code == "plugin.unknown" || code == "fx.unknown_plugin" ||
        code == "chain.plugin_missing")
        return true;
    // Before 2.30 a send kept channels that its new destination does not have.
    return code == "route.channels" && !model::racksAsNow(step.minor);
}
}  // namespace

Result<model::Replayed> EditHistory::replay(const cmd::Registry& registry,
                                            const model::Session& base,
                                            const model::RecordedTxn& recorded,
                                            std::uint64_t version) {
    // Before any step runs, and before the open transaction is set aside.
    SUPPLE_TRY(client_.replayAllowed());
    struct Aside {
        EditHistory& history;
        std::unique_ptr<Open> open;
        const model::RecordedTxn* replaying;
        ~Aside() {
            history.open_ = std::move(open);
            history.replaying_ = replaying;
        }
    } aside{*this, std::exchange(open_, nullptr), std::exchange(replaying_, &recorded)};
    open_.reset(new Open{.txn = model::EditTxn(base, version)});
    if (!model::warpsAsNow(recorded.minor)) open_->txn.copiesStandAlone();
    const auto run = [&]() -> Result<model::Replayed> {
        for (std::size_t k = 0; k < recorded.size; ++k) {
            const auto resolved = recorded.at(k, open_->txn.created());
            if (!resolved) return resolved.error();
            const model::Invocation& step = *resolved;
            const cmd::CommandInfo* info = registry.find(step.command);
            if (!info)
                return Error(
                    "history.replay", "unknown command " + step.command + " in history", {},
                    "use history undo or a branch predating the unsupported command, or open "
                    "this history with an engine that provides that command");
            SUPPLE_TRY(replayable(registry, step));
            cmd::Context ctx = client_.makeContext({cmd::Origin::Type::Internal, "replay", ""});
            ctx.provide<const cmd::Registry>(registry);
            auto done = info->invoke(step.args, ctx);
            if (!done) {
                Error e = std::move(done).error();
                e.message = step.command + ": " + e.message;
                if (merged() && failsOnlyHere(recorded, e.code)) e.code = model::kTakeResult;
                return e;
            }
        }
        model::Replayed out;
        out.changes = open_->txn.changes();
        out.created = open_->txn.created();
        auto session = open_->txn.commit(model::EditTxn::Source::Command);
        if (!session) return std::move(session).error();
        out.session = std::move(*session);
        return out;
    };
    auto out = run();
    if (!out) undoAll(*open_);
    return out;
}

model::MergeOutcome EditHistory::merge(const cmd::Registry& registry, std::string_view from,
                                       std::string_view into) {
    const bool current = store_->branch() == into;
    std::vector<fs::path> created;
    // Files, then the folders made for them, deepest first.
    const auto attempt = [&]() -> std::function<void()> {
        return [&created, kept = created.size()] {
            std::error_code ec;
            for (; created.size() > kept; created.pop_back()) fs::remove(created.back(), ec);
        };
    };
    const auto removeCreated = attempt();
    created_ = &created;
    const auto before = store_->pin(head().version);
    auto outcome = store_->merge(
        from, into,
        [&](const model::Session& base, const model::RecordedTxn& recorded, std::uint64_t version)
            -> Result<model::Replayed> { return replay(registry, base, recorded, version); },
        [&](std::string_view command) {
            model::CommandShape shape;
            if (const cmd::CommandInfo* info = registry.find(command)) {
                shape = &info->argsSchema;
                shape.values = info->values();
                shape.whole = info->sets == cmd::Sets::Together;
            }
            return shape;
        },
        env_.clockMs(),
        [&](const model::Version& source, const model::Session& replayed,
            const std::map<model::Id, model::Id>& remap) {
            return client_.replayFits(source, replayed, remap);
        },
        attempt, [&](const model::RackModule& module) { return client_.moduleSize(module); });
    created_ = nullptr;
    if (!outcome.conflicts.empty()) removeCreated();
    if (outcome.conflicts.empty() && !outcome.upToDate && current) {
        if (!outcome.renumbered.empty())
            for (Companion* companion : companions_) companion->renumbered(outcome.renumbered);
        client_.lineChanged(*before);
        client_.headMoved(HeadMove::Merge);
    }
    return outcome;
}
}  // namespace supple::engine
