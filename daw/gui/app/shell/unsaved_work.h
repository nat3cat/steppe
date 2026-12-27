// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What the open project would lose if another took its place
// (docs/specs/gui-dialogs.md#leaving-a-project): changes since it was saved, a save
// under way, a recording, automation being written, the launcher's take and music code not written
// as a take.
// FileActions asks about it before a project goes.
#pragma once

#include <cstdint>
#include <functional>
#include <string>

#include "shell/ui_commands.h"
#include "supple/model/versions.h"

namespace supple::gui {

class CaptureControl;

class UnsavedWork {
  public:
    explicit UnsavedWork(UiCommands& commands);

    // The launcher's Capture (the shell's, which outlives this), whose take
    // finish() commits and the question names. Without one, none is.
    void setCapture(CaptureControl* capture) { capture_ = capture; }
    // Music code not written as a take yet: `token` returns a key unique to
    // the draft's current revision, empty when there is none. A draft is asked
    // about even in a clean project, and a revision made while a question or a
    // dialog is open is asked about again. UI thread only; what `token` reads
    // must outlive this.
    void setMusicDraft(std::function<std::string()> token) { musicDraft_ = std::move(token); }

    // The project has changes that its file does not have, whoever made or saved
    // them. One without a file has them once it differs from what was marked.
    bool dirty() const;
    // The open project is new, and as it is now nobody's work.
    void markNew();
    // Nothing to lose and nothing under way.
    bool idle() const;
    // Ends a recording and an automation pass through Stop and the launcher's capture through its
    // commit (CaptureControl::finalize): what they hold is in the project
    // then, or named by the question. False when Stop was refused.
    bool finish();

    // The state of the project somebody decides about. A dialog or a question
    // stays open as long as they leave it, and an agent edits meanwhile.
    struct State {
        std::uint64_t generation = 0, version = 0;
        std::string branch;
        std::string take;   // the launcher's kept take (CaptureControl::takeKey)
        std::string draft;  // the music draft's revision
    };
    State state() const;
    // The same project is open. When not, that is said.
    bool sameProject(const State& decided) const;
    // The project has work a decision about `decided` did not cover. A draft
    // that is gone since (written, or cleared) leaves nothing more to lose.
    bool changedSince(const State& decided) const;
    // What would be lost, in sentences; empty when nothing would.
    std::string describe(const State& state) const;

  private:
    bool writing() const;  // a recording or a pass of automation, which Stop would keep

    UiCommands& commands_;
    engine::EngineApp& app_;
    CaptureControl* capture_ = nullptr;
    std::function<std::string()> musicDraft_;
    model::VersionStore::Heads newHeads_;  // the branch heads when it was marked
    std::uint64_t newGeneration_ = 0;
};

}  // namespace supple::gui
