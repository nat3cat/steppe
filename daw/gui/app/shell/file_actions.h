// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The File actions (new, open, save, save as, import audio) with the system's
// file dialogs, and the questions before a project is replaced: what would be
// lost, and the plug-ins a crash report points at. Recovery and templates load
// a project the same way.
#pragma once

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "shell/app_actions.h"
#include "shell/collect_media.h"
#include "shell/locate_media.h"
#include "shell/native_dialogs.h"
#include "shell/recovery.h"
#include "shell/templates.h"
#include "shell/unsaved_work.h"
#include "supple/ui/root.h"
#include "supple/views/selection.h"

namespace supple::gui {

class SafeLoad;

// Where Save as puts a project: a folder of its own named after it, with its
// own media folder — <chosen folder>/<name>/<name>.json — unless the chosen
// folder already is <name>; from inside `current`'s folder, beside it.
std::filesystem::path projectFolderPath(std::filesystem::path chosen,
                                        const std::filesystem::path& current);

class FileActions {
  public:
    // `post` runs work on a later pass of the UI thread.
    FileActions(ui::Root& root, AppActions& actions, NativeDialogs& dialogs,
                NativeDialogs::Post post);

    UnsavedWork unsaved;
    Recovery recovery;
    Templates templates;
    CollectMedia collect;
    LocateMedia locate;

    // Menu/shortcut and native window-close requests share the registered action.
    void registerQuit(std::function<void()> quit, bool prompt = true);
    void openPath(const std::filesystem::path& path);
    // The project named at start could not be opened, and why.
    void showOpenFailed(const std::filesystem::path& path, const Error& error);
    // What opening changed or could not find (the warnings of `result`), before a
    // save writes the project like that. Nothing for a project that opened as it
    // was saved.
    void showOpened(const json::Value& result);
    // In projectFolderPath(); `history` keeps main's undo history too. Into another
    // folder it is a job: the project goes on while a worker copies its media.
    // `then` runs once the project is saved, and not at all if that fails.
    void saveAs(const std::filesystem::path& path, bool history = false,
                std::function<void()> then = {});
    // Each pass: ends a save whose job is over.
    void poll();
    // The save under way, for the status line: "Saving Song.json… 42%". Empty without one.
    std::string progress() const;
    // One file: onto the selected track (or a new one) at the playhead.
    // Several: a new track each. One undo step, once a worker has read them. `ended`
    // as for AudioEdit::import, which is what the app sets startImport to.
    using Ended = std::function<void(const Status&)>;
    void import(const std::vector<std::filesystem::path>& files, Ended ended = {});
    std::function<void(const std::vector<std::filesystem::path>& files,
                       std::optional<model::Id> track, double beat, Ended ended)>
        startImport;
    // The item menu's Export…: the system's save dialog (WAV or MIDI), named
    // after the heard take, in the project's folder (else mediaHome()); `write`
    // gets the answer.
    void exportItem(model::Id item, std::function<void(const std::filesystem::path&)> write);

    // --- the system's dialogs, which answer on the UI thread ---
    // An answer belongs to the project open when it was asked: when another
    // has replaced it meanwhile, the answer is dropped and that is said.
    void ask(NativeDialogs::Request request, std::function<void(NativeDialogs::Paths)> done);
    // A project to open once the discard question is answered. What the open
    // project has to lose since (an edit, a capture begun, a take refused while
    // the dialog was open) is asked about before `done`.
    void chooseProject(std::function<void(const std::filesystem::path&)> done);
    void chooseFolder(const std::filesystem::path& start,
                      std::function<void(std::filesystem::path)> done);
    void chooseAudio(const std::filesystem::path& start,  // any format that can be imported
                     std::function<void(std::filesystem::path)> done);
    void chooseImage(const std::filesystem::path& start,  // a PNG or JPEG (a render cover)
                     std::function<void(std::filesystem::path)> done);
    // One portable voice. An empty suggested name opens a file.
    void chooseInstrument(std::string suggested, std::function<void(std::string)> done);

    // --- a project that takes the open one's place ---
    // Ends a recording and a launcher capture (UnsavedWork::finish), then runs
    // `then` if nothing would be lost; otherwise asks Save / Don't save /
    // Cancel, naming a take whose commit was refused and music code not
    // written as a take. A Stop error aborts. Hidden and finite test runs do
    // not `prompt`, but end the recording and the capture as well.
    void confirmDiscard(const std::string& what, std::function<void()> then, bool prompt = true);
    // Before a project loads, asks about the plug-ins a crash report points
    // at (safe-load): the result of `project.plugins {args}` goes to `then`,
    // which returns whether it loaded; nothing runs when the question is
    // cancelled. Without safe-load, or without args, `then` runs at once with
    // an empty object. `what` titles the discard question, asked again when
    // the project has more to lose than when the check began.
    void checkPlugins(const std::string& what, json::Value args,
                      std::function<bool(const json::Value&)> then);
    void setSafeLoad(SafeLoad* safeLoad) { safeLoad_ = safeLoad; }
    // Another project is open now; `clean`: there is nothing in it to lose yet.
    void replaced(bool clean);
    // A save's (or template's) warnings, if it has any, in a popup: a plug-in
    // whose state could not be read keeps its earlier state.
    void showSaveWarnings(const std::string& what, const json::Value& result);

  private:
    struct DiscardRequest {
        std::string what;
        std::function<void()> then;
        UnsavedWork::State state;  // asked about
    };
    void showDiscard(const std::string& what, std::function<void()> then);
    // Whether the decision still covers what would be lost; asks again if not.
    bool confirmed(const DiscardRequest& request);
    void saveThen(const std::shared_ptr<DiscardRequest>& request);
    void cancelSave();
    // While a save is under way there is no other to begin: says so.
    bool refuseSecondSave() const;
    void chooseProjectFile(std::function<void(const std::filesystem::path&)> save);
    // Gives a project without a file one, then runs `then`.
    void saveFirst(std::function<void()> then);
    std::filesystem::path dialogStart() const;  // the project's file, else mediaHome()
    // In place, or where the user chooses for a project without a file.
    void saveProject(bool history);
    // project.save in the project's own file; false when refused. Warnings are shown.
    bool save(json::Value args = json::Value::object());

    // A save the interface waits for: its own, or somebody else's that an answer
    // to a question is to wait for.
    struct Waiting {
        std::string job;
        std::function<void()> then;
    };
    std::optional<Waiting> waiting_;

    ui::Root& root_;
    AppActions& actions_;
    UiCommands& commands_;
    engine::EngineApp& app_;
    views::Selection& selection_;
    NativeDialogs& dialogs_;
    NativeDialogs::Post post_;
    SafeLoad* safeLoad_ = nullptr;
};

}  // namespace supple::gui
