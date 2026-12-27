// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "shell/unsaved_work.h"

#include "arrange/launch_capture.h"

namespace supple::gui {

UnsavedWork::UnsavedWork(UiCommands& commands) : commands_(commands), app_(commands.app()) {
    markNew();
}

void UnsavedWork::markNew() {
    newHeads_ = app_.versions().heads();
    newGeneration_ = app_.projectGeneration();
}

bool UnsavedWork::dirty() const {
    // Any branch counts: the file keeps them all (an agent may be editing
    // one the user is not looking at).
    if (!app_.projectPath().empty()) return app_.projectUnsaved();
    return app_.projectGeneration() != newGeneration_ || app_.versions().heads() != newHeads_;
}

bool UnsavedWork::writing() const {
    return app_.engine() && (app_.engine()->recording() || app_.automation().passRuns());
}

bool UnsavedWork::idle() const {
    return !writing() && !dirty() && !app_.saving() &&
           !(capture_ && (capture_->lit() || capture_->kept())) && state().draft.empty();
}

bool UnsavedWork::finish() {
    // Neither is a version until it is committed; a refused commit keeps the take.
    if (writing() && !commands_.run("transport.stop", json::Value::object(), "Stop")) return false;
    if (capture_) (void)capture_->finalize();
    return true;
}

UnsavedWork::State UnsavedWork::state() const {
    return {app_.projectGeneration(), app_.head().version, app_.versions().branch(),
            capture_ ? capture_->takeKey() : std::string(),
            musicDraft_ ? musicDraft_() : std::string()};
}

bool UnsavedWork::sameProject(const State& decided) const {
    if (app_.projectGeneration() == decided.generation) return true;
    commands_.notices().error("The project changed while the dialog was open. Please try again.");
    return false;
}

bool UnsavedWork::changedSince(const State& decided) const {
    const State now = state();
    return now.version != decided.version || now.branch != decided.branch || writing() ||
           (capture_ && capture_->lit()) || now.take != decided.take ||
           (!now.draft.empty() && now.draft != decided.draft);
}

std::string UnsavedWork::describe(const State& state) const {
    std::string text;
    auto say = [&text](std::string_view sentence) {
        if (!text.empty() && !sentence.empty()) text += " ";
        text += sentence;
    };
    const bool unsaved = dirty();
    if (const auto saving = app_.saving())
        say("The project is still being saved as " + saving->path.filename().string() + ".");
    else if (unsaved)
        say("The project has unsaved changes.");
    // A take whose commit was refused: what is lost, and that Cancel keeps it.
    if (capture_) say(capture_->lostLine(unsaved));
    // Music code lives in its editor, not the project: no save here keeps it.
    if (state.draft.empty()) return text;
    if (state.draft.starts_with("writing:")) {
        say("Music code is still being written. Continuing may cancel it. Choose Cancel to wait "
            "for it to finish.");
    } else if (state.draft.starts_with("drawing-")) {
        say("Your music draft has unwritten automation. Cancel to return to the drawing.");
        if (unsaved) say("Save project includes only completed changes.");
    } else {
        say("Your music code has not been written as a take and may be lost. Cancel to go back "
            "and write a take.");
        if (unsaved) say("Save project includes only completed takes.");
    }
    return text;
}

}  // namespace supple::gui
