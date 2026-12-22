// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "shell/recovery.h"

#include <algorithm>
#include <cstdio>
#include <ctime>
#include <memory>
#include <utility>
#include <vector>

#include "shell/file_actions.h"
#include "shell/question.h"
#include "supple/gui/process.h"
#include "supple/json/get.h"
#include "supple/product.h"
#include "supple/ui/dialog.h"
#include "supple/ui/popup.h"
#include "supple/ui/root.h"

namespace supple::gui {
namespace {

constexpr std::size_t kShown = 6;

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

std::string counted(std::size_t n, const char* one, const char* many) {
    return std::to_string(n) + " " + (n == 1 ? one : many);
}

std::string recordingsBack(std::size_t n) {
    return counted(n, "recording was", "recordings were") + " put back";
}

// A row of the list: a title over its details, with room for its buttons.
ui::Node& addEntry(ui::Node& body, const std::string& id, const std::string& title,
                   const std::string& details) {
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
    return line;
}

ui::Button& addButton(ui::Node& line, std::string id, std::string label, float width,
                      std::function<void()> run) {
    auto& button = line.emplace<ui::Button>(std::move(id), std::move(label), std::move(run));
    button.layout.width = ui::SizeRule::fixed(width);
    button.layout.height = ui::SizeRule::fixed(28);
    return button;
}

}  // namespace

Recovery::Session Recovery::describe(const json::Value& s) {
    Session out;
    out.id = json::text(s, "session");
    out.title = json::text(s, "name");
    if (out.title.empty()) out.title = "Untitled project";
    out.size = diskSize(json::integer(s, "bytes"));
    out.details =
        s.find("started_ms") ? "Started " + localStamp(json::integer(s, "started_ms")) : out.id;
    auto add = [&out](const std::string& part) { out.details += " · " + part; };
    auto count = [&s](const char* key) { return static_cast<std::size_t>(json::integer(s, key)); };
    if (s.find("autosaved_ms")) {
        add("autosaved " + localStamp(json::integer(s, "autosaved_ms")));
        add(counted(count("tracks"), "track", "tracks"));
    } else {
        add("no autosave");
    }
    if (const auto n = json::items(s, "branches").size(); n > 1)
        add(counted(n, "branch", "branches"));
    if (const auto n = count("recordings"); n > 0) add(counted(n, "recording", "recordings"));
    add(out.size);
    return out;
}

void Recovery::open() {
    if (root_.popupOpen()) root_.closePopups();
    const auto listed = commands_.run("project.recoverable", json::Value::object(), "Recover");
    if (!listed) return;
    const json::Array& sessions = json::items(*listed, "sessions");
    // The open project's own leftovers come first: an autosave newer than its
    // file, and recordings a crash left out of it.
    const auto project = commands_.tryRun("project.get");
    const bool autosave = project && json::flag(*project, "autosave_available");
    const auto recordings =
        static_cast<std::size_t>(project ? json::integer(*project, "recoverable") : 0);
    const bool nothing = sessions.empty() && !autosave && recordings == 0;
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
    if (autosave) {
        // The one offered now: saving first must not make it "older".
        const Offer offer{app_.newerAutosave(app_.projectPath()).filename().string(),
                          app_.projectGeneration(), app_.projectPath()};
        auto& line = addEntry(body, "file.recover.autosave", "This project's newer autosave",
                              "Changes made after it was last saved");
        addButton(line, "file.recover.autosave.open", "Open autosave", 180, [this, offer] {
            openAutosave(offer);
        }).icon = ui::Icon::History;
    }
    if (recordings > 0) {
        auto& line =
            addEntry(body, "file.recover.recordings", "Recordings left out of this project",
                     counted(recordings, "recording was", "recordings were") +
                         " not added when recording stopped");
        addButton(line, "file.recover.recordings.open", "Put back", 180, [this] {
            putRecordingsBack();
        }).icon = ui::Icon::History;
    }
    const std::size_t shown = std::min(sessions.size(), kShown);
    for (std::size_t i = 0; i < shown; ++i) {
        const Session session = describe(sessions[sessions.size() - 1 - i]);  // newest first
        const std::string n = std::to_string(i);
        auto& line = addEntry(body, "file.recover.session." + n, session.title, session.details);
        addButton(line, "file.recover.open." + n, "Recover", 106, [this, session] {
            openSession(session);
        }).icon = ui::Icon::History;
        addButton(line, "file.recover.delete." + n, "Delete", 34, [this, session] {
            askDelete(session);
        }).symbol(ui::Icon::Trash);
    }
    if (sessions.size() > shown)
        body.emplace<ui::Label>("file.recover.more",
                                counted(sessions.size() - shown, "older one is", "older ones are") +
                                    " not shown: recover or delete some of these to see them.",
                                ui::Font::Ui, "caption", "ink-quiet");
    auto& buttons = form->actions();
    buttons.emplace<ui::Node>("file.recover.space");
    buttons
        .emplace<ui::Button>("file.recover.later", nothing ? "OK" : "Later",
                             [this] { root_.closePopup(); })
        .layout.width = ui::SizeRule::fixed(84);
    root_.openPopup(std::move(form), {}, ui::Placement::Center);
}

void Recovery::withdraw() {
    if (root_.find("file.recover")) root_.closePopups();
}

bool Recovery::stands(const Offer& offer, const char* refusal) const {
    if (app_.projectGeneration() == offer.generation && app_.projectPath() == offer.project)
        return true;
    commands_.notices().error(refusal);
    return false;
}

void Recovery::openAutosave(const Offer& offer) {
    static constexpr const char* kWhat = "Open the newer autosave?";
    static constexpr const char* kReplaced =
        "Another project was opened while the question was open; nothing was loaded.";
    root_.closePopup();
    // Another project (opened here or by an agent) has its own autosaves, and
    // this offer says nothing about them.
    if (!stands(offer,
                "Another project was opened after this autosave was offered; nothing was "
                "loaded. Use File > Recover unsaved work… for the open project's own."))
        return;
    auto check = json::Value::object({{"autosave", true}});
    if (!offer.file.empty()) check["autosave_file"] = offer.file;
    files_.confirmDiscard(kWhat, [this, offer, check = std::move(check)] {
        if (!stands(offer, kReplaced)) return;
        files_.checkPlugins(kWhat, check, [this, offer](const json::Value& found) {
            if (!stands(offer, kReplaced)) return false;
            auto args = json::Value::object({{"autosave", true}});
            // The file the check read is the file recovered.
            const std::string file =
                offer.file.empty() ? json::text(found, "autosave") : offer.file;
            if (!file.empty()) args["autosave_file"] = file;
            const auto opened = commands_.run("project.recover", std::move(args), "Recover");
            if (!opened) return false;
            // Not marked saved: the file on disk is still the older version.
            files_.replaced(false);
            openMessage(root_, "file.recovered", ui::Icon::Check, "Recovered the autosave",
                        "Opened the newest autosave in place of the saved file. It is not saved "
                        "yet: save it to keep it." +
                            warningLines(*opened));
            return true;
        });
    });
}

void Recovery::putRecordingsBack() {
    root_.closePopup();
    const auto done = commands_.run("project.recover", json::Value::object(), "Recover");
    if (!done) return;
    openMessage(root_, "file.recovered", ui::Icon::Check, "Recovered recordings",
                recordingsBack(json::items(*done, "recovered").size()) +
                    " where recorded (Undo removes them).");
}

void Recovery::openSession(const Session& session) {
    root_.closePopup();
    const std::string what = "Recover \"" + session.title + "\"?";
    const auto args = json::Value::object({{"session", session.id}});
    files_.confirmDiscard(what, [this, what, args, title = session.title] {
        files_.checkPlugins(what, args, [this, args, title](const json::Value&) {
            const auto opened = commands_.run("project.recover", args, "Recover");
            if (!opened) return false;
            files_.replaced(false);  // unsaved until the user saves it
            std::string text = opened->find("autosave")
                                   ? "Opened from its newest readable autosave."
                                   : "It had no autosave: a new project holds what could be put "
                                     "back.";
            if (const auto n = json::items(*opened, "recovered").size(); n > 0)
                text += " " + recordingsBack(n) + " (Undo removes them).";
            text += " It is not saved yet: save it to keep it.";
            openMessage(root_, "file.recovered", ui::Icon::Check, "Recovered \"" + title + "\"",
                        text + warningLines(*opened));
            return true;
        });
    });
}

void Recovery::askDelete(const Session& session) {
    root_.closePopup();
    using Kind = Question::Answer::Kind;
    openQuestion(
        root_,
        {.id = "file.recover.confirm",
         .icon = ui::Icon::Warning,
         .title = "Delete \"" + session.title + "\"?",
         .text = "Its folder (" + session.size + "), recordings included, is deleted for good.",
         .width = 480,
         .answers = {
             {.id = "file.recover.confirm.cancel", .label = "Cancel", .run = [this] { open(); }},
             {.id = "file.recover.confirm.delete",
              .label = "Delete",
              .run =
                  [this, id = session.id] {
                      commands_.run("project.recoverable.delete",
                                    json::Value::object({{"session", id}}), "Delete");
                      open();  // the rest, or that nothing is left
                  },
              .kind = Kind::Destructive,
              .icon = ui::Icon::Trash}}});
}

}  // namespace supple::gui
