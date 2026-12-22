// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "file_actions.h"
#include <supple/base/paths.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <memory>

#include "launch_capture.h"
#include "safe_load.h"
#include "supple/gui/process.h"
#include "supple/product.h"
#include "supple/ui/dialog.h"
#include "supple/ui/list.h"
#include "supple/ui/popup.h"
#include "supple/ui/scroll_view.h"
#include "supple/ui/text_field.h"
#include "supple/ui/widgets.h"
#include "supple/views/item_gestures.h"
#include "supple/views/object_name.h"

namespace supple::gui {
namespace {

using Request = NativeDialogs::Request;

const NativeDialogs::Filter kProjects{"Projects", "json"};
const NativeDialogs::Filter kInstruments{"Instruments", "instrument"};
const NativeDialogs::Filter kMidiFiles{"MIDI files", "mid;midi"};

// `name` as a file name: what a file system refuses in one becomes "-".
std::string fileName(std::string name) {
    for (char& c : name)
        if (static_cast<unsigned char>(c) < 32 ||
            std::string_view("/\\:*?\"<>|").find(c) != std::string_view::npos)
            c = '-';
    return name;
}

// The saved project templates: a click starts a new project from one, a right
// click offers to delete it (`remove` is true when the file is gone).
class TemplateList : public ui::PopupRows {
  public:
    TemplateList(std::string id, ui::Root& root, std::vector<std::string> names,
                 std::function<void(const std::string&)> load,
                 std::function<bool(const std::string&)> remove)
        : PopupRows(std::move(id)),
          root_(root),
          names_(std::move(names)),
          load_(std::move(load)),
          remove_(std::move(remove)) {
        rowHeight = 34;
        layout.width = ui::SizeRule::fraction();
        layout.height = ui::SizeRule::fixed(
            rowHeight * static_cast<float>(std::min<std::size_t>(names_.size(), 12)));
        setCount(names_.size());
        paintRow = [this](ui::Canvas& c, std::size_t i, const ui::Rect& r, bool) {
            ui::drawIcon(c, ui::Icon::File, {r.x + 6, r.y, 20, r.h}, c.theme().color("accent"), 16);
            c.text({r.x + 34, r.y, r.w - 44, r.h}, names_[i], ui::Font::UiBold,
                   c.theme().type("small"), c.theme().color("ink"));
        };
        onActivate = [this](std::size_t i) {
            auto callback = load_;
            const std::string name = names_[i];
            root_.closePopup();  // destroys this list: nothing after but the callback
            callback(name);
        };
        onContext = [this](std::size_t i, ui::Point at) {
            ui::MenuItem item;
            item.icon = ui::Icon::Trash;
            item.label = "Delete \"" + names_[i] + "\"";
            item.run = [this, i] {
                if (!remove_(names_[i])) return;
                names_.erase(names_.begin() + static_cast<std::ptrdiff_t>(i));
                select(std::nullopt);
                setCount(names_.size());
                root_.relayout();
                root_.damageAll();
                if (names_.empty()) root_.closePopup();  // destroys this list
            };
            root_.openPopup(ui::makeMenu("file.template.context", {std::move(item)},
                                         [this] { root_.closePopup(); }),
                            ui::Rect{at.x, at.y, 0, 0}, ui::Placement::Below);
        };
    }

  private:
    ui::Root& root_;
    std::vector<std::string> names_;
    std::function<void(const std::string&)> load_;
    std::function<bool(const std::string&)> remove_;
};

// The ids (and commands) of a kind of template's prompt and list.
std::string templateIds(FileActions::Template kind) {
    return kind == FileActions::Template::Track ? "track.template" : "file.template";
}
std::string templateCommand(FileActions::Template kind) {
    return kind == FileActions::Template::Track ? "track.template" : "project.template";
}

// The track a track template is saved from: the first selected one but a master.
std::optional<model::Id> templateTrack(const model::Session& s, const UiState& ui) {
    for (const std::string& text : ui.selectedTracks) {
        const auto id = model::Id::parse(text);
        const model::Track* t = id ? s.tracks.find(*id) : nullptr;
        if (t && t->type != model::StripType::Master) return id;
    }
    return std::nullopt;
}

}  // namespace

FileActions::FileActions(ui::Root& root, AppActions& actions, NativeDialogs& dialogs,
                         NativeDialogs::Post post)
    : root_(root),
      actions_(actions),
      commands_(actions.commands()),
      app_(actions.app()),
      ui_(actions.ui()),
      dialogs_(dialogs),
      post_(std::move(post)) {
    markSaved();
    actions_.addUi("ui.file.new", "File: new project", [this] {
        confirmDiscard("Start a new project?", [this] {
            if (commands_.run("project.new", json::Value::object(), "New project")) markSaved();
        });
    });
    actions_.addUi("ui.file.open", "File: open project…", [this] {
        confirmDiscard("Open another project?", [this] {
            ask(
                {Request::Kind::Open, {kProjects}, dialogStart()},
                [this](auto paths) { openPath(paths.front()); }, true);
        });
    });
    actions_.addUi("ui.file.recover", "File: recover unsaved work…", [this] { openRecovery(); });
    actions_.addUi("ui.file.save", "File: save", [this] {
        if (app_.projectPath().empty())
            return chooseProjectFile([this](const auto& path) { saveAs(path); });
        if (save()) markSaved();
    });
    actions_.addUi("ui.file.save_as", "File: save as…",
                   [this] { chooseProjectFile([this](const auto& path) { saveAs(path); }); });
    // Main's undo and redo steps kept in the file too (project.save
    // {history: true}, ADR-0076): in place, or where the user chooses for a
    // project that has no file yet. A refusal says why in the status line.
    actions_.addUi("ui.file.save_history", "File: save with undo history", [this] {
        if (app_.projectPath().empty())
            return chooseProjectFile([this](const auto& path) { saveAs(path, true); });
        if (save(json::Value::object({{"history", true}}))) markSaved();
    });
    actions_.addUi("ui.file.template.save", "File: save template…", [this] { openSaveTemplate(); });
    actions_.addUi("ui.file.template.load", "File: load template…", [this] { openTemplateList(); });
    actions_.addUi("ui.track.template.save", "Track: save as template…",
                   [this] { openSaveTemplate(Template::Track); });
    actions_.addUi("ui.track.template.load", "Track: add from template…",
                   [this] { openTemplateList(Template::Track); });
    actions_.addUi("ui.file.import", "File: import…", [this] {
        ask({Request::Kind::OpenSeveral,
             {{"Audio and MIDI", "wav;flac;mp3;mid;midi"}, {"Audio", "wav;flac;mp3"}, kMidiFiles}},
            [this](const auto& paths) { (void)import(paths); });
    });
}

void FileActions::registerQuit(std::function<void()> quit, bool prompt) {
    actions_.addUi("ui.quit", "File: quit", [this, quit = std::move(quit), prompt] {
        // A popup only holds interactive quits that may need a discard decision.
        const bool idle = !(app_.engine() && app_.engine()->recording()) && !dirty() &&
                          !(capture_ && (capture_->lit() || capture_->kept())) &&
                          musicDraft().empty();
        if (!prompt || idle || !root_.popupOpen()) confirmDiscard("Quit?", quit, prompt);
    });
}

bool FileActions::currentProject(std::uint64_t generation) {
    if (app_.projectGeneration() == generation) return true;
    commands_.notices().error("The project changed while the dialog was open. Please try again.");
    return false;
}

void FileActions::ask(Request request, std::function<void(NativeDialogs::Paths)> done,
                      bool opening) {
    const auto generation = app_.projectGeneration();
    const auto version = app_.head().version;
    const auto branch = app_.versions().branch();
    // The launcher's take the first question finalized (or was told it
    // would lose): a capture begun, or a take refused, while the dialog is
    // open needs the question again.
    const std::string take = opening ? keptTake() : std::string();
    const std::string draft = opening ? musicDraft() : std::string();
    dialogs_.show(std::move(request), [this, generation, version, branch, take, draft, opening,
                                       done = std::move(done)](auto paths) {
        auto current = [this, generation] { return currentProject(generation); };
        if (!current()) return;
        auto complete = [current, done, paths = std::move(paths)] {
            // A replacement can also happen while the renewed prompt is open.
            if (current()) done(paths);
        };
        if (opening &&
            (app_.head().version != version || app_.versions().branch() != branch ||
             (app_.engine() && app_.engine()->recording()) ||
             (capture_ && (capture_->lit() || keptTake() != take)) || newMusicDraft(draft)))
            confirmDiscard("Open another project?", std::move(complete));
        else
            complete();
    });
}

bool FileActions::save(json::Value args) {
    const auto saved = commands_.run("project.save", std::move(args), "Save");
    if (saved) showSaveWarnings("Save", *saved);
    return saved.has_value();
}

void FileActions::showSaveWarnings(const std::string& what, const json::Value& result) {
    // A plug-in whose state could not be read: saved, but with its old state.
    // Said in a popup: a project that reopens without it is otherwise a surprise.
    const json::Value* warnings = result.find("warnings");
    if (!warnings || !warnings->isArray() || warnings->asArray().empty()) return;
    std::string text;
    for (const auto& w : warnings->asArray())
        if (const json::Value* m = w.find("message"); m && m->isString())
            text += (text.empty() ? "" : "\n") + m->asString();
    commands_.notices().error(what + ": " + text);
    showNotice("file.warning", ui::Icon::Warning, "Saved, but a plug-in's state could not be read",
               text);
}

namespace {
// "2026-11-14 09:12", local time.
std::string localStamp(std::int64_t unixMs) {
    const std::tm tm = localTime(static_cast<std::time_t>(unixMs / 1000));
    char text[32] = {};
    std::strftime(text, sizeof text, "%Y-%m-%d %H:%M", &tm);
    return text;
}

std::string diskSize(std::int64_t bytes) {
    char text[32] = {};
    if (bytes >= 1'000'000)
        std::snprintf(text, sizeof text, "%.1f MB", static_cast<double>(bytes) / 1e6);
    else
        std::snprintf(text, sizeof text, "%lld kB",
                      static_cast<long long>(std::max<std::int64_t>(1, (bytes + 999) / 1000)));
    return text;
}

std::string plural(std::int64_t n, const char* one, const char* many) {
    return std::to_string(n) + " " + (n == 1 ? one : many);
}

std::int64_t integerAt(const json::Value& v, const char* key) {
    const json::Value* f = v.find(key);
    return f && f->isNumber() ? static_cast<std::int64_t>(f->asDouble()) : 0;
}

constexpr std::size_t kRecoveryRows = 6;
}  // namespace

void FileActions::openRecovery() {
    if (root_.popupOpen()) root_.closePopups();
    auto listed = commands_.run("project.recoverable", json::Value::object(), "Recover");
    if (!listed) return;
    std::vector<const json::Value*> sessions;
    if (const json::Value* list = listed->find("sessions"); list && list->isArray())
        for (const json::Value& s : list->asArray()) sessions.push_back(&s);
    std::reverse(sessions.begin(), sessions.end());  // newest first
    // The open project's own leftovers come first: an autosave newer than its
    // file, and recordings a crash left out of it.
    bool newerAutosave = false;
    std::int64_t recordings = 0;
    if (auto info = commands_.tryRun("project.get")) {
        const json::Value* a = info->find("autosave_available");
        newerAutosave = a && a->isBool() && a->asBool();
        recordings = integerAt(*info, "recoverable");
    }
    const std::size_t projectRows = (newerAutosave ? 1 : 0) + (recordings > 0 ? 1 : 0);
    const bool nothing = sessions.empty() && projectRows == 0;
    const std::size_t shown = std::min(sessions.size(), kRecoveryRows);
    auto form = std::make_unique<ui::Dialog>("file.recover", ui::Icon::History,
                                             "Recover unsaved work", 650);
    auto& body = form->body();
    body.layout.gap = 9;
    body.emplace<ui::TextBlock>(
        "file.recover.text",
        nothing ? "Nothing to recover: every earlier unsaved project was saved or discarded."
                : std::string(product::kName) +
                      " stopped before this work was saved or discarded. Nothing is opened "
                      "until you choose; Later keeps it for File > Recover unsaved work…",
        ui::Font::Ui, "small", "ink-quiet");
    auto projectRow = [&](const std::string& id, const std::string& title,
                          const std::string& details, const std::string& action,
                          std::function<void()> run) {
        auto& line = body.emplace<ui::Node>(id);
        line.layout.dir = ui::Layout::Dir::Row;
        line.layout.height = ui::SizeRule::fixed(46);
        line.layout.align = ui::Layout::Align::Center;
        line.layout.padding = ui::Insets::xy(4, 3);
        line.layout.gap = 8;
        auto& text = line.emplace<ui::Node>(id + ".text");
        text.layout.dir = ui::Layout::Dir::Column;
        text.emplace<ui::Label>(id + ".title", title, ui::Font::UiBold, "small");
        text.emplace<ui::Label>(id + ".details", details, ui::Font::Ui, "caption", "ink-quiet");
        auto& button = line.emplace<ui::Button>(id + ".open", action, std::move(run));
        button.layout.width = ui::SizeRule::fixed(180);
        button.icon = ui::Icon::History;
        button.layout.height = ui::SizeRule::fixed(28);
    };
    if (newerAutosave) {
        // The one offered now: saving first must not make it "older".
        const std::string offered = app_.newerAutosave(app_.projectPath()).filename().string();
        const auto generation = app_.projectGeneration();
        const auto path = app_.projectPath();
        projectRow("file.recover.autosave", "This project's newer autosave",
                   "Changes made after it was last saved", "Open autosave",
                   [this, offered, generation, path] {
                       recoverProjectAutosave(offered, generation, path);
                   });
    }
    if (recordings > 0)
        projectRow("file.recover.recordings", "Recordings left out of this project",
                   plural(recordings, "recording was", "recordings were") +
                       " not added when recording stopped",
                   "Put back", [this] { recoverProjectRecordings(); });
    for (std::size_t i = 0; i < shown; ++i) {
        const json::Value& s = *sessions[i];
        const std::string session = s.find("session")->asString();
        const std::string name = s.find("name") ? s.find("name")->asString() : "";
        const std::string title = name.empty() ? "Untitled project" : name;
        const std::string size = diskSize(integerAt(s, "bytes"));
        std::string details;
        if (const json::Value* started = s.find("started_ms"); started && started->isNumber())
            details = "Started " + localStamp(integerAt(s, "started_ms"));
        else
            details = session;
        if (const json::Value* saved = s.find("autosaved_ms"); saved && saved->isNumber())
            details += " · autosaved " + localStamp(integerAt(s, "autosaved_ms")) + " · " +
                       plural(integerAt(s, "tracks"), "track", "tracks");
        else
            details += " · no autosave";
        if (const json::Value* b = s.find("branches"); b && b->isArray() && b->asArray().size() > 1)
            details += " · " +
                       plural(static_cast<std::int64_t>(b->asArray().size()), "branch", "branches");
        if (const auto takes = integerAt(s, "recordings"); takes > 0)
            details += " · " + plural(takes, "recording", "recordings");
        details += " · " + size;
        const std::string row = "file.recover.session." + std::to_string(i);
        auto& line = body.emplace<ui::Node>(row);
        line.layout.dir = ui::Layout::Dir::Row;
        line.layout.height = ui::SizeRule::fixed(46);
        line.layout.align = ui::Layout::Align::Center;
        line.layout.padding = ui::Insets::xy(4, 3);
        line.layout.gap = 8;
        auto& text = line.emplace<ui::Node>(row + ".text");
        text.layout.dir = ui::Layout::Dir::Column;
        text.emplace<ui::Label>(row + ".title", title, ui::Font::UiBold, "small");
        text.emplace<ui::Label>(row + ".details", details, ui::Font::Ui, "caption", "ink-quiet");
        auto& recover =
            line.emplace<ui::Button>("file.recover.open." + std::to_string(i), "Recover",
                                     [this, session, title] { recoverSession(session, title); });
        recover.icon = ui::Icon::History;
        recover.layout.width = ui::SizeRule::fixed(106);
        recover.layout.height = ui::SizeRule::fixed(28);
        auto& remove = line.emplace<ui::Button>(
            "file.recover.delete." + std::to_string(i), "Delete",
            [this, session, title, size] { confirmDeleteSession(session, title, size); });
        remove.symbol(ui::Icon::Trash);
        remove.layout.width = ui::SizeRule::fixed(34);
        remove.layout.height = ui::SizeRule::fixed(28);
    }
    if (sessions.size() > shown)
        body.emplace<ui::Label>("file.recover.more",
                                plural(static_cast<std::int64_t>(sessions.size() - shown),
                                       "older one is", "older ones are") +
                                    " not shown: recover or delete some of these to see them.",
                                ui::Font::Ui, "caption", "ink-quiet");
    auto& buttons = form->actions();
    buttons.emplace<ui::Node>("file.recover.space");
    auto& later = buttons.emplace<ui::Button>("file.recover.later", nothing ? "OK" : "Later",
                                              [this] { root_.closePopup(); });
    later.layout.width = ui::SizeRule::fixed(84);
    root_.openPopup(std::move(form), {}, ui::Placement::Center);
}

void FileActions::recoverProjectAutosave(const std::string& autosave, std::uint64_t generation,
                                         const std::filesystem::path& path) {
    root_.closePopup();
    // Offered for one project: another opened since (here or by an agent)
    // has its own autosaves, and this offer says nothing about them.
    auto same = [this, generation, path] {
        return app_.projectGeneration() == generation && app_.projectPath() == path;
    };
    if (!same()) {
        commands_.notices().error(
            "Another project was opened after this autosave was offered; nothing was "
            "loaded. Use File > Recover unsaved work… for the open project's own.");
        return;
    }
    confirmDiscard("Open the newer autosave?", [this, autosave, same] {
        if (!same()) {
            commands_.notices().error(
                "Another project was opened while the question was open; nothing was "
                "loaded.");
            return;
        }
        auto check = json::Value::object({{"autosave", true}});
        if (!autosave.empty()) check["autosave_file"] = autosave;
        checked(
            "Open the newer autosave?", std::move(check),
            [this, autosave, same](const json::Value& found) {
                if (!same()) {
                    commands_.notices().error(
                        "Another project was opened while the question was open; nothing was "
                        "loaded.");
                    return false;
                }
                auto args = json::Value::object({{"autosave", true}});
                // The file the check read is the file recovered.
                if (!autosave.empty())
                    args["autosave_file"] = autosave;
                else if (const json::Value* read = found.find("autosave"); read && read->isString())
                    args["autosave_file"] = read->asString();
                auto r = commands_.run("project.recover", std::move(args), "Recover");
                if (!r) return false;
                ui_.selectedTracks.clear();
                ui_.selectedItems.clear();
                // Not marked saved: the file on disk is still the older version.
                std::string text =
                    "Opened the newest autosave in place of the saved file. It is not saved yet: "
                    "save it to keep it.";
                if (const json::Value* warnings = r->find("warnings");
                    warnings && warnings->isArray())
                    for (const auto& w : warnings->asArray())
                        if (const json::Value* m = w.find("message"); m && m->isString())
                            text += "\n" + m->asString();
                showNotice("file.recovered", ui::Icon::Check, "Recovered the autosave", text);
                return true;
            });
    });
}

void FileActions::recoverProjectRecordings() {
    root_.closePopup();
    auto r = commands_.run("project.recover", json::Value::object(), "Recover");
    if (!r) return;
    std::int64_t count = 0;
    if (const json::Value* back = r->find("recovered"); back && back->isArray())
        count = static_cast<std::int64_t>(back->asArray().size());
    showNotice("file.recovered", ui::Icon::Check, "Recovered recordings",
               plural(count, "recording was", "recordings were") +
                   " put back where recorded (Undo removes them).");
}

void FileActions::recoverSession(const std::string& session, const std::string& title) {
    root_.closePopup();
    confirmDiscard("Recover \"" + title + "\"?", [this, session, title] {
        auto check = json::Value::object({{"session", session}});
        checked("Recover \"" + title + "\"?", std::move(check),
                [this, session, title](const json::Value&) {
                    auto args = json::Value::object({{"session", session}});
                    auto r = commands_.run("project.recover", std::move(args), "Recover");
                    if (!r) return false;
                    ui_.selectedTracks.clear();
                    ui_.selectedItems.clear();
                    // Not marked saved: it is unsaved until the user saves it.
                    std::string text;
                    if (const json::Value* a = r->find("autosave"); a && a->isString())
                        text = "Opened from its newest readable autosave.";
                    else
                        text = "It had no autosave: a new project holds what could be put back.";
                    if (const json::Value* back = r->find("recovered");
                        back && back->isArray() && !back->asArray().empty())
                        text += " " +
                                plural(static_cast<std::int64_t>(back->asArray().size()),
                                       "recording was", "recordings were") +
                                " put back (Undo removes them).";
                    text += " It is not saved yet: save it to keep it.";
                    if (const json::Value* warnings = r->find("warnings");
                        warnings && warnings->isArray())
                        for (const auto& w : warnings->asArray())
                            if (const json::Value* m = w.find("message"); m && m->isString())
                                text += "\n" + m->asString();
                    showNotice("file.recovered", ui::Icon::Check, "Recovered \"" + title + "\"",
                               text);
                    return true;
                });
    });
}

void FileActions::confirmDeleteSession(const std::string& session, const std::string& title,
                                       const std::string& size) {
    root_.closePopup();
    auto form = std::make_unique<ui::Dialog>("file.recover.confirm", ui::Icon::Warning,
                                             "Delete \"" + title + "\"?", 480);
    form->body().emplace<ui::TextBlock>(
        "file.recover.confirm.text",
        "Its folder (" + size + "), recordings included, is deleted for good.", ui::Font::Ui,
        "small", "ink-quiet");
    auto& row = form->actions();
    row.emplace<ui::Node>("file.recover.confirm.space");
    row.emplace<ui::Button>("file.recover.confirm.cancel", "Cancel", [this] {
        root_.closePopup();
        openRecovery();
    });
    auto& erase = row.emplace<ui::Button>("file.recover.confirm.delete", "Delete", [this, session] {
        root_.closePopup();
        auto args = json::Value::object({{"session", session}});
        commands_.run("project.recoverable.delete", std::move(args), "Delete");
        openRecovery();  // the rest, or that nothing is left
    });
    erase.icon = ui::Icon::Trash;
    erase.setTextColor("armed");
    root_.openPopup(std::move(form), {}, ui::Placement::Center);
}

void FileActions::showNotice(const std::string& id, ui::Icon icon, const std::string& title,
                             const std::string& text) {
    auto form = std::make_unique<ui::Dialog>(id, icon, title, 540);
    form->bodyLimit = 280;
    form->body().emplace<ui::TextBlock>(id + ".text", text, ui::Font::Ui, "small", "ink");
    auto& row = form->actions();
    row.emplace<ui::Node>(id + ".space");
    row.emplace<ui::Button>(id + ".ok", "OK", [this] { root_.closePopup(); }).primary = true;
    root_.openPopup(std::move(form), {}, ui::Placement::Center);
}

void FileActions::markSaved() {
    savedHeads_ = app_.versions().heads();
    projectGeneration_ = app_.projectGeneration();
}

bool FileActions::dirty() const {
    // Any branch counts: the file keeps them all (an agent may be editing
    // one the user is not looking at).
    return app_.projectGeneration() != projectGeneration_ || app_.versions().heads() != savedHeads_;
}

void FileActions::checked(const std::string& what, json::Value args,
                          std::function<bool(const json::Value&)> then) {
    if (!safeLoad_) {
        (void)then(json::Value::object());
        return;
    }
    // The safe-load question stays open as long as the person leaves it: what
    // the discard decision covered can change meanwhile (an agent's edit or
    // capture, a take refused). Then the decision is asked again, which
    // finalizes, instead of loading. The load that did
    // not happen sets back the overrides its answers made (SafeLoad::finish's
    // undo, once this returns false), so the new decision is asked on a later
    // pass, never from inside the answer: a load run now would see the
    // plug-in still overridden, ask nothing, open, and then have its choice
    // reverted under it. A "normally" answer has
    // settled the plug-in's reports already, so only the others are asked
    // again.
    const auto generation = app_.projectGeneration();
    const auto version = app_.head().version;
    const auto branch = app_.versions().branch();
    const std::string take = keptTake();
    const std::string draft = musicDraft();
    json::Value again = args;
    safeLoad_->check(std::move(args), [this, what, generation, version, branch, take, draft,
                                       again = std::move(again),
                                       then = std::move(then)](const json::Value& found) {
        if (!currentProject(generation)) return false;
        const bool changed = app_.head().version != version || app_.versions().branch() != branch ||
                             (app_.engine() && app_.engine()->recording()) ||
                             (capture_ && (capture_->lit() || keptTake() != take)) ||
                             newMusicDraft(draft);
        if (!changed) return then(found);
        post_([this, generation, what, again, then] {
            if (!currentProject(generation)) return;
            confirmDiscard(what, [this, what, again, then] { checked(what, again, then); });
        });
        return false;
    });
}

void FileActions::openPath(const std::filesystem::path& path) {
    auto check = json::Value::object({{"path", path.string()}});
    checked("Open another project?", std::move(check), [this, path](const json::Value& found) {
        auto args = json::Value::object({{"path", path.string()}});
        // The bytes the check read are the bytes opened.
        if (const json::Value* hash = found.find("hash"); hash && hash->isString())
            args["expect_hash"] = hash->asString();
        auto opened = commands_.run("project.open", std::move(args), "Open");
        if (opened) {
            ui_.selectedTracks.clear();
            ui_.selectedItems.clear();
            markSaved();
            // An offer made for the project this replaced no longer applies.
            if (root_.find("file.recover")) root_.closePopups();
            // A crash left work beside it: offered, never loaded (ADR-0078).
            const json::Value* a = opened->find("autosave_available");
            if ((a && a->isBool() && a->asBool()) || integerAt(*opened, "recoverable") > 0)
                openRecovery();
        }
        return opened.has_value();
    });
}

void FileActions::showOpenFailed(const std::filesystem::path& path, const Error& error) {
    showNotice("file.openfailed", ui::Icon::Warning, "The project could not be opened",
               path.string() + "\n" + error.message + "\nA new project is open instead.");
}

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

void FileActions::saveAs(const std::filesystem::path& path, bool history) {
    const std::filesystem::path p = projectFolderPath(path, app_.projectPath());
    std::error_code ec;
    if (std::filesystem::exists(p, ec) && p != app_.projectPath()) {
        commands_.notices().error("Save as: " + p.string() +
                                  " already exists. Choose another name.");
        return;
    }
    auto args = json::Value::object({{"path", p.string()}});
    if (history) args["history"] = true;
    if (save(std::move(args))) markSaved();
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

void FileActions::chooseImage(const std::filesystem::path& start,
                              std::function<void(std::filesystem::path)> done) {
    ask({Request::Kind::Open, {{"Images", "png;jpg;jpeg"}}, start},
        [done = std::move(done)](const auto& paths) { done(paths.front()); });
}

void FileActions::chooseInstrument(std::string suggested, std::function<void(std::string)> done) {
    if (suggested.empty())
        return ask({Request::Kind::Open, {kInstruments}},
                   [done = std::move(done)](const auto& paths) { done(paths.front().string()); });
    const std::string name = fileName(std::move(suggested));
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

void FileActions::exportItem(model::Id item) {
    const model::Session& s = app_.head();
    const model::Item* it = s.items.find(item);
    const model::Take* take = it && it->activeTake ? s.takes.find(*it->activeTake) : nullptr;
    if (!take || !take->source)
        return commands_.notices().error("Export: the item has no material");
    const bool midi = take->source->kind == model::Kind::Midi;
    // The file is named as the item is referred to (views::objectName).
    const std::string name = fileName(take->name.empty() ? views::objectName(s, item) : take->name);
    const auto folder = app_.projectPath().empty() ? mediaHome() : app_.projectDir();
    std::error_code ec;
    if (!folder.empty()) std::filesystem::create_directories(folder, ec);
    ask({Request::Kind::Save,
         {midi ? kMidiFiles : NativeDialogs::Filter{"WAV audio", "wav"}},
         folder / (name + (midi ? ".mid" : ".wav"))},
        [this, item](const auto& paths) {
            auto args =
                json::Value::object({{"item", item.str()}, {"path", paths.front().string()}});
            const auto r = commands_.run("item.export", std::move(args), "Export");
            if (!r) return;
            const std::filesystem::path written = r->find("path")->asString();
            commands_.notices().say("Exported " + written.filename().string());
        });
}

void FileActions::openSaveTemplate(Template kind) {
    if (root_.popupOpen()) root_.closePopups();
    replaceTemplate_.clear();
    const std::string ids = templateIds(kind);
    std::string title = "Save project template";
    if (kind == Template::Track) {
        const auto track = templateTrack(app_.head(), ui_);
        if (!track)
            return commands_.notices().error("Save track template: select a channel or buss first");
        title = "Save " + model::trackLabel(app_.head(), *track) + " as a track template";
    }
    auto form = std::make_unique<ui::Dialog>(ids + ".save", ui::Icon::Save, title, 520);
    auto& row = form->body().emplace<ui::Node>(ids + ".row");
    row.layout.dir = ui::Layout::Dir::Row;
    row.layout.height = ui::SizeRule::fixed(28);
    row.layout.gap = 8;
    auto& name = row.emplace<ui::TextField>(ids + ".name", "", "Template name");
    name.layout.width = ui::SizeRule::fraction();
    name.onSubmit = [this, kind](const std::string& text) { saveTemplate(text, kind); };
    name.onCancel = [this] { root_.closePopup(); };
    row.emplace<ui::Button>(ids + ".commit", "Save",
                            [this, kind, &name] { saveTemplate(name.text(), kind); })
        .primary = true;
    row.emplace<ui::Button>(ids + ".cancel", "Cancel", [this] { root_.closePopup(); });
    form->body()
        .emplace<ui::Label>(ids + ".status", "", ui::Font::Ui, "small", "ink-quiet")
        .layout.height = ui::SizeRule::fixed(18);
    root_.openPopup(std::move(form), {}, ui::Placement::Center);
    root_.focus(&name);
}

void FileActions::saveTemplate(const std::string& name, Template kind) {
    const std::string ids = templateIds(kind), command = templateCommand(kind) + ".save";
    auto* status = dynamic_cast<ui::Label*>(root_.find(ids + ".status"));
    json::Value args = json::Value::object();
    if (kind == Template::Track) {
        const auto track = templateTrack(app_.head(), ui_);
        if (!track)
            return commands_.notices().error("Save track template: select a channel or buss first");
        args["track"] = track->str();
    }
    args["name"] = name;
    args["replace"] = !name.empty() && name == replaceTemplate_;
    auto saved = commands_.tryRun(command, std::move(args));
    if (saved) {
        replaceTemplate_.clear();
        if (root_.find(ids + ".save")) root_.closePopup();
        if (kind == Template::Project) showSaveWarnings("Save template", *saved);
        return;
    }
    if (!status) return commands_.notices().error(saved.error(), "Save template");
    if (saved.error().code == "template.exists") {
        replaceTemplate_ = name;
        status->setText("\"" + name + "\" exists. Save again to replace it.");
    } else {
        status->setText(saved.error().message);
    }
    root_.damageAll();
}

void FileActions::openTemplateList(Template kind) {
    if (root_.popupOpen()) root_.closePopups();
    const bool track = kind == Template::Track;
    const std::string ids = templateIds(kind), command = templateCommand(kind);
    auto listed = commands_.run(command + ".list", json::Value::object(), "Templates");
    if (!listed) return;
    std::vector<std::string> names;
    for (const json::Value& t : (*listed)["templates"].asArray())
        names.push_back(t.find("name")->asString());
    auto form = std::make_unique<ui::Dialog>(
        ids + "s", track ? ui::Icon::Track : ui::Icon::Folder,
        track ? "Add track from template" : "Load project template", 468);
    if (names.empty())
        form->body().emplace<ui::TextBlock>(
            ids + "s.none",
            track ? "No track templates yet: Track > Save as template… "
                    "saves the selected track."
                  : "No templates yet: File > Save template… saves one.",
            ui::Font::Ui, "small", "ink-quiet");
    else
        form->body().emplace<TemplateList>(
            ids + ".list", root_, std::move(names),
            [this, track](const std::string& name) {
                if (track) return loadTrackTemplate(name);
                confirmDiscard("Start a new project from \"" + name + "\"?",
                               [this, name] { loadTemplate(name); });
            },
            [this, command](const std::string& name) {
                auto args = json::Value::object({{"name", name}});
                return commands_.run(command + ".delete", std::move(args), "Delete template")
                    .has_value();
            });
    if (form->find(ids + ".list"))
        form->body().emplace<ui::Label>(ids + "s.hint", "Right-click a template to delete it.",
                                        ui::Font::Ui, "caption", "ink-quiet");
    auto& footer = form->actions();
    footer.emplace<ui::Node>(ids + ".space");
    footer.emplace<ui::Button>(ids + ".close", "Close", [this] { root_.closePopup(); });
    root_.openPopup(std::move(form), {}, ui::Placement::Center);
}

// A track template's strip goes last under the master, selected.
void FileActions::loadTrackTemplate(const std::string& name) {
    auto args = json::Value::object({{"name", name}});
    if (auto added = commands_.run("track.template.load", std::move(args), "Add from template"))
        ui_.selectedTracks = {(*added)["track"].asString()};
}

void FileActions::loadTemplate(const std::string& name) {
    auto load = [this, name](const json::Value&) {
        auto args = json::Value::object({{"name", name}});
        if (!commands_.run("project.template.load", std::move(args), "Load template")) return false;
        ui_.selectedTracks.clear();
        ui_.selectedItems.clear();
        markSaved();
        return true;
    };
    if (!safeLoad_) {
        (void)load(json::Value::object());
        return;
    }
    // The plug-ins a template names are checked where the template is; a template that cannot be
    // found is for the load itself to report.
    std::string where;
    if (auto listed = commands_.tryRun("project.template.list"))
        if (const json::Value* all = listed->find("templates"); all && all->isArray())
            for (const auto& t : all->asArray()) {
                const json::Value* n = t.find("name");
                const json::Value* p = t.find("path");
                if (n && p && n->isString() && p->isString() && n->asString() == name)
                    where = p->asString();
            }
    if (where.empty()) {
        (void)load(json::Value::object());
        return;
    }
    auto check = json::Value::object({{"path", where}, {"template", true}});
    checked("Start a new project from \"" + name + "\"?", std::move(check), load);
}

Status FileActions::import(const std::vector<std::filesystem::path>& files) {
    // One file: onto the selected track (or a new one) at the playhead. Several:
    // a new track each, all at the playhead — one undo step.
    const actions::Context ctx = actions_.context();
    const Status imported = commands_.tryTransact("Import", [&]() -> Status {
        for (std::size_t i = 0; i < files.size(); ++i) {
            std::string track;
            if (files.size() == 1 && !ui_.selectedTracks.empty()) {
                track = ui_.selectedTracks.front();
            } else {
                auto add = json::Value::object({{"name", files[i].stem().string()}});
                auto t = commands_.tryRun("track.add", std::move(add));
                if (!t) return std::move(t).error();
                track = (*t)["track"].asString();
            }
            auto item = json::Value::object({{"track", track}, {"position", ctx.playheadBeats}});
            item[views::importArg(files[i])] = files[i].string();
            SUPPLE_TRY(commands_.tryRun("item.add", std::move(item)));
        }
        return {};
    });
    if (!imported) commands_.notices().error(imported.error(), "Import");
    return imported;
}

struct FileActions::DiscardRequest {
    std::string what;
    std::function<void()> then;
    std::uint64_t generation, version;
    std::string branch;
    std::string take;   // the kept take it was asked about (CaptureControl::takeKey)
    std::string draft;  // the music draft's revision it was asked about (setMusicDraft)
};

bool FileActions::finalize() {
    // Recording is not a version until Stop commits its takes, nor a launcher
    // capture until its commit (one undo step, as the toggle's off). Decide
    // whether anything would be lost only after them; a refused commit keeps
    // the take, which the question then names.
    if (app_.engine() && app_.engine()->recording() &&
        !commands_.run("transport.stop", json::Value::object(), "Stop"))
        return false;
    if (capture_) (void)capture_->finalize();
    return true;
}

std::string FileActions::keptTake() { return capture_ ? capture_->takeKey() : std::string(); }

bool FileActions::newMusicDraft(const std::string& decided) const {
    const std::string now = musicDraft();
    return !now.empty() && now != decided;
}

bool FileActions::revalidateDiscard(const std::shared_ptr<DiscardRequest>& request) {
    // A stale request must not even stop recording in the replacement project.
    if (!currentProject(request->generation)) return false;
    const bool recording = app_.engine() && app_.engine()->recording();
    if (!finalize()) return false;
    if (recording || app_.head().version != request->version ||
        app_.versions().branch() != request->branch || keptTake() != request->take ||
        newMusicDraft(request->draft)) {
        // The old decision did not cover these takes/edits. Ask even if an
        // intervening save made this revision clean, or capture was empty.
        showDiscard(request->what, request->then);
        return false;
    }
    return true;
}

void FileActions::confirmDiscard(const std::string& what, std::function<void()> then, bool prompt) {
    if (!finalize()) return;
    if (!prompt || (!dirty() && keptTake().empty() && musicDraft().empty())) return then();
    showDiscard(what, std::move(then));
}

void FileActions::showDiscard(const std::string& what, std::function<void()> then) {
    auto request = std::make_shared<DiscardRequest>(
        DiscardRequest{what, std::move(then), app_.projectGeneration(), app_.head().version,
                       app_.versions().branch(), keptTake(), musicDraft()});
    // A take whose commit was refused: what is lost, and that Cancel keeps it.
    // With nothing else unsaved there is nothing to save: the question is
    // only whether to go on and lose it, asked with the action's own verb
    // ("Quit", "Open", "Start", "Recover"), Cancel focused.
    const bool unsaved = dirty();
    const std::string lost = capture_ ? capture_->lostLine(unsaved) : std::string();
    std::string text = unsaved ? "The project has unsaved changes." : "";
    if (!lost.empty()) text += (text.empty() ? "" : " ") + lost;
    // Music code lives in its editor, not the project: no save here keeps it.
    const bool draft = !request->draft.empty();
    if (draft) {
        text += text.empty() ? "" : " ";
        if (request->draft.starts_with("writing:"))
            text +=
                "Music code is still being written. Continuing may cancel it. "
                "Choose Cancel to wait for it to finish.";
        else if (request->draft.starts_with("drawing-")) {
            text += "Your music draft has unwritten automation. Cancel to return to the drawing. ";
            if (unsaved) text += "Save project includes only completed changes.";
        } else {
            text +=
                "Your music code has not been written as a take and may be lost. Cancel to go back "
                "and write a take.";
            if (unsaved) text += " Save project includes only completed takes.";
        }
    }
    const std::string saveLabel = draft ? "Save project" : "Save";
    const std::string verb = what.substr(0, what.find_first_of(" ?"));
    auto form = std::make_unique<ui::Dialog>("file.confirm", ui::Icon::Warning, what, 494);
    form->body().emplace<ui::TextBlock>("file.confirm.text", text, ui::Font::Ui, "small", "ink");
    auto& row = form->actions();
    row.emplace<ui::Node>("file.confirm.space");
    // Each button copies what it needs first: closePopup destroys the button.
    if (unsaved)
        row.emplace<ui::Button>("file.confirm.save", saveLabel,
                                [this, request] {
                                    auto keep = request;
                                    root_.closePopup();
                                    if (!revalidateDiscard(keep)) return;
                                    if (app_.projectPath().empty()) {
                                        // Save as first; continue after the dialog answers.
                                        chooseProjectFile([this, keep](const auto& path) {
                                            if (!revalidateDiscard(keep)) return;
                                            saveAs(path);
                                            if (!dirty() && revalidateDiscard(keep)) keep->then();
                                        });
                                        return;
                                    }
                                    if (save()) {
                                        markSaved();
                                        if (revalidateDiscard(keep)) keep->then();
                                    }
                                })
            .primary = true;
    row.emplace<ui::Button>("file.confirm.discard", unsaved ? std::string("Don't save") : verb,
                            [this, request] {
                                auto keep = request;
                                root_.closePopup();
                                if (!revalidateDiscard(keep)) return;
                                keep->then();
                            })
        .setTextColor("armed");
    ui::Node* cancel = &row.emplace<ui::Button>("file.confirm.cancel", "Cancel", [this, request] {
        const auto generation = request->generation;
        root_.closePopup();
        (void)currentProject(generation);
    });
    root_.openPopup(std::move(form), {}, ui::Placement::Center);
    if (!unsaved) root_.focus(cancel);
}

}  // namespace supple::gui
