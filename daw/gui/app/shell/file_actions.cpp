// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "shell/file_actions.h"

#include <utility>

#include "shell/question.h"
#include "shell/safe_load.h"
#include "shell/warning_words.h"
#include "supple/base/paths.h"
#include "supple/engine/importable.h"
#include "supple/gui/process.h"
#include "supple/json/get.h"
#include "supple/model/active_take.h"
#include "supple/rpc/protocol.h"
#include "supple/views/object_name.h"

namespace supple::gui {
namespace {

using Request = NativeDialogs::Request;

const NativeDialogs::Filter kProjects{"Projects", "json"};
const NativeDialogs::Filter kInstruments{"Instruments", "instrument"};
const NativeDialogs::Filter kMidiFiles{"MIDI files", "mid;midi"};

std::string importExtensions(bool audio, bool midi) {
    std::string out;
    for (const engine::ImportType& type : engine::importTypes())
        if (type.midi ? midi : audio) out += (out.empty() ? "" : ";") + std::string(type.extension);
    return out;
}

}  // namespace

std::filesystem::path projectFolderPath(std::filesystem::path chosen,
                                        const std::filesystem::path& current) {
    namespace fs = std::filesystem;
    // Only .json counts: "My song v1.2" has a dot, not an extension.
    if (!supple::paths::extensionIs(chosen, ".json")) chosen += ".json";
    const fs::path stem = chosen.stem();
    fs::path base = chosen.parent_path();
    if (base.filename() == stem) return chosen;  // already the project's own folder
    // From inside the current project's folder, a new name goes beside it.
    std::error_code ec;
    if (!current.empty() && fs::equivalent(base, current.parent_path(), ec))
        base = base.parent_path();
    return base / stem / chosen.filename();
}

FileActions::FileActions(ui::Root& root, AppActions& actions, NativeDialogs& dialogs,
                         NativeDialogs::Post post)
    : unsaved(actions.commands()),
      recovery(root, actions.commands(), *this),
      templates(root, actions, *this),
      collect(root, actions.commands(),
              [this](std::function<void()> then) { saveFirst(std::move(then)); }),
      locate(
          root, actions.commands(),
          {.folder = [this](const auto& start, auto done) { chooseFolder(start, std::move(done)); },
           .file = [this](const auto& start, auto done) { chooseAudio(start, std::move(done)); },
           .save = [this](auto then) { saveFirst(std::move(then)); }}),
      root_(root),
      actions_(actions),
      commands_(actions.commands()),
      app_(actions.app()),
      selection_(actions.selection()),
      dialogs_(dialogs),
      post_(std::move(post)) {
    actions_.addUi("ui.file.new", "File: new project", [this] {
        confirmDiscard("Start a new project?", [this] {
            if (commands_.run("project.new", json::Value::object(), "New project")) replaced(true);
        });
    });
    actions_.addUi("ui.file.open", "File: open project…", [this] {
        confirmDiscard("Open another project?",
                       [this] { chooseProject([this](const auto& path) { openPath(path); }); });
    });
    actions_.addUi("ui.file.recover", "File: recover unsaved work…", [this] { recovery.open(); });
    actions_.addUi("ui.file.save", "File: save", [this] { saveProject(false); });
    actions_.addUi("ui.file.save_as", "File: save as…", [this] {
        if (!refuseSecondSave()) chooseProjectFile([this](const auto& path) { saveAs(path); });
    });
    // Main's undo and redo steps kept in the file too (ADR-0008).
    actions_.addUi("ui.file.save_history", "File: save with undo history",
                   [this] { saveProject(true); });
    actions_.addUi("ui.file.save_cancel", "File: cancel save", [this] { cancelSave(); });
    actions_.setEnabled("ui.file.save_cancel",
                        [this](const actions::Context&) { return app_.saving().has_value(); });
    actions_.addUi("ui.file.collect_media", "File: collect recordings…",
                   [this] { collect.open(); });
    actions_.setEnabled("ui.file.collect_media",
                        [this](const actions::Context&) { return !collect.running(); });
    actions_.addUi("ui.file.collect_cancel", "File: cancel collecting",
                   [this] { collect.cancel(); });
    actions_.setEnabled("ui.file.collect_cancel",
                        [this](const actions::Context&) { return collect.running(); });
    actions_.addUi("ui.file.find_media", "File: find missing audio…", [this] { locate.open(); });
    actions_.setEnabled("ui.file.find_media",
                        [this](const actions::Context&) { return !locate.running(); });
    actions_.addUi("ui.file.find_cancel", "File: cancel finding missing audio",
                   [this] { locate.cancel(); });
    actions_.setEnabled("ui.file.find_cancel",
                        [this](const actions::Context&) { return locate.running(); });
    actions_.addUi("ui.file.import", "File: import…", [this] {
        ask({Request::Kind::OpenSeveral,
             {{"Audio and MIDI", importExtensions(true, true)},
              {"Audio", importExtensions(true, false)},
              {kMidiFiles.name, importExtensions(false, true)}}},
            [this](const auto& paths) { import(paths); });
    });
}

void FileActions::registerQuit(std::function<void()> quit, bool prompt) {
    actions_.addUi("ui.quit", "File: quit", [this, quit = std::move(quit), prompt] {
        // A popup only holds interactive quits that may need a discard decision.
        if (!prompt || unsaved.idle() || !root_.popupOpen()) confirmDiscard("Quit?", quit, prompt);
    });
}

// --- the system's dialogs

void FileActions::ask(Request request, std::function<void(NativeDialogs::Paths)> done) {
    dialogs_.show(std::move(request),
                  [this, asked = unsaved.state(), done = std::move(done)](auto paths) {
                      if (unsaved.sameProject(asked)) done(std::move(paths));
                  });
}

void FileActions::chooseProject(std::function<void(const std::filesystem::path&)> done) {
    ask({Request::Kind::Open, {kProjects}, dialogStart()},
        [this, asked = unsaved.state(), done = std::move(done)](const auto& paths) {
            const std::filesystem::path path = paths.front();
            if (!unsaved.changedSince(asked)) return done(path);
            confirmDiscard("Open another project?", [this, asked, done, path] {
                if (unsaved.sameProject(asked)) done(path);
            });
        });
}

std::filesystem::path FileActions::dialogStart() const {
    if (!app_.projectPath().empty()) return app_.projectPath();
    const std::filesystem::path home = mediaHome();
    if (home.empty()) return {};
    std::error_code ec;
    std::filesystem::create_directories(home, ec);  // a dialog cannot start in a missing folder
    return home;
}

void FileActions::chooseProjectFile(std::function<void(const std::filesystem::path&)> save) {
    ask({Request::Kind::Save, {kProjects}, dialogStart()},
        [save = std::move(save)](const auto& paths) { save(paths.front()); });
}

void FileActions::chooseFolder(const std::filesystem::path& start,
                               std::function<void(std::filesystem::path)> done) {
    ask({Request::Kind::Folder, {}, start},
        [done = std::move(done)](const auto& paths) { done(paths.front()); });
}

void FileActions::chooseAudio(const std::filesystem::path& start,
                              std::function<void(std::filesystem::path)> done) {
    ask({Request::Kind::Open, {{"Audio", importExtensions(true, false)}}, start},
        [done = std::move(done)](const auto& paths) { done(paths.front()); });
}

void FileActions::chooseImage(const std::filesystem::path& start,
                              std::function<void(std::filesystem::path)> done) {
    ask({Request::Kind::Open, {{"Images", "png;jpg;jpeg"}}, start},
        [done = std::move(done)](const auto& paths) { done(paths.front()); });
}

void FileActions::chooseInstrument(std::string suggested, std::function<void(std::string)> done) {
    if (suggested.empty())
        return ask({Request::Kind::Open, {kInstruments}},
                   [done = std::move(done)](const auto& paths) { done(paths.front().string()); });
    const std::string name = paths::portableName(suggested);
    const auto folder = mediaHome();
    auto candidate = folder / (name + ".instrument");
    std::error_code ec;
    for (int n = 2; !folder.empty() && n <= 1000 && std::filesystem::exists(candidate, ec); ++n)
        candidate = folder / (name + " " + std::to_string(n) + ".instrument");
    ask({Request::Kind::Save, {kInstruments}, candidate},
        [done = std::move(done)](const auto& paths) {
            auto path = paths.front();
            if (!supple::paths::extensionIs(path, ".instrument")) path += ".instrument";
            done(path.string());
        });
}

void FileActions::exportItem(model::Id item,
                             std::function<void(const std::filesystem::path&)> write) {
    const model::Session& s = app_.head();
    const model::Item* it = s.items.find(item);
    const model::Take* take = model::activeTake(s, it);
    if (!take || !take->source)
        return commands_.notices().error("Export: the item has no material");
    const bool midi = take->source->kind == model::Kind::Midi;
    // The file is named as the item is referred to (views::objectName).
    const std::string name =
        paths::portableName(take->name.empty() ? views::objectName(s, item) : take->name);
    const auto folder = app_.projectPath().empty() ? mediaHome() : app_.projectDir();
    std::error_code ec;
    if (!folder.empty()) std::filesystem::create_directories(folder, ec);
    ask({Request::Kind::Save,
         {midi ? kMidiFiles : NativeDialogs::Filter{"WAV audio", "wav"}},
         folder / (name + (midi ? ".mid" : ".wav"))},
        [write = std::move(write)](const auto& paths) { write(paths.front()); });
}

// --- saving

bool FileActions::save(json::Value args) {
    const auto saved = commands_.run("project.save", std::move(args), "Save");
    if (!saved) return false;
    showSaveWarnings("Save", *saved);
    return true;
}

bool FileActions::refuseSecondSave() const {
    const auto saving = app_.saving();
    if (saving)
        commands_.notices().error("Save: the project is still being saved as " +
                                  saving->path.filename().string() + ".");
    return saving.has_value();
}

void FileActions::saveProject(bool history) {
    if (app_.projectPath().empty()) {
        if (!refuseSecondSave())
            chooseProjectFile([this, history](const auto& path) { saveAs(path, history); });
        return;
    }
    auto args = json::Value::object();
    if (history) args["history"] = true;
    (void)save(std::move(args));
}

void FileActions::saveAs(const std::filesystem::path& path, bool history,
                         std::function<void()> then) {
    const std::filesystem::path p = projectFolderPath(path, app_.projectPath());
    std::error_code ec;
    if (std::filesystem::exists(p, ec) && p != app_.projectPath()) {
        commands_.notices().error("Save as: " + p.string() +
                                  " already exists. Choose another name.");
        return;
    }
    auto args = json::Value::object({{"path", p.string()}});
    if (history) args["history"] = true;
    if (p == app_.projectPath()) {
        if (save(std::move(args)) && then) then();
        return;
    }
    args["job"] = true;
    if (const auto started = commands_.run("project.save", std::move(args), "Save"))
        waiting_ = Waiting{json::text(*started, "job"), std::move(then)};
}

void FileActions::saveFirst(std::function<void()> then) {
    if (!refuseSecondSave())
        chooseProjectFile(
            [this, then = std::move(then)](const auto& path) { saveAs(path, false, then); });
}

void FileActions::cancelSave() {
    if (const auto saving = app_.saving())
        (void)commands_.run("job.cancel", json::Value::object({{"job", saving->job}}), "Save");
}

std::string FileActions::progress() const {
    const auto saving = app_.saving();
    if (!saving) return {};
    const std::string name = saving->path.filename().string();
    const auto job = commands_.dispatcher().jobs().status(saving->job);
    const json::Value* at = job ? job->find("progress") : nullptr;
    const double fraction = at ? json::number(*at, "fraction") : 0.0;
    if (fraction >= 1.0 && app_.engine() && app_.engine()->recording())
        return name + " is saved when the recording ends";
    return "Saving " + name + "… " + std::to_string(static_cast<int>(100.0 * fraction)) + "%";
}

void FileActions::poll() {
    collect.poll();
    locate.poll();
    if (!waiting_) return;
    const auto job = commands_.dispatcher().jobs().status(waiting_->job);
    const std::string status = job ? json::text(*job, "status") : std::string();
    if (status == "running") return;
    const Waiting ended = *std::exchange(waiting_, std::nullopt);
    const Notices& notices = commands_.notices();
    if (status == "done") {
        const json::Value* result = job->find("result");
        const std::filesystem::path file = result ? json::text(*result, "path") : std::string();
        notices.say("Saved " + file.filename().string());
        if (result) showSaveWarnings("Save", *result);
        if (ended.then)
            post_(ended.then);  // it may replace the project, which a pass's end must not
    } else if (status == "failed") {
        const json::Value* error = job->find("error");
        notices.error(error ? rpc::errorFromJson(*error) : Error("project.save", "it failed"),
                      "Save");
    } else {
        notices.say("Save cancelled");
    }
}

void FileActions::showSaveWarnings(const std::string& what, const json::Value& result) {
    // A plug-in whose state could not be read: saved, but with its old state.
    // Said in a popup: a project that reopens without it is otherwise a surprise.
    std::string text = warningLines(result);
    if (text.empty()) return;
    text.erase(0, 1);
    commands_.notices().error(what + ": " + text);
    openMessage(root_, "file.warning", ui::Icon::Warning,
                "Saved, but a plug-in's state could not be read", text);
}

// --- opening

void FileActions::openPath(const std::filesystem::path& path) {
    checkPlugins("Open another project?", json::Value::object({{"path", path.string()}}),
                 [this, path](const json::Value& found) {
                     auto args = json::Value::object({{"path", path.string()}});
                     // The bytes the check read are the bytes opened.
                     if (const std::string hash = json::text(found, "hash"); !hash.empty())
                         args["expect_hash"] = hash;
                     const auto opened = commands_.run("project.open", std::move(args), "Open");
                     if (!opened) return false;
                     replaced(true);
                     // A crash left work beside it: offered, never loaded (ADR-0078).
                     if (json::flag(*opened, "autosave_available") ||
                         json::integer(*opened, "recoverable") > 0)
                         recovery.open();
                     showOpened(*opened);  // over the offer, which it does not answer
                     return true;
                 });
}

void FileActions::showOpenFailed(const std::filesystem::path& path, const Error& error) {
    openMessage(root_, "file.openfailed", ui::Icon::Warning, "The project could not be opened",
                path.string() + "\n" + error.message + "\nA new project is open instead.");
}

void FileActions::showOpened(const json::Value& result) {
    const std::vector<std::string> sentences = warningSentences(result);
    if (sentences.empty()) return;
    const int all = static_cast<int>(json::items(result, "warnings").size());
    if (warningsOf(result, "project.newer_minor") == all) {
        commands_.notices().say(sentences.front());  // nothing was lost
        return;
    }
    std::string text;
    for (const std::string& line : sentences)
        text += (text.empty() ? "" : "\n\n") + views::objectNames(app_.head(), line);
    using Answer = Question::Answer;
    std::vector<Answer> answers = {{.id = "file.opened.ok", .label = "OK"}};
    const int missing = warningsOf(result, "project.media_missing");
    if (missing > 0)
        answers.push_back({.id = "file.opened.find",
                           .label = "Find…",
                           .run = [this] { locate.open(); },
                           .kind = Answer::Kind::Primary,
                           .icon = ui::Icon::Search,
                           .focused = true});
    openQuestion(root_, {.id = "file.opened",
                         .icon = ui::Icon::Warning,
                         .title = missing == all ? "Audio files are missing"
                                                 : "The project did not open as it was saved",
                         .text = std::move(text),
                         .width = 540,
                         .limit = 280,
                         .answers = std::move(answers)});
}

void FileActions::replaced(bool clean) {
    selection_.follow(app_.projectGeneration());
    if (clean) unsaved.markNew();
    recovery.withdraw();
    collect.withdraw();
    locate.withdraw();
}

void FileActions::import(const std::vector<std::filesystem::path>& files, Ended ended) {
    std::optional<model::Id> track;
    if (files.size() == 1 && !selection_.tracks().empty()) track = selection_.tracks().front();
    if (startImport) startImport(files, track, actions_.context().playheadBeats, std::move(ended));
}

// --- the questions before a project is replaced

void FileActions::checkPlugins(const std::string& what, json::Value args,
                               std::function<bool(const json::Value&)> then) {
    if (!safeLoad_ || args.asObject().empty()) {
        (void)then(json::Value::object());
        return;
    }
    // The question stays open as long as the person leaves it. When the
    // project has more to lose by then, the discard question is asked again
    // instead of loading. The load that did not happen sets back the overrides
    // its answers made (SafeLoad::finish's undo, once this returns false), so
    // that question comes on a later pass, never from inside the answer: a
    // load run now would see the plug-in still overridden, ask nothing, open,
    // and then have its choice reverted under it. A "normally" answer has
    // settled the plug-in's reports already, so only the others are asked
    // again.
    safeLoad_->check(args, [this, what, args, asked = unsaved.state(),
                            then = std::move(then)](const json::Value& found) {
        if (!unsaved.sameProject(asked)) return false;
        if (!unsaved.changedSince(asked)) return then(found);
        post_([this, what, args, asked, then] {
            if (!unsaved.sameProject(asked)) return;
            confirmDiscard(what, [this, what, args, then] { checkPlugins(what, args, then); });
        });
        return false;
    });
}

void FileActions::confirmDiscard(const std::string& what, std::function<void()> then, bool prompt) {
    // Whether anything would be lost is known once these are over.
    if (!unsaved.finish()) return;
    if (!prompt || unsaved.idle()) return then();
    showDiscard(what, std::move(then));
}

bool FileActions::confirmed(const DiscardRequest& request) {
    // A stale request must not even stop recording in the replacement project.
    if (!unsaved.sameProject(request.state)) return false;
    const bool recording = app_.engine() && app_.engine()->recording();
    if (!unsaved.finish()) return false;
    if (!recording && !unsaved.changedSince(request.state)) return true;
    // The old decision did not cover these takes/edits. Ask even if an
    // intervening save made this revision clean, or capture was empty.
    showDiscard(request.what, request.then);
    return false;
}

void FileActions::saveThen(const std::shared_ptr<DiscardRequest>& request) {
    if (!confirmed(*request)) return;
    const auto saved = [this, request] {
        if (confirmed(*request)) request->then();
    };
    if (const auto saving = app_.saving()) {  // it writes the project as it is when it ends
        waiting_ = Waiting{saving->job, saved};
        return;
    }
    if (!app_.projectPath().empty()) {
        if (save()) saved();
        return;
    }
    // Save as first; continue after the dialog answers and the save is over.
    chooseProjectFile([this, request, saved](const auto& path) {
        if (confirmed(*request)) saveAs(path, false, saved);
    });
}

void FileActions::showDiscard(const std::string& what, std::function<void()> then) {
    const auto request =
        std::make_shared<DiscardRequest>(DiscardRequest{what, std::move(then), unsaved.state()});
    if (waiting_) waiting_->then = nullptr;  // this question's answer counts, not an earlier one's
    const bool dirty = unsaved.dirty() || app_.saving();
    const std::string& draft = request->state.draft;
    using Answer = Question::Answer;
    std::vector<Answer> answers;
    if (dirty)
        answers.push_back({.id = "file.confirm.save",
                           .label = draft.empty() ? "Save" : "Save project",
                           .run = [this, request] { saveThen(request); },
                           .kind = Answer::Kind::Primary});
    // With nothing to save, the question is only whether to go on and lose
    // it: asked with the action's own verb ("Quit", "Open", "Start",
    // "Recover"), Cancel focused.
    answers.push_back({.id = "file.confirm.discard",
                       .label = dirty ? "Don't save" : what.substr(0, what.find_first_of(" ?")),
                       .run =
                           [this, request] {
                               if (!confirmed(*request)) return;
                               cancelSave();
                               request->then();
                           },
                       .kind = Answer::Kind::Destructive});
    answers.push_back({.id = "file.confirm.cancel",
                       .label = "Cancel",
                       .run = [this, request] { (void)unsaved.sameProject(request->state); },
                       .focused = !dirty});
    openQuestion(root_, {.id = "file.confirm",
                         .icon = ui::Icon::Warning,
                         .title = what,
                         .text = unsaved.describe(request->state),
                         .answers = std::move(answers)});
}

}  // namespace supple::gui
