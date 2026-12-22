// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Browse text without running it. Opening takes a copy of the exact revision
// on screen. Inserting takes just the prefix and is a single local edit.
#include "music/music_editor.h"
#include "music/music_widgets.h"

#include <SDL3/SDL_keycode.h>
#include <supple/ui/controls.h>
#include <supple/ui/dialog.h>
#include <supple/ui/list.h>
#include <supple/ui/popup.h>
#include <supple/ui/root.h>
#include <supple/ui/text_area.h>
#include <supple/ui/text_field.h>
#include <algorithm>

namespace supple::gui {
namespace {
using namespace music_ui;

class LibraryWindow final : public ui::Node {
  public:
    std::function<void(Value, bool)> onOpen;
    std::function<void(std::string)> onInsert;
    std::function<void()> onSave, onInstrument;

    LibraryWindow(UiCommands& commands, ui::Root& parent, bool fixed, const std::string& length,
                  bool canSave, const std::string& current, bool instrument)
        : Node("music.shelf"), commands_(commands), root_(parent) {
        layout.dir = Dir::Column;
        layout.width = SizeRule::fixed(958);
        layout.height = SizeRule::fixed(584);
        auto& heading = emplace<ui::PanelBar>("music.shelf.header", 48);
        auto& title =
            heading.emplace<ui::Heading>("music.shelf.heading", ui::Icon::Folder, "Music library");
        title.layout.width = SizeRule::fraction();
        if (instrument)
            button(
                heading, "music.shelf.instrument", "Open instrument…",
                [this] {
                    auto callback = onInstrument;
                    root_.closePopup();
                    callback();
                },
                160)
                .icon = ui::Icon::Piano;
        auto& save = button(
            heading, "music.shelf.save", "Save current draft…",
            [this] {
                auto callback = onSave;
                root_.closePopup();
                callback();
            },
            164);
        save.icon = ui::Icon::Save;
        save.enabled = canSave;
        copy_ = &button(
            heading, "music.shelf.copy", "Copy folder path",
            [this] {
                root_.setClipboard(directory_);
                status_->setText("Copied " + directory_);
            },
            142);
        auto close = [this] { root_.closePopup(); };
        copy_->symbol(ui::Icon::Copy);
        copy_->layout.width = SizeRule::fixed(30);
        button(heading, "music.shelf.close", "Close", close).symbol(ui::Icon::Close);

        auto& body = emplace<ui::Node>("music.shelf.body");
        body.layout.dir = Dir::Row;
        body.layout.padding = ui::Insets::all(14);
        body.layout.gap = 14;
        auto& left = body.emplace<ui::Node>("music.shelf.left");
        left.layout.dir = Dir::Column;
        left.layout.width = SizeRule::fixed(238);
        left.layout.gap = 9;
        search_ = &left.emplace<ui::TextField>("music.shelf.search", "", "Find by name");
        search_->search = true;
        search_->layout.height = SizeRule::fixed(32);
        list_ = &left.emplace<ui::List>("music.shelf.list");
        list_->rowHeight = 37;
        list_->paintRow = [this](ui::Canvas& c, std::size_t i, const ui::Rect& r, bool selected) {
            if (i >= names_.size()) return;
            const auto& t = c.theme();
            ui::drawIcon(c, ui::Icon::Code, {r.x + 8, r.y, 18, r.h},
                         t.color(selected ? "accent" : "ink-faint"));
            c.text({r.x + 34, r.y, r.w - 45, r.h}, names_[i],
                   selected ? ui::Font::UiBold : ui::Font::Ui, t.type("small"), t.color("ink"));
        };
        list_->onSelect = [this](auto i) { select(i); };
        list_->onActivate = [this](auto) { open(); };
        search_->onChange = [this](const auto&) {
            pages_.clear();
            readPage();
        };
        search_->onSubmit = [this](const auto&) { open(); };
        search_->onCancel = close;
        search_->onOtherKey = [this](const auto& e) {
            if (e.key != SDLK_DOWN && e.key != SDLK_UP) return false;
            root_.focus(list_);
            return list_->onKey(e);
        };
        auto& nav = row(left, "music.shelf.pages", 26);
        back_ = &button(nav, "music.shelf.back", "Previous", [this] {
            if (pages_.empty()) return;
            pages_.pop_back();
            readPage();
        });
        next_ = &button(nav, "music.shelf.next", "Next", [this] {
            if (after_.empty()) return;
            pages_.push_back(after_);
            readPage();
        });

        back_->icon = ui::Icon::Previous;
        next_->icon = ui::Icon::Next;
        back_->layout.width = next_->layout.width = SizeRule::fraction();
        auto& right = body.emplace<ui::Node>("music.shelf.right");
        right.layout.dir = Dir::Column;
        right.layout.gap = 6;
        title_ = &right.emplace<ui::Heading>("music.shelf.title", ui::Icon::None, "");
        title_->layout.height = SizeRule::fixed(26);
        about_ = &label(right, "music.shelf.about", "");
        about_->layout.height = SizeRule::fixed(20);
        text_ = &right.emplace<ui::TextArea>("music.shelf.code", "");
        text_->readOnly = true;
        text_->lua = true;
        text_->onCancel = close;
        auto& actions = row(right, "music.shelf.buttons", 29);
        keep_ = &actions.emplace<ui::Toggle>("music.shelf.keep", "Keep " + length + " beats",
                                             "playing");
        keep_->layout.width = SizeRule::fixed(139);
        actions.emplace<ui::Node>().layout.width = SizeRule::fraction();
        keep_->setOn(fixed);
        keep_->enabled = !fixed;
        keep_->textSize = "small";
        insert_ =
            &button(actions, "music.shelf.insert", "Insert functions", [this] { insert(); }, 143);
        open_ = &button(actions, "music.shelf.open", "Open copy", [this] { open(); }, 106);
        insert_->icon = ui::Icon::Plus;
        open_->icon = ui::Icon::Copy;
        open_->primary = true;
        auto& bar = emplace<ui::PanelBar>("music.shelf.footer", 32);
        status_ = &label(bar, "music.shelf.status", "");
        status_->layout.width = SizeRule::fraction();
        readPage(current);
    }
    void focusSearch() { root_.focus(search_); }

  private:
    void readPage(const std::string& preselect = {}) {
        auto args = Value::object({{"search", search_->text()}, {"limit", 24}});
        if (!pages_.empty()) args["after"] = pages_.back();
        auto page = commands_.tryRun("music.library.list", std::move(args), kOrigin);
        after_.clear();
        names_.clear();
        skipped_.clear();
        std::size_t index = 0;
        if (page) {
            directory_ = str(*page, "directory");
            after_ = str(*page, "next");
            for (const auto& entry : (*page)["entries"].asArray()) {
                auto name = str(entry, "name");
                if (name == preselect) index = names_.size();
                names_.push_back(std::move(name));
            }
            const auto& skipped = (*page)["skipped"].asArray();
            if (!skipped.empty())
                skipped_ =
                    "Skipped " + str(skipped[0], "name") + "    " + str(skipped[0], "message");
        }
        // Don't offer a different program under Enter just because this
        // program was saved beyond the first page. Keep the lookup bounded.
        if (!preselect.empty() && !after_.empty() && preselect > after_) {
            search_->setText(preselect);
            search_->selectAll();
            return readPage();
        }
        enable(*copy_, !directory_.empty());
        enable(*back_, !pages_.empty());
        enable(*next_, !after_.empty());
        list_->setCount(names_.size());
        list_->select(names_.empty() ? std::nullopt : std::optional(index));
        if (!names_.empty()) list_->scrollTo(index);
        select(index);
        if (!page) status_->setText(page.error().message);
    }

    void select(std::size_t i) {
        selected_ = {};
        if (i >= names_.size()) {
            title_->setText(search_->text().empty() ? "No scores here yet" : "No matches");
            title_->setMark("");
            about_->setText("Save a draft here to use its sound in another song.");
            status_->setText(skipped_.empty() ? "Put a line with -- @example between your "
                                                "functions and the notes that play them."
                                              : skipped_);
        } else {
            auto result = get(names_[i], "all");
            title_->setText(names_[i]);
            title_->setMark("");
            about_->setText("");
            if (result) {
                selected_ = std::move(*result);
                title_->setMark(number(selected_["length"].asDouble()) + " beats    Seed " +
                                    std::to_string(selected_["seed"].asInt()) +
                                    (selected_["material"].asBool() ? "    Recording" : "") +
                                    (selected_["uses_part"].asBool() ? "    MIDI part" : ""),
                                "track-teal");
                about_->setText(str(selected_, "about"));
                status_->setText(
                    !skipped_.empty() ? skipped_
                    : selected_["has_functions"].asBool()
                        ? "Insert copies the code above -- @example. Open keeps your "
                          "current destination, recording and MIDI part."
                        : "Open keeps your current destination, recording and MIDI part. Add -- "
                          "@example to share functions separately.");
            } else
                status_->setText(result.error().message);
        }
        text_->setText(str(selected_, "source"));
        text_->setCaret(0);
        enable(*open_, !selected_.isNull());
        enable(*insert_, !selected_.isNull() && selected_["has_functions"].asBool());
    }
    Result<Value> get(const std::string& name, const char* part) {
        return commands_.tryRun("music.library.get",
                                Value::object({{"name", name}, {"part", part}}), kOrigin);
    }
    void open() {
        if (selected_.isNull()) return;
        auto callback = onOpen;
        auto program = std::move(selected_);
        const bool keep = keep_->on();
        root_.closePopup();
        callback(std::move(program), keep);
    }
    void insert() {
        if (!insert_->enabled) return;
        auto prefix = get(str(selected_, "name"), "functions");
        if (!prefix) return status_->setText(prefix.error().message);
        if (str(*prefix, "hash") != str(selected_, "hash"))
            return status_->setText("The score has changed. Select it again before inserting.");
        auto callback = onInsert;
        root_.closePopup();
        callback(str(*prefix, "source"));
    }

    UiCommands& commands_;
    ui::Root& root_;
    ui::TextField* search_ = nullptr;
    ui::List* list_ = nullptr;
    ui::Button *back_ = nullptr, *next_ = nullptr, *copy_ = nullptr, *insert_ = nullptr,
               *open_ = nullptr;
    ui::Label *title_ = nullptr, *about_ = nullptr, *status_ = nullptr;
    ui::TextArea* text_ = nullptr;
    ui::Toggle* keep_ = nullptr;
    std::string directory_, after_, skipped_;
    std::vector<std::string> names_, pages_;
    Value selected_;
};
}  // namespace

void MusicEditor::library() {
    if (publishing()) return;
    auto& root = panel_.root();
    auto page = std::make_unique<LibraryWindow>(commands_, root, draft_.pinned(), draft_.length,
                                                !draft_.source.empty(), file_->name,
                                                !draft_.env && !conflict_ && !!chooseInstrument);
    page->onInstrument = [this] { chooseVoiceFile(VoiceDialog::Open); };
    page->onOpen = [this](Value program, bool keep) {
        replace([this, program = std::move(program), keep] { openProgram(program, keep); });
    };
    page->onInsert = [this](std::string text) { insertFunctions(std::move(text)); };
    page->onSave = [this] { saveProgram(); };
    auto* focus = page.get();
    root.openPopup(std::move(page), {}, ui::Placement::Center);
    focus->focusSearch();
}

void MusicEditor::openProgram(Value program, bool keepLength) {
    if (!w_.code || publishing()) return;
    remember();
    draft_.name = str(program, "name");
    file_ = std::make_shared<LibraryFile>(
        LibraryFile{draft_.name, str(program, "hash"), str(program, "about"),
                    number(program["length"].asDouble()), program["material"].asBool(),
                    program["uses_part"].asBool()});
    draft_.source = str(program, "source");
    draft_.seed = std::to_string(program["seed"].asInt());
    if (!draft_.pinned() && !keepLength) {
        draft_.length = number(program["length"].asDouble());
        cover_ = false;
    }
    draft_.values.clear();
    for (const auto& [key, value] : program["controls"].asObject())
        draft_.values[key] = value.asDouble();
    showProgram();
}

void MusicEditor::insertFunctions(std::string text) {
    if (!w_.code || publishing() || text.empty()) return;
    if (draft_.source.find(text) != std::string::npos)
        return status("This code is already in the draft.");
    if (text.back() != '\n') text += '\n';
    text += '\n';
    if (draft_.source.size() + text.size() > 65536)
        return status("These functions would take the draft over 64 KiB. Copy a smaller section.");
    remember();
    draft_.source.insert(0, text);
    showCode();
    w_.code->setText(draft_.source);
    w_.code->setCaret(text.size());
    panel_.root().focus(w_.code);
    changed();
    schedule(Clock::now());
}

void MusicEditor::saveProgram() {
    if (!w_.code || publishing()) return;
    auto dialog =
        std::make_unique<ui::Dialog>("music.save", ui::Icon::Save, "Save to music library", 552);
    auto* content = &dialog->body();
    content->layout.gap = 9;
    label(*content, "music.save.name.label", "Name");
    auto& name = content->emplace<ui::TextField>("music.save.name",
                                                 file_->name.empty() ? draft_.name : file_->name);
    name.layout.height = SizeRule::fixed(30);
    label(*content, "music.save.about.label", "Description");
    auto& about = content->emplace<ui::TextField>("music.save.about", file_->about,
                                                  "What makes this sound worth keeping?");
    about.layout.height = SizeRule::fixed(30);
    // An opened program's demonstration and the take it is being tried on
    // can have different spans and inputs. Make the file settings explicit.
    auto& settings = row(*content, "music.save.settings", 30);
    label(settings, "music.save.period", "Example beats").layout.width = SizeRule::fixed(102);
    auto& period = settings.emplace<ui::TextField>(
        "music.save.length", file_->length.empty() ? draft_.length : file_->length);
    period.layout.width = SizeRule::fixed(82);
    settings.emplace<ui::Node>().layout.width = SizeRule::fraction();
    auto& material = settings.emplace<ui::Toggle>("music.save.material", "Recording", "playing");
    material.layout.width = SizeRule::fixed(112);
    material.layout.height = SizeRule::fixed(28);
    material.setOn(file_->hash.empty() ? draft_.input != "none" : file_->material);
    auto& part = settings.emplace<ui::Toggle>("music.save.part", "MIDI part", "playing");
    part.layout.width = SizeRule::fixed(108);
    part.layout.height = SizeRule::fixed(28);
    part.setOn(file_->hash.empty() ? draft_.part != "none" : file_->usesPart);
    label(*content, "music.save.note",
          "Saves code and settings. Choose the recording and part in each song.");
    auto& note =
        label(*content, "music.save.status", "Project undo does not reverse a library save.");
    auto& buttons = row(dialog->actions(), "music.save.buttons", 30);
    auto close = [this] { panel_.root().closePopup(); };
    auto submit = [this, &name, &about, &note, &period, &material, &part] {
        int seed = 0;
        double length = 0;
        if (!parse(draft_.seed, seed) || seed < 0)
            return note.setText("Set a seed from 0 to 2147483647 in the editor.");
        if (!parse(period.text(), length) || length <= 0 || length > 4096)
            return note.setText("Choose an example length above zero, up to 4096 beats.");
        auto args = Value::object({{"name", name.text()},
                                   {"about", about.text()},
                                   {"length", length},
                                   {"seed", seed},
                                   {"material", material.on()},
                                   {"uses_part", part.on()},
                                   {"source", draft_.source},
                                   {"controls", Value::object()}});
        for (const auto& [key, value] : draft_.values) args["controls"][key] = value;
        if (!file_->hash.empty() && name.text() == file_->name) args["expect_hash"] = file_->hash;
        auto saved = commands_.tryRun("music.library.save", std::move(args), kOrigin);
        if (!saved) {
            const auto& error = saved.error();
            if (error.code == "music.library.changed")
                return note.setText("The file has changed. Save under a new name or reopen it.");
            if (error.code == "music.library.exists")
                return note.setText(
                    "That name is taken. Use a new name or open the existing file.");
            if (error.code == "music.library.name")
                return note.setText(
                    "Use a short filename without slashes, colons or a trailing dot.");
            return note.setText(error.message);
        }
        *file_ = LibraryFile{name.text(),    str(*saved, "hash"), about.text(),
                             number(length), material.on(),       part.on()};
        panel_.root().closePopup();
        if (saved->find("warning")) return status(str(*saved, "warning"));
        status("Saved “" + file_->name + "” to the music library.");
    };
    buttons.emplace<ui::Node>().layout.width = SizeRule::fraction();
    button(buttons, "music.save.cancel", "Cancel", close, 94);
    auto& save = button(buttons, "music.save.confirm", "Save", submit, 105);
    save.icon = ui::Icon::Save;
    save.primary = true;
    name.onChange = [this, &save, &note](const std::string& text) {
        save.setText(!file_->hash.empty() && text == file_->name ? "Replace" : "Save");
        enable(save, !text.empty());
        note.setText("Project undo does not reverse a library save.");
    };
    name.onChange(name.text());
    period.onSubmit = name.onSubmit = about.onSubmit = [submit](const auto&) { submit(); };
    period.onCancel = name.onCancel = about.onCancel = close;
    panel_.root().openPopup(std::move(dialog), {}, ui::Placement::Center);
    panel_.root().focus(&name);
    name.selectAll();
}
}  // namespace supple::gui
