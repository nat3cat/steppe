// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "shell/templates.h"

#include <algorithm>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

#include "shell/app_actions.h"
#include "shell/file_actions.h"
#include "supple/json/get.h"
#include "supple/ui/dialog.h"
#include "supple/ui/forms.h"
#include "supple/ui/list.h"
#include "supple/ui/popup.h"
#include "supple/ui/text_field.h"

namespace supple::gui {
namespace {

struct Words {
    const char *ids, *command, *saveTitle, *listTitle, *none;
    ui::Icon icon;
};
const Words& wordsFor(Templates::Kind kind) {
    static const Words project{"file.template",
                               "project.template",
                               "Save project template",
                               "Load project template",
                               "No templates yet: File > Save template… saves one.",
                               ui::Icon::Folder};
    static const Words track{
        "track.template",
        "track.template",
        "",
        "Add track from template",
        "No track templates yet: Track > Save as template… saves the selected track.",
        ui::Icon::Track};
    return kind == Templates::Kind::Track ? track : project;
}

class TemplateList : public ui::PopupRows {
  public:
    TemplateList(std::string id, std::vector<std::string> names,
                 std::function<void(const std::string&)> load,
                 std::function<bool(const std::string&)> remove)
        : PopupRows(std::move(id)), names_(std::move(names)), remove_(std::move(remove)) {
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
        onActivate = [this, load = std::move(load)](std::size_t i) {
            root()->closePopup();
            load(names_[i]);
        };
        onContext = [this](std::size_t i, ui::Point at) {
            ui::openMenu(*this, "file.template.context",
                         {{.label = "Delete \"" + names_[i] + "\"",
                           .run = [this, i] { erase(i); },
                           .icon = ui::Icon::Trash}},
                         {at.x, at.y, 0, 0});
        };
    }

  private:
    void erase(std::size_t i) {
        if (!remove_(names_[i])) return;
        names_.erase(names_.begin() + static_cast<std::ptrdiff_t>(i));
        select(std::nullopt);
        setCount(names_.size());
        if (names_.empty()) return root()->closePopup();
        root()->relayout();
        root()->damageAll();
    }

    std::vector<std::string> names_;
    std::function<bool(const std::string&)> remove_;
};

}  // namespace

Templates::Templates(ui::Root& root, AppActions& actions, FileActions& files)
    : root_(root), commands_(actions.commands()), selection_(actions.selection()), files_(files) {
    actions.addUi("ui.file.template.save", "File: save template…",
                  [this] { openSave(Kind::Project); });
    actions.addUi("ui.file.template.load", "File: load template…",
                  [this] { openList(Kind::Project); });
    actions.addUi("ui.track.template.save", "Track: save as template…",
                  [this] { openSave(Kind::Track); });
    actions.addUi("ui.track.template.load", "Track: add from template…",
                  [this] { openList(Kind::Track); });
}

std::optional<model::Id> Templates::source() const {
    const model::Session& s = commands_.app().head();
    for (const model::Id& id : selection_.tracks())
        if (const model::Track* t = s.tracks.find(id); t && t->type != model::StripType::Master)
            return id;
    commands_.notices().error("Save track template: select a channel or buss first");
    return std::nullopt;
}

void Templates::openSave(Kind kind) {
    if (root_.popupOpen()) root_.closePopups();
    replace_.clear();
    const std::string ids = wordsFor(kind).ids;
    std::string title = wordsFor(kind).saveTitle;
    if (kind == Kind::Track) {
        const auto track = source();
        if (!track) return;
        title =
            "Save " + model::trackLabel(commands_.app().head(), *track) + " as a track template";
    }
    auto form = std::make_unique<ui::Dialog>(ids + ".save", ui::Icon::Save, title, 520);
    auto& row = ui::addRow(form->body(), ids + ".row", 28);
    auto& name = row.emplace<ui::TextField>(ids + ".name", "", "Template name");
    name.layout.width = ui::SizeRule::fraction();
    name.onSubmit = [this, kind](const std::string& text) { save(kind, text); };
    name.onCancel = [this] { root_.closePopup(); };
    row.emplace<ui::Button>(ids + ".commit", "Save",
                            [this, kind, &name] { save(kind, name.text()); })
        .primary = true;
    row.emplace<ui::Button>(ids + ".cancel", "Cancel", [this] { root_.closePopup(); });
    form->body()
        .emplace<ui::Label>(ids + ".status", "", ui::Font::Ui, "small", "ink-quiet")
        .layout.height = ui::SizeRule::fixed(18);
    root_.openPopup(std::move(form), {}, ui::Placement::Center);
    root_.focus(&name);
}

void Templates::save(Kind kind, const std::string& name) {
    const Words& words = wordsFor(kind);
    const std::string ids = words.ids;
    auto args =
        json::Value::object({{"name", name}, {"replace", !name.empty() && name == replace_}});
    if (kind == Kind::Track) {
        const auto track = source();
        if (!track) return;
        args["track"] = track->str();
    }
    const auto saved = commands_.tryRun(std::string(words.command) + ".save", std::move(args));
    if (saved) {
        replace_.clear();
        if (root_.find(ids + ".save")) root_.closePopup();
        if (kind == Kind::Project) files_.showSaveWarnings("Save template", *saved);
        return;
    }
    auto* status = dynamic_cast<ui::Label*>(root_.find(ids + ".status"));
    if (!status) return commands_.notices().error(saved.error(), "Save template");
    const bool exists = saved.error().code == "template.exists";
    if (exists) replace_ = name;
    status->setText(exists ? "\"" + name + "\" exists. Save again to replace it."
                           : saved.error().message);
    root_.damageAll();
}

void Templates::openList(Kind kind) {
    if (root_.popupOpen()) root_.closePopups();
    const Words& words = wordsFor(kind);
    const std::string ids = words.ids, command = words.command;
    const auto listed = commands_.run(command + ".list", json::Value::object(), "Templates");
    if (!listed) return;
    std::vector<std::string> names;
    for (const json::Value& t : json::items(*listed, "templates"))
        names.push_back(json::text(t, "name"));
    auto form = std::make_unique<ui::Dialog>(ids + "s", words.icon, words.listTitle, 468);
    auto& body = form->body();
    if (names.empty()) {
        body.emplace<ui::TextBlock>(ids + "s.none", words.none, ui::Font::Ui, "small", "ink-quiet");
    } else {
        body.emplace<TemplateList>(
            ids + ".list", std::move(names),
            [this, kind](const std::string& name) {
                if (kind == Kind::Track) return addTrack(name);
                files_.confirmDiscard("Start a new project from \"" + name + "\"?",
                                      [this, name] { loadProject(name); });
            },
            [this, command](const std::string& name) {
                return commands_
                    .run(command + ".delete", json::Value::object({{"name", name}}),
                         "Delete template")
                    .has_value();
            });
        body.emplace<ui::Label>(ids + "s.hint", "Right-click a template to delete it.",
                                ui::Font::Ui, "caption", "ink-quiet");
    }
    auto& footer = form->actions();
    footer.emplace<ui::Node>(ids + ".space");
    footer.emplace<ui::Button>(ids + ".close", "Close", [this] { root_.closePopup(); });
    root_.openPopup(std::move(form), {}, ui::Placement::Center);
}

// The strip goes last under the master, selected.
void Templates::addTrack(const std::string& name) {
    const auto added = commands_.run("track.template.load", json::Value::object({{"name", name}}),
                                     "Add from template");
    if (!added) return;
    if (const auto track = model::Id::parse(json::text(*added, "track")))
        selection_.selectTracks({*track});
}

void Templates::loadProject(const std::string& name) {
    // The plug-ins a template names are checked where the template is; one
    // that cannot be found is for the load itself to report.
    auto check = json::Value::object();
    if (const auto listed = commands_.tryRun("project.template.list"))
        for (const auto& t : json::items(*listed, "templates"))
            if (json::text(t, "name") == name && t.find("path"))
                check = json::Value::object({{"path", json::text(t, "path")}, {"template", true}});
    files_.checkPlugins("Start a new project from \"" + name + "\"?", std::move(check),
                        [this, name](const json::Value&) {
                            const auto loaded = commands_.run("project.template.load",
                                                              json::Value::object({{"name", name}}),
                                                              "Load template");
                            if (!loaded) return false;
                            files_.replaced(true);
                            files_.showOpened(*loaded);
                            return true;
                        });
}

}  // namespace supple::gui
