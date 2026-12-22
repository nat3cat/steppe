// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The menus the draft page opens.
#include "music/music_editor.h"

#include <algorithm>
#include <utility>
#include "music/music_keyboard.h"
#include "music/music_phrase.h"
#include "music/music_report.h"
#include "music/music_widgets.h"
#include "supple/ui/controls.h"
#include "supple/ui/popup.h"
#include "supple/ui/text_area.h"
#include "supple/ui/widgets.h"

namespace supple::gui {
using namespace music_ui;
void MusicEditor::popup(ui::Node& anchor, std::vector<ui::MenuItem> items) {
    panel_.root().openPopup(
        ui::makeMenu("music.menu", std::move(items), [this] { panel_.root().closePopup(); }),
        anchor.bounds(), ui::Placement::Below);
}

void MusicEditor::destination() {
    if (draft_.pinned() || !valid()) return;
    if (draft_.env) return laneMenu();
    std::vector<ui::MenuItem> items;
    auto choose = [this](std::optional<model::Id> id) {
        if (draft_.item || !valid() || publishing()) return;
        draft_.track = id;
        rackNotes_.reset();
        refresh();
    };
    items.push_back(menuEntry("New track", [choose] { choose({}); }));
    items.back().checked = !draft_.track && !rackNotes_;
    const auto& s = app_.head();
    for (const auto& t : s.tracks) {
        if (t.value->type != model::StripType::Channel) continue;
        items.push_back(menuEntry(
            t.value->name.empty() ? t.id.str() : t.value->name, [choose, id = t.id] { choose(id); },
            !t.value->freeze));
        items.back().checked = !rackNotes_ && draft_.track == t.id;
    }
    // Each rack's Notes module: on the channel it already plays, or on a
    // new track routed into it. The rack itself never changes.
    bool rule = false;
    for (const auto& m : s.modules) {
        if (m.value->type != model::kNotesModule) continue;
        if (!std::exchange(rule, true)) {
            ui::MenuItem separator;
            separator.separator = true;
            items.push_back(std::move(separator));
        }
        auto pick = [this, id = m.id](bool newTrack) {
            if (draft_.item || draft_.env || !valid() || publishing()) return;
            const auto* module = app_.head().modules.find(id);
            if (!module || module->type != model::kNotesModule)
                return status("That rack's Notes module was removed. Choose another destination.");
            draft_.track.reset();
            rackNotes_ = RackNotes{id, newTrack};
            refresh();
        };
        const auto name = music_draft::notesName(s, m.id) + " rack";
        const bool chosen = rackNotes_ && rackNotes_->module == m.id;
        if (const auto channel = music_draft::notesChannel(s, *m.value)) {
            items.push_back(menuEntry(
                name + ", on " + model::trackLabel(s, *channel), [pick] { pick(false); },
                !s.tracks.find(*channel)->freeze));
            items.back().checked = chosen && !rackNotes_->newTrack;
        }
        items.push_back(menuEntry(name + ", on a new track", [pick] { pick(true); }));
        items.back().checked = chosen && rackNotes_->newTrack;
    }
    popup(*w_.target, std::move(items));
}

void MusicEditor::examples() {
    if (auto read = readExamples(); !read) return status(read.error().message);
    std::vector<ui::MenuItem> items;
    for (const auto& e : draft_.env ? gestures_ : examples_) {
        auto option =
            menuEntry(e.name, [this, &e] { replace([this, &e] { setSource(e.source, e.name); }); });
        option.shortcut = e.about;
        items.push_back(std::move(option));
    }
    items.push_back(
        menuEntry("Blank score", [this] { replace([this] { setSource({}, "Untitled"); }); }));
    popup(*w_.examples, std::move(items));
}

void MusicEditor::menu() {
    std::vector<ui::MenuItem> items;
    items.push_back(menuEntry("Start a new item", [this] {
        replace([this] {
            const auto [position, length] = range ? range() : std::pair{0., 4.};
            draft_.dirty = false;
            if (auto st = create(selectedTrack(), position, length); !st)
                status(st.error().message);
        });
    }));
    if (draft_.env) {
        laneActions(items);
        items.push_back(menuEntry("Discard and close", [this] { replace([this] { fresh(); }); }));
        return popup(*w_.menu, std::move(items));
    }
    items.push_back(menuEntry("Keep code on a new track", [this] {
        Draft copy = draft_;
        music_draft::moveToProject(copy, app_.projectGeneration(), app_.versions().branch());
        copy.track.reset();
        if (conflict_ && range) copy.position = std::max(0., range().first);
        copy.dirty = true;
        copy.modified = false;
        load(std::move(copy), true);
    }));
    if (draft_.instrument) {
        const auto fx = draft_.instrument->fx;
        items.push_back(menuEntry(
            "Reload track instrument",
            [this, fx] {
                if (auto opened = readInstrument(fx); !opened) status(opened.error().message);
            },
            app_.projectGeneration() == draft_.project &&
                app_.versions().branch() == draft_.branch && app_.head().fx.contains(fx)));
        items.push_back(menuEntry("Discard and close", [this] { replace([this] { fresh(); }); }));
        return popup(*w_.menu, std::move(items));
    }
    items.push_back(menuEntry(
        "Reload active take",
        [this] {
            replace([this] {
                if (!draft_.item || draft_.project != app_.projectGeneration())
                    return status("The original project has closed.");
                auto d = read(draft_.item->str());
                if (d)
                    load(std::move(*d));
                else
                    status(d.error().message);
            });
        },
        draft_.item && draft_.project == app_.projectGeneration()));
    if (conflict_ && draft_.item && draft_.project == app_.projectGeneration()) {
        items.push_back(menuEntry("Use this code on the active take", [this] {
            if (!draft_.item || draft_.project != app_.projectGeneration()) return;
            auto next = read(draft_.item->str());
            if (!next) return status(next.error().message);
            music_draft::adoptCode(draft_, *next, draft_.branch == app_.versions().branch(),
                                   app_.head());
            load(std::move(*next), true);
        }));
    }
    items.push_back(menuEntry("Discard and close", [this] { replace([this] { fresh(); }); }));
    popup(*w_.menu, std::move(items));
}

void MusicEditor::voices() {
    std::vector<ui::MenuItem> items;
    for (const auto& name : check_.instruments) {
        auto option = menuEntry(name, [this, text = name] {
            if (voice_ != text) word_.clear();
            voice_ = text;
            if (draft_.instrument) draft_.instrument->preferred = text;
            clearWordEdit();
            strike_ = {Action::Preview, 0, w_.keys->selected(), w_.keys->touch()};
            w_.phrase->setSelectedEvent(0);
            refresh();
            if (inspecting()) inspect(strike_);
        });
        option.checked = name == voice_;
        items.push_back(std::move(option));
    }
    popup(*w_.voice, std::move(items));
}

void MusicEditor::pressureMenu() {
    std::vector<ui::MenuItem> items;
    for (int level : {0, 16, 32, 48, 64, 80, 96, 112, 127}) {
        auto option = menuEntry(std::to_string(level), [this, level] { pressKey(level); });
        option.checked = pressure_ == level;
        items.push_back(std::move(option));
    }
    popup(*w_.pressure, std::move(items));
}

void MusicEditor::holdMenu() {
    std::vector<ui::MenuItem> items;
    for (const double seconds : {.05, .1, .35, 1., 2., 5., 8.}) {
        auto option = menuEntry(number(seconds) + " s", [this, seconds] {
            follow();
            if (!w_.hold || !w_.hold->visible || !w_.hold->enabled || conflict_ || publishing())
                return;
            holdSeconds_ = seconds;
            w_.hold->setText("Hold " + number(seconds) + " s");
            // A written attack may still have a word comparison open. Leave its
            // selection, preview and trace alone until the next keyboard strike.
            if (!strike_.event) w_.keys->onPlay(w_.keys->selected(), w_.keys->touch());
        });
        option.checked = seconds == holdSeconds_;
        items.push_back(std::move(option));
    }
    popup(*w_.hold, std::move(items));
}

void MusicEditor::live() {
    popup(*w_.live,
          {menuEntry("New instrument track", [this] { request({Action::Keyboard}); }),
           menuEntry(
               "New track with piano-roll notes", [this] { request({Action::Phrase}); },
               check_.events > 0),
           menuEntry(
               "Add to rack…", [this] { rackMenu(); }, !app_.head().racks.empty()),
           menuEntry("Save instrument to library", [this] { request({Action::Library}); }),
           menuEntry("Save instrument file…", [this] { saveVoiceFile(); }, !!chooseInstrument)});
}

void MusicEditor::rackMenu() {
    if (!w_.live) return;
    const auto& s = app_.head();
    std::vector<ui::MenuItem> items;
    for (const auto& entryOf : s.racks) {
        const auto id = entryOf.id;
        items.push_back(menuEntry(model::rackLabel(s, id), [this, id] {
            Request install{Action::Rack};
            install.rack = id;
            request(std::move(install));
        }));
    }
    if (items.empty()) return status("Add a rack first: Racks, then + on a channel.");
    popup(*w_.live, std::move(items));
}

void MusicEditor::costs() {
    std::vector<ui::MenuItem> entries;
    const auto whole = static_cast<double>(std::max<std::int64_t>(check_.nodeSamples, 1));
    for (const auto& voice : check_.voiceCosts) {
        const int line = voice.line;
        const auto& name = voice.instrument;
        auto item = menuEntry((name.empty() ? "Voice" : name) + "    Line " + std::to_string(line),
                              [this, line] { jump(line); });
        item.shortcut = std::to_string(voice.events) + " events    " +
                        number(100 * static_cast<double>(voice.nodeSamples) / whole, 3) + "%";
        entries.push_back(std::move(item));
    }
    popup(*w_.cost, std::move(entries));
}

void MusicEditor::showReport() {
    const auto* report = check_.report ? &*check_.report : nullptr;
    if (!checked_ || !report) return;
    auto content = std::make_unique<ui::Node>("music.report.window");
    content->layout.dir = Dir::Column;
    content->layout.width = SizeRule::fixed(762);
    content->layout.height = SizeRule::fixed(456);
    auto& heading = content->emplace<ui::PanelBar>("music.report.header", 46);
    auto& title =
        heading.emplace<ui::Heading>("music.report.title", ui::Icon::File, "Score report");
    title.layout.width = SizeRule::fraction();
    auto& body = content->emplace<ui::Node>("music.report.body");
    body.layout.dir = Dir::Column;
    body.layout.padding = ui::Insets::all(12);
    auto& text = body.emplace<ui::TextArea>("music.report.text", musicReport(*report));
    text.lineNumbers = false;
    text.readOnly = true;
    auto close = [this] { panel_.root().closePopup(); };
    text.onCancel = close;
    auto& raw = heading.emplace<ui::Toggle>(
        "music.report.raw", "JSON", "playing", [&text, report = *report](bool on) {
            text.setText(on ? json::writeCanonical(report, 86) : musicReport(report));
            text.setCaret(0);
        });
    raw.layout.width = SizeRule::fixed(72);
    button(heading, "music.report.close", "Close", close).symbol(ui::Icon::Close);
    panel_.root().openPopup(std::move(content), w_.code->bounds(), ui::Placement::Center);
    panel_.root().focus(&text);
}
}  // namespace supple::gui
