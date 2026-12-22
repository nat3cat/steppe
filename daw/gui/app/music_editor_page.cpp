// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The Music window's draft page: its widgets, and what they show.
#include "music_editor.h"

#include <SDL3/SDL_keycode.h>
#include <supple/lua/decimal.h>
#include <supple/ui/shortcut.h>
#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>
#include "music_inside.h"
#include "music_keyboard.h"
#include "music_list_widgets.h"
#include "music_phrase.h"
#include "music_scores.h"
#include "music_transfer.h"
#include "music_widgets.h"
#include "supple/ui/controls.h"
#include "supple/ui/scroll_view.h"
#include "supple/ui/text_area.h"
#include "supple/ui/text_field.h"
#include "supple/ui/widgets.h"
#include "supple/views/lanes.h"

namespace supple::gui {
using namespace music_ui;
namespace {
class ScoreHeader final : public ui::PanelBar {
  public:
    ScoreHeader() : PanelBar("music.header", 46) {
        layout.gap = 6;
        layout.padding = ui::Insets::xy(14, 6);
    }
    void arrange(const ui::Canvas& c, const ui::Rect& r) override {
        for (auto* cmd : tools) {
            cmd->iconOnly = r.w < 935;
            cmd->layout.width = SizeRule::content();
        }
        ui::PanelBar::arrange(c, r);
    }
    std::vector<ui::Button*> tools;
};

class ScoreBody final : public ui::Node {
  public:
    ScoreBody() : Node("music.body") { layout.dir = Dir::Row; }
    ui::Node* settings = nullptr;
    void arrange(const ui::Canvas& c, const ui::Rect& r) override {
        const float width = std::clamp(r.w - 556, 270.f, 310.f);
        settings->layout.width = SizeRule::fixed(width);
        Node::arrange(c, r);
    }
    void paint(ui::Canvas& c) override { c.fillRect(bounds(), c.theme().color("ground")); }
};

// Leave one complete knob row at the minimum window size, even with
// both a piano-roll edit and a changed controller lane.
class ScoreSettings final : public ui::Node {
  public:
    ScoreSettings() : Node("music.settings") { layout.dir = Dir::Column; }
    void arrange(const ui::Canvas& c, const ui::Rect& r) override {
        // The inspector shares space with the two-octave keyboard, live
        // controls, gestures and note words. Leave at least one control visible.
        const bool small = r.h < 460;
        layout.padding = ui::Insets::xy(small ? 11 : 14, small ? 5 : 12);
        float rows = 0;
        int gaps = -1;
        for (const auto& child : children())
            if (child->visible) {
                ++gaps;
                if (child->layout.height.kind == SizeRule::Kind::Fixed)
                    rows += child->layout.height.value;
            }
        const float free = r.h - rows - (small ? 10 : 24) - 55;
        layout.gap =
            std::clamp(free / static_cast<float>(std::max(1, gaps)), 1.f, small ? 5.f : 9.f);
        Node::arrange(c, r);
    }
    void paint(ui::Canvas& c) override {
        const auto b = bounds();
        c.fillRect(b, c.theme().color("panel"));
        c.fillRect({b.x, b.y, 1, b.h}, c.theme().color("rule"));
    }
};

// Use the same scale as the piano roll. One arrow step is one
// MIDI pressure unit, with a menu for quick comparisons.
class KeyPressure final : public ui::Button {
  public:
    using Button::Button;
    std::function<void(int)> step;
    bool onKey(const ui::KeyEvent& e) override {
        if (!e.mods && (e.key == SDLK_LEFT || e.key == SDLK_RIGHT)) {
            if (step) step(e.key == SDLK_LEFT ? -1 : 1);
            return true;
        }
        return Button::onKey(e);
    }
};

// Resetting a tuned control releases its setting even if the program
// now declares exactly the value the musician picked.
class ScoreSlider final : public ui::Slider {
  public:
    using Slider::Slider;
    std::function<void()> menu;
    bool retained = false;
    bool onKey(const ui::KeyEvent& e) override {
        if (menu && !e.repeat &&
            (e.key == SDLK_APPLICATION || (e.key == SDLK_F10 && e.mods == ui::kShift))) {
            auto context = menu;
            context();
            return true;
        }
        return Slider::onKey(e);
    }
    bool onPointer(const ui::PointerEvent& e) override {
        if (menu && e.type == ui::PointerEvent::Type::Down && e.button == 3) {
            auto context = menu;
            context();
            return true;
        }
        if (retained && e.type == ui::PointerEvent::Type::Down && e.button == 1 && e.clicks >= 2 &&
            value() == defaultValue()) {
            auto reset = onChange;
            if (reset) reset(defaultValue(), ui::Gesture::Set);
            return true;
        }
        return Slider::onPointer(e);
    }
};
}  // namespace

Status MusicEditor::show() {
    if (panel_.isOpen()) {
        panel_.raise();
        if (scores_->writing() || transfer_->writing()) return {};
        if (transfer_->visible()) transfer_->showEditor();
        if (scores_->visible()) scores_->showEditor();
        follow();
        return {};
    }
    SUPPLE_TRY(panel_.ensure());
    auto page = std::make_unique<ui::Node>("music");
    page->layout.dir = Dir::Column;
    auto& top = page->emplace<ScoreHeader>();
    w_.title = &top.emplace<ui::Heading>("music.title", ui::Icon::Code, "");
    w_.title->layout.width = SizeRule::fraction();
    w_.examples = &button(top, "music.examples", "Examples…", [this] { examples(); }, 96);
    w_.library = &button(top, "music.library", "Library…", [this] { library(); }, 84);
    w_.library->hint.name = "Open an instrument file, save a score or borrow its functions";
    w_.menu = &button(top, "music.draft", "Draft…", [this] { menu(); }, 78);
    w_.examples->icon = ui::Icon::Notes;
    w_.library->icon = ui::Icon::Folder;
    w_.menu->icon = ui::Icon::More;
    top.tools = {w_.examples, w_.library, w_.menu};
    for (auto* command : top.tools) {
        command->quiet = true;
        if (command->hint.name.empty()) command->hint.name = command->valueText();
    }
    top.emplace<ui::Node>("music.header.divider").layout.width = SizeRule::fixed(6);
    w_.mix = &top.emplace<ui::Toggle>("music.mix", "In mix", "playing", [this](bool on) {
        if (draft_.env) return;
        mix_ = on;
        if (auditioning(true))
            request({Action::Preview});
        else
            status({});
    });
    w_.mix->layout.width = SizeRule::fixed(68);
    w_.mix->layout.height = SizeRule::fixed(28);
    w_.mix->textSize = "small";
    w_.mix->offInk = "ink";
    w_.mix->hint.name =
        "Listen in the arrangement with effects, sends and the channel's instrument";
    w_.loop = &top.emplace<ui::Toggle>("music.loop", "Loop", "playing", [this](bool on) {
        loop_ = on;
        if (auditioning(true)) request({Action::Preview});
    });
    w_.loop->icon = ui::Icon::Loop;
    w_.loop->layout.width = SizeRule::fixed(34);
    w_.loop->setOn(loop_);
    w_.loop->layout.height = SizeRule::fixed(28);
    w_.loop->textSize = "small";
    w_.loop->offInk = "ink";
    w_.loop->hint.name = "Repeat the full preview until Stop";
    w_.preview = &button(
        top, "music.preview", "Preview",
        [this] {
            if (auditioning())
                stop();
            else
                request({Action::Preview});
        },
        120);
    w_.addPhrase = &button(top, "music.add-phrase", "Add phrase", [this] { addTestPhrase(); }, 122);
    w_.addPhrase->icon = ui::Icon::Plus;
    w_.addPhrase->primary = true;
    w_.addPhrase->hint.name = "Write a short test phrase in the code using the selected key.";
    w_.write =
        &button(top, "music.write", "Create item", [this] { request({Action::Write}); }, 122);
    w_.write->primary = true;
    w_.write->layout.width = SizeRule::fixed(138);

    auto& body = page->emplace<ScoreBody>();
    auto& left = body.emplace<ui::Node>("music.source");
    left.layout.dir = Dir::Column;
    left.layout.gap = 5;
    left.layout.padding = ui::Insets::all(9);
    w_.code = &left.emplace<ui::TextArea>("music.code", draft_.source);
    w_.code->lua = true;
    w_.code->onAdjust = [this](std::string_view source,
                               std::size_t byte) -> std::optional<ui::TextArea::Adjustment> {
        if (source.size() > ui::TextArea::kLuaMaxBytes) return {};
        auto number = lua::source::decimalAt(source, byte);
        if (!number) return {};
        // An ordinary edit drops the previous selection. A tuning gesture
        // can replay the inspected strike once the revised score checks.
        tuning_ = ((mix_ && !draft_.instrument) || loop_ || draft_.env) ? Request{Action::Preview}
                                                                        : strike_;
        tuning_.noteWord.reset();  // number edits replay the written score
        if (tuning_.event && !tuning_.eventLine) tuning_.eventLine = eventLine(tuning_.event);
        return ui::TextArea::Adjustment{
            number->begin(), number->end(),
            [n = std::move(*number), origin = 0.f, previous = 0.f, fine = false, base = 0,
             current = 0](float dx, unsigned mods) mutable {
                const bool shift = (mods & ui::kShift) != 0;
                if (shift != fine) {
                    // Keep the current value when changing gears. Only
                    // movement since the last event uses the new scale.
                    base = current;
                    origin = previous;
                    fine = shift;
                }
                if (std::isfinite(dx)) previous = dx;
                const auto steps =
                    static_cast<int>(std::clamp((previous - origin) / 6.f, -10000.f, 10000.f));
                current = std::clamp(base + steps * (fine ? 1 : 10), -100000, 100000);
                return current % 10 ? n.shifted(current, true) : n.shifted(current / 10);
            }};
    };
    w_.code->onAdjusted = [this] {
        // The undo point is recorded with the original spelling before
        // onChange. Retain this target even through an invalid intermediate value.
        history_.tune(tuning_);
        replayTune(tuning_);
    };
    w_.code->onUndoPoint = [this] { remember(); };
    w_.code->onChange = [this](const std::string& code) {
        draft_.source = code;
        changed();
    };
    w_.code->onSubmit = [this](const auto&) { request({Action::Preview}); };
    w_.code->onCancel = [this] {
        if (auditioning())
            stop();
        else
            panel_.close();
    };

    inspector_.build(left);
    auto& stats = row(left, "music.stats", 26, 5);
    w_.summary = &label(stats, "music.summary", "", true);
    w_.summary->layout.width = SizeRule::fraction();
    noteWordWidgets(stats);
    inspector_.buildButton(stats);
    w_.report = &button(stats, "music.report", "Report…", [this] { showReport(); }, 82);
    w_.report->quiet = true;
    w_.report->hint.name = "Inspect the values the score sent to report().";
    w_.cost = &button(stats, "music.cost", "", [this] { costs(); }, 172);
    w_.cost->quiet = true;
    w_.phrase = &left.emplace<MusicPhrase>();

    w_.readings = &left.emplace<ui::TextArea>("music.readings");
    w_.readings->lineNumbers = false;
    w_.readings->readOnly = true;
    w_.readings->layout.height = SizeRule::fixed(122);
    w_.readings->onCancel = [this] { panel_.root().focus(w_.code); };
    w_.readings->visible = false;

    auto& right = body.emplace<ScoreSettings>();
    body.settings = &right;
    auto& target = row(right, "music.target.row", 26);
    w_.info = &label(target, "music.place", "");
    w_.info->layout.width = SizeRule::fraction();
    w_.target = &target.emplace<ui::ChoiceButton>("music.target", "", [this] { destination(); });
    w_.target->layout.width = SizeRule::fixed(158);
    auto& length = row(right, "music.length.row", 26);
    label(length, "music.length.label", "Length in beats", true).layout.width =
        SizeRule::fraction();
    w_.length = &length.emplace<ui::TextField>("music.length", draft_.length);
    w_.length->layout.width = SizeRule::fixed(100);
    w_.length->onChange = [this](const std::string& value) {
        remember();
        draft_.length = value;
        cover_ = false;
        changed();
    };
    auto& seed = row(right, "music.seed.row", 26);
    label(seed, "music.seed.label", "Seed", true).layout.width = SizeRule::fraction();
    w_.seed = &seed.emplace<ui::TextField>("music.seed", draft_.seed);
    w_.seed->layout.width = SizeRule::fixed(100);
    w_.seed->onChange = [this](const std::string& value) {
        remember();
        draft_.seed = value;
        changed();
    };
    w_.length->onSubmit = w_.seed->onSubmit = [this](const auto&) { hearChange(); };
    auto& roll = button(
        seed, "music.vary", "Vary",
        [this] {
            int n = 0;
            if (!parse(draft_.seed, n) || n < 0 || n == std::numeric_limits<int>::max()) n = 0;
            remember();
            draft_.seed = std::to_string(n + 1);
            w_.seed->setText(draft_.seed);
            changed();
            if (checkedSource_ != draft_.source || check_.kind != "analysis") hearChange();
        },
        56);
    roll.hint.name = "Try the next seed and listen";
    auto& input = row(right, "music.material.row", 26);
    label(input, "music.material.label", "Material", true).layout.width = SizeRule::fraction();
    w_.material = &input.emplace<ui::ChoiceButton>("music.material", "",
                                                   [this] { material(Material::Recording); });
    w_.material->layout.width = SizeRule::fixed(158);
    auto& part = row(right, "music.part.row", 26);
    label(part, "music.part.label", "MIDI part", true).layout.width = SizeRule::fraction();
    w_.part =
        &part.emplace<ui::ChoiceButton>("music.part", "", [this] { material(Material::Part); });
    w_.part->layout.width = SizeRule::fixed(158);
    auto& heading = row(right, "music.controls.header", 26);
    heading.emplace<ui::Section>("music.controls.label", "Controls", ui::Icon::Mixer);
    auto& scores = button(heading, "music.scores", "Scores…", [this] { scores_->browse(); }, 84);
    scores.quiet = true;
    scores.icon = ui::Icon::Notes;
    scores.hint.action = "ui.music.scores";
    scores.hint.name =
        "Find a written score in this song or update scores that use the same MIDI part";
    w_.controls = &right.emplace<ui::ScrollView>("music.controls");
    w_.controls->content().layout.gap = 5;
    w_.keep = &right.emplace<ui::Toggle>("music.keep-edits", "Keep piano-roll edits",
                                         "track-orange", [this](bool on) {
                                             draft_.keepEdits = on;
                                             alert_.clear();
                                             schedule(Clock::now());
                                             if (app_.engine()) request({Action::Preview});
                                         });
    w_.keep->layout.height = SizeRule::fixed(30);
    w_.keep->layout.width = SizeRule::fraction();
    w_.keep->offInk = "ink";
    w_.keep->hint.name =
        "Keep the notes and controllers you played. Switch off to hear just the code.";
    w_.editInfo = &label(right, "music.edits.info", "");
    w_.editInfo->layout.height = SizeRule::fixed(22);
    midiWidgets(right);
    w_.liveLabel =
        &right.emplace<ui::Section>("music.live.label", "Playable instrument", ui::Icon::Piano);
    w_.liveLabel->layout.height = SizeRule::fixed(20);
    w_.voiceRow = &row(right, "music.voice.row", 26, 6);
    w_.voice = &w_.voiceRow->emplace<ui::ChoiceButton>("music.voice", "", [this] { voices(); });
    w_.voice->layout.width = SizeRule::fraction();
    auto& pressure = w_.voiceRow->emplace<KeyPressure>(
        "music.pressure", "Pressure " + std::to_string(pressure_), [this] { pressureMenu(); });
    pressure.layout.width = SizeRule::fixed(111);
    pressure.step = [this](int delta) { pressKey(pressure_ + delta); };
    pressure.hint.name =
        "Steady finger pressure on test keys, 0–127. Left and Right change it by one.";
    w_.pressure = &pressure;
    wordWidgets(right);
    w_.keys = &right.emplace<MusicKeyboard>();
    wireInspector();
    w_.liveRow = &row(right, "music.live.row", 30, 6);
    w_.hold = &button(
        *w_.liveRow, "music.hold", "Hold " + number(holdSeconds_) + " s", [this] { holdMenu(); },
        103);
    w_.hold->hint.name =
        "How long to hold a test key before release. Written notes keep their length.";
    w_.live = &button(*w_.liveRow, "music.live", "Make playable…", [this] { live(); });
    w_.live->layout.width = SizeRule::fraction();
    lanes_.onCover = [this](bool on) {
        cover_ = on;
        status({});
    };
    lanes_.onCopy = [this] { copyDrawing(); };
    lanes_.buildDrawing(right);
    auto& info = page->emplace<ui::PanelBar>("music.footer", 28);
    info.layout.padding = ui::Insets::xy(12, 2);
    w_.status = &label(info, "music.status", "");
    w_.status->layout.width = SizeRule::fraction();
    panel_.root().onShortcut = [this](const ui::KeyEvent& e) { return shortcut(e); };
    auto pages = std::make_unique<ui::Node>("music.pages");
    pages->layout.dir = Dir::Column;
    auto& draft = pages->add(std::move(page));
    scores_->mount(*pages, draft);
    transfer_->mount(*pages, draft);
    panel_.open(std::move(pages), [this] { closed(); });
    if (draft.visible) panel_.root().focus(w_.code);
    follow();
    if (!publishing()) schedule(Clock::now());
    refresh();
    return {};
}

void MusicEditor::enterSheet(ui::Node& sheet, ui::Node& draft, ui::Node& focus) {
    auto& root = panel_.root();
    root.closePopup();
    root.releaseWithin(&draft);
    root.focus(nullptr);
    voiceFiles_.invalidate();
    if (inspecting()) inspector_.inside().leave();
    stop();
    cancelTrace();
    due_.reset();
    music_ui::show(draft, false);
    music_ui::show(sheet, true);
    root.focus(&focus);
}

void MusicEditor::leaveSheet(ui::Node& sheet, ui::Node& draft) {
    auto& root = panel_.root();
    root.releaseWithin(&sheet);
    music_ui::show(sheet, false);
    music_ui::show(draft, true);
    root.focus(w_.code);
    follow();
    resumeCheck();
    refresh();
}

void MusicEditor::closed() {
    transfer_->closed();
    scores_->closed();
    voiceFiles_.invalidate();
    cancelTrace();
    panel_.root().onShortcut = {};
    w_ = {};
    words_.clear();
    lanes_.clear();
    inspector_.clear();
    clearWordEdit();
    knobs_.reset();
    checkedSource_.clear();
    pendingControls_ = dragging_ = checked_ = false;
    due_.reset();
    if (!publishing()) stop();
}

void MusicEditor::refresh() {
    if (!w_.code) return;
    const bool busy = publishing();
    const bool ready = !busy && !conflict_;
    const bool gesture = draft_.env.has_value();
    const bool revising = draft_.instrument.has_value();
    const auto* blocked = gesture && checked_ && check_.blocked ? &*check_.blocked : nullptr;
    const bool varying = blocked && blocked->code == "music.cover";
    const bool writable = !blocked || (varying && cover_);
    const bool mix = mixing();
    const bool playing = auditioning();
    const auto* track =
        draft_.track && !conflict_ ? app_.head().tracks.find(*draft_.track) : nullptr;
    auto title = draft_.name.empty() ? "Music code" : draft_.name;
    w_.title->setText(title);
    w_.title->setMark(revising         ? draft_.dirty ? "FX draft" : "FX"
                      : draft_.dirty   ? "Draft"
                      : draft_.drawing ? "Drawing"
                      : draft_.item    ? "Take"
                                       : "New",
                      "track-orange");
    const auto position = app_.head().timeMap->barBeat(draft_.position);
    w_.info->setText(
        conflict_ ? "Target"
                  : "Bar " + std::to_string(position.bar) + "." + std::to_string(position.beat) +
                        (position.fraction > .0001 ? "+" + number(position.fraction, 2) : ""));
    const auto module = draft_.instrument && !conflict_
                            ? model::moduleOfFx(app_.head(), draft_.instrument->fx)
                            : std::nullopt;
    const auto* notes = gesture ? nullptr : rackNotes();
    const bool rackGone = !gesture && rackNotes_ && !notes && !conflict_;
    const auto target = gesture && !conflict_ ? laneName(*draft_.env)
                        : track ? (track->name.empty() ? draft_.track->str() : track->name)
                        : module
                            ? model::rackLabel(app_.head(), app_.head().modules.find(*module)->rack)
                        : notes ? music_draft::notesName(app_.head(), rackNotes_->module) + " rack"
                        : rackGone ? std::string("Rack removed")
                                   : "New track";
    w_.target->setText(conflict_ ? "Changed" : target + (draft_.pinned() ? "" : "…"));
    w_.target->hint.name = conflict_ ? "Choose Draft to keep the code or reload" : target;
    if (notes && !conflict_) {
        const auto channel =
            rackNotes_->newTrack ? std::nullopt : music_draft::notesChannel(app_.head(), *notes);
        w_.target->hint.name = "Notes for the " + target + ", " +
                               (channel ? "on " + model::trackLabel(app_.head(), *channel)
                                        : std::string("on a new track routed to it"));
    } else if (rackGone) {
        w_.target->hint.name = "The rack's Notes module is gone. Choose where the notes go.";
    }
    enable(*w_.target, ready && !draft_.pinned());
    sourceLabels(ready);
    const bool analysis =
        (checked_ || (!draft_.source.empty() && checkedSource_ == draft_.source)) &&
        check_.kind == "analysis";
    enable(*w_.readings, checked_);
    const auto show = [](ui::Node& node, bool visible) {
        if (node.visible == visible) return;
        node.visible = visible;
        node.relayout();
    };
    // Leave the full height to the code or signal path when a player has
    // no phrase. Follow the displayed score through an in-flight knob edit.
    show(*w_.phrase, !analysis && !w_.phrase->keysOnly());
    show(*w_.readings, analysis);
    const bool inside = inspecting();
    const bool audio = !gesture && !analysis && check_.kind == "audio";
    inspector_.showButton(inside || (audio && (checked_ || draft_.source == checkedSource_)),
                          inside || (ready && checked_), instrumentOnly());
    show(*w_.report, checked_ && check_.report && !analysis);
    const bool comparingNote = audio && noteWords() && draft_.source == checkedSource_;
    show(*w_.summary, !comparingNote);
    words_.setNoteVisible(comparingNote);
    if (comparingNote) noteWordDisplay(ready && checked_);
    show(*w_.cost, !comparingNote && !analysis && !gesture && !instrumentOnly());
    show(*w_.mix, !gesture && !analysis && !revising);
    const bool onlyKeys = instrumentOnly();
    // Opening a file gives one constant key map. A field that commits
    // on blur doesn't invalidate those keys or turn Add into Write.
    const bool offerPhrase = !file_->voiceProgram.empty() && file_->voiceProgram == draft_.source;
    show(*w_.loop, !revising || !offerPhrase);
    show(*w_.write, revising || !offerPhrase);
    w_.addPhrase->layout.width = SizeRule::fixed(revising ? 95 : 122);
    show(*w_.addPhrase, offerPhrase);
    enable(*w_.addPhrase,
           ready && offerPhrase && checkedSource_ == draft_.source && !voice_.empty());
    show(*w_.keys, !gesture && !voice_.empty());
    const bool edited = draft_.modified && !draft_.midiHash.empty();
    const bool midi =
        !gesture && !checkedSource_.empty() && !draft_.source.empty() && check_.kind == "midi";
    const bool showInstrument = !midi && !gesture && (!edited || (checked_ && audio));
    midiDisplay(ready);
    show(*w_.voiceRow, showInstrument);
    show(*w_.voice, showInstrument);
    show(*w_.pressure, showInstrument && w_.keys->visible && readsPressure());
    w_.live->setText(revising ? "Make a copy…" : "Make playable…");
    show(*w_.liveRow, showInstrument);
    show(*w_.live, showInstrument);
    show(*w_.hold, showInstrument && w_.keys->visible);
    const bool hasWords = showInstrument && words();
    words_.setKeyVisible(hasWords);
    show(*w_.liveLabel, gesture || (showInstrument && !hasWords));
    show(*w_.keep, edited);
    enable(*w_.keep, ready && draft_.canKeep);
    w_.keep->setOn(draft_.keepEdits);
    show(*w_.editInfo, edited);
    if (edited) {
        std::string info = !draft_.canKeep     ? "Original notes unavailable"
                           : !draft_.keepEdits ? "Edits stay on the earlier take"
                                               : "Keep the player's notes";
        if (const auto& e = check_.edits; e && checked_ && draft_.keepEdits) {
            const auto removed = e->removed, added = e->added;
            info = removed || added ? std::to_string(removed) + " removed   ·   " +
                                          std::to_string(added) + " added"
                                    : "No note edits";
            if (const auto controls = e->controls)
                info += "    ·    " + std::to_string(controls) + " controls";
        }
        w_.editInfo->setText(info);
    }
    MusicLanes::Drawing drawing;
    drawing.visible = gesture;
    drawing.varying = varying;
    drawing.copy = draft_.drawing || (blocked && blocked->code == "music.overlap");
    drawing.info = gesture && draft_.modified  ? "Points edited by hand"
                   : gesture && draft_.drawing ? "Update replaces these points"
                   : varying                   ? "The original curve will be masked"
                                               : "Original points stay underneath";
    drawing.cover = cover_;
    drawing.ready = ready;
    lanes_.showDrawing(drawing);
    w_.liveLabel->setText(gesture ? "Automation" : "Playable instrument");
    w_.mix->setOn(mix);
    enable(*w_.mix, ready && !analysis && !gesture && !onlyKeys);
    w_.mix->hint.name =
        "Listen in the arrangement with effects, sends and the channel's instrument";
    if (checked_ && !voice_.empty()) {
        std::bitset<128> keys;
        const auto& maps = check_.instrumentKeys;
        const auto map = maps ? maps->find(voice_) : decltype(maps->find(voice_)){};
        if (maps && map != maps->end()) {
            for (const int k : map->second)
                if (k >= 0 && k < 128) keys.set(static_cast<std::size_t>(k));
            const auto n = keys.count();
            w_.liveLabel->setText("Playable instrument    ·    " + std::to_string(n) +
                                  (n == 1 ? " key" : " keys"));
        } else
            keys.set();
        w_.keys->setMap(voice_, keys);
    }
    if (playing_.empty()) w_.keys->setPlaying(-1);
    w_.preview->icon = playing    ? ui::Icon::Stop
                       : onlyKeys ? ui::Icon::Piano
                       : analysis ? ui::Icon::File
                                  : ui::Icon::Play;
    w_.preview->setText(playing    ? "Stop"
                        : onlyKeys ? "Try key"
                        : analysis ? "Report…"
                        : gesture  ? "Preview mix"
                                   : "Preview");
    w_.preview->hint.name =
        ui::shortcutLabel(onlyKeys   ? "Try a note on this instrument (Ctrl+Enter)"
                          : analysis ? "Open the full score report (Ctrl+Enter)"
                                     : "Preview the full score on outputs 1 and 2  (Ctrl+Enter)");
    w_.preview->setTextColor(playing ? "playing" : "");
    // A rack plays notes, so a score that renders audio cannot go there.
    const bool rackAudio = notes && checked_ && check_.kind == "audio";
    w_.write->icon = busy                         ? ui::Icon::Clock
                     : revising || draft_.drawing ? ui::Icon::Check
                                                  : ui::Icon::Plus;
    w_.write->setText(busy             ? "Working…"
                      : revising       ? "Update voice"
                      : draft_.drawing ? "Update points"
                      : gesture        ? "Draw item"
                      : draft_.item    ? "New take"
                      : rackNotes_     ? "Write notes"
                                       : "Create item");
    w_.write->hint.name =
        rackAudio  ? "A rack plays notes. Write notes with note(), or choose a channel for audio."
        : rackGone ? "Choose where the notes go first."
                   : "";
    enable(*w_.write, ready && !analysis && !draft_.source.empty() && writable && !rackGone &&
                          !rackAudio &&
                          (revising ? !voice_.empty() && draft_.source == checkedSource_
                                    : !onlyKeys && (!gesture || checked_)));
    enable(*w_.loop, ready && !analysis && !onlyKeys);
    enable(*w_.preview,
           (ready && !draft_.source.empty() && (!analysis || checked_) && (!blocked || varying)) ||
               playing);
    enable(*w_.examples, !busy);
    enable(*w_.library, !busy);
    enable(*w_.menu, !busy);
    enable(*w_.length, (revising || !draft_.pinned()) && !busy);
    enable(*w_.seed, !busy);
    const bool instrument = checked_ && !voice_.empty();
    const bool chooseVoice = revising && checked_ && !instrument && check_.instruments.size() > 1;
    const auto nodes = check_.instrumentNodes.find(voice_);
    const std::int64_t count =
        instrument && nodes != check_.instrumentNodes.end() ? nodes->second : 0;
    const std::int64_t maxNodes = instrument ? check_.liveNodeLimit : 0;
    w_.voice->setText(instrument    ? voice_ + "   ·   " + std::to_string(count) + " / " +
                                          std::to_string(maxNodes)
                      : chooseVoice ? "Choose instrument…"
                                    : "No named instrument");
    w_.voice->hint.name = "Choose a named voice. The numbers show its nodes and the live limit.";
    w_.voice->setTextColor(count > maxNodes ? "meter-hot" : "");
    enable(*w_.voice, ready && (instrument || chooseVoice));
    // A click can commit a numeric field on blur. Keep the last map
    // interactive until its replacement arrives, and validate before sound.
    enable(*w_.keys, ready && !voice_.empty() && draft_.source == checkedSource_);
    enable(*w_.hold, w_.keys->enabled);
    enable(*w_.pressure, w_.keys->enabled);
    if (hasWords) wordDisplay(w_.keys->enabled);
    if (!w_.keys->enabled || !w_.keys->visible) w_.keys->endGesture();
    enable(*w_.live, ready && instrument && count <= maxNodes);
    enable(*w_.cost, checked_ && !busy && !check_.voiceCosts.empty());
    std::string line = alert_.empty() ? status_ : alert_;
    if (conflict_)
        line =
            revising ? "This instrument has changed. Use Draft to reload it or keep your code on a "
                       "new track."
            : gesture
                ? "The project, branch or drawing changed. Keep your code with Draft or Library."
                : "The project, branch or active take changed. Use Draft to keep a copy or reload.";
    else if (chooseVoice)
        line = "Choose the instrument you want to put on this track.";
    else if (blocked && !writable && alert_.empty() && !playing)
        line = varying ? "This span contains a curve. Preview first, then choose Cover original "
                         "curve to draw over it."
                       : blocked->message + "    " + blocked->hint;
    else if (line.empty()) {
        if (inside)
            line =
                "Space to listen    •    D for the dry note    •    B to bypass    •    Enter to "
                "go to the line";
        else if (count > maxNodes)
            line = "This voice needs fewer nodes to play live. The offline score is unchanged.";
        else if (checked_ && check_.input && check_.input->notice)
            line = *check_.input->notice;
        else if (revising)
            line = "Try a key, then Update voice. This changes the sound on this track only.";
        else if (gesture)
            line =
                "Ctrl+Enter to hear the mix    •    The "
                "dotted line is the original curve";
        else if (edited && draft_.keepEdits) {
            line = checked_ && check_.edits && check_.edits->unchanged
                       ? "Same performance as the current take. The player’s edits are orange."
                       : "Your piano-roll notes are orange. Use In mix to hear the track and "
                         "controllers.";
        } else if (draft_.modified)
            line = "A new take will leave the piano-roll edits on the previous take.";
        else if (mix)
            line = check_.kind == "midi" ? "In mix uses the instrument on this channel. "
                                           "Turn it off to hear a reference voice."
                                         : "Ctrl+Enter to hear the mix    •    Includes "
                                           "effects, sends and master processing";
        else if (check_.kind == "midi")
            line =
                "The reference voice follows the pedal. Use In mix to hear the track instrument.";
        else
            line =
                "Ctrl+Enter to preview    •    Ctrl+drag a digit to tune    •    Double-click a "
                "control to reset";
    }
    w_.status->hint.name = ui::shortcutLabel(line);
    w_.status->setText(w_.status->hint.name);
}

bool MusicEditor::adjustingControls() const {
    const auto* focus = panel_.root().focused();
    return dragging_ ||
           (focus && focus->id().starts_with("music.ctrl.") && focus->id().ends_with(".value"));
}

void MusicEditor::controls(const std::vector<music_results::Control>& list) {
    if (!w_.controls) return;
    // Keeping the same widgets while a slider is down preserves mouse capture
    // across a quick check and avoids resetting the controls' scroll position.
    std::vector<Knob> definitions;
    for (const auto& c : list)
        definitions.push_back({c.name, c.minimum, c.maximum, c.initial, c.signal});
    const bool rebuild = definitions != knobs_;
    // A score may add a knob when another crosses a threshold. Never
    // destroy the active slider or uncommitted text during a check.
    pendingControls_ = rebuild && adjustingControls();
    if (pendingControls_) return;
    auto& group = w_.controls->content();
    if (rebuild) {
        group.clear();
        knobs_ = std::move(definitions);
        if (list.empty()) {
            auto& text = group.emplace<ui::TextBlock>(
                "music.knobs.help", "Declare a knob or control in the score to adjust it here.",
                ui::Font::Ui, "small", "ink-quiet");
            text.layout.height = SizeRule::content();
        }
    }
    int index = 0;
    for (const auto& c : list) {
        const auto id = "music.ctrl." + std::to_string(++index);
        const std::string name = c.name;
        const double low = c.minimum, high = c.maximum;
        const double initial = c.initial, value = c.value;
        const auto normalized = [low, high](double x) {
            if (std::isfinite(high - low)) return (x - low) / (high - low);
            return (x * .5 - low * .5) / (high * .5 - low * .5);
        };
        if (rebuild) {
            auto& caption = row(group, (id + ".row").c_str(), 23);
            label(caption, id + ".label", name, true).layout.width = SizeRule::fraction();
            auto& field = caption.emplace<ui::TextField>(id + ".value");
            field.layout.width = SizeRule::fixed(86);
            auto& knob = group.emplace<ScoreSlider>(id);
            knob.layout.height = SizeRule::fixed(22);
            knob.wheel = false;
            knob.menu = [this, &knob, name, initial] {
                if (publishing() || !valid() || (!draft_.item && !draft_.drawing)) return;
                popup(knob, {menuEntry("Set in other scores…", [this, name, initial] {
                          const auto it = draft_.values.find(name);
                          scores_->control(name, it == draft_.values.end() ? initial : it->second);
                      })});
            };
            knob.setDefault(normalized(initial));
            auto set = [this, name, initial](double v) {
                if (initial == v)
                    draft_.values.erase(name);
                else
                    draft_.values[name] = v;
                // Keep hidden and temporarily renamed controls recoverable.
                // Evict only unused names if the draft outgrows the score limit.
                if (draft_.values.size() > 64) {
                    std::erase_if(draft_.values, [&](const auto& pair) {
                        return std::none_of(knobs_->begin(), knobs_->end(),
                                            [&](const Knob& k) { return k.name == pair.first; });
                    });
                }
                changed();
            };
            knob.onChange = [this, low, high, initial, &field, &knob, set](double v,
                                                                           ui::Gesture g) {
                if (g == ui::Gesture::Begin) {
                    dragging_ = false;
                    return;
                }
                if (g != ui::Gesture::End) {
                    if (!dragging_) remember();
                    dragging_ = true;
                    const double actual =
                        v == knob.defaultValue() ? initial : std::lerp(low, high, v);
                    field.setText(number(actual, 5));
                    set(actual);
                }
                if ((g == ui::Gesture::End || g == ui::Gesture::Set) &&
                    std::exchange(dragging_, false) && check_.kind != "analysis")
                    hearChange();
            };
            field.onBlur = field.onSubmit = [this, low, high, normalized, &knob, &field,
                                             set](const std::string& text) {
                const auto current = std::lerp(low, high, knob.value());
                if (text == number(current, 5)) return;
                double n = 0;
                if (!parse(text, n) || n < low || n > high) {
                    field.setText(number(current, 5));
                    return status("Choose a number from " + number(low) + " to " + number(high));
                }
                remember();
                knob.setValue(normalized(n));
                field.setText(number(n, 5));
                set(n);
            };
        }
        auto& field = *static_cast<ui::TextField*>(group.find(id + ".value"));
        auto& knob = *static_cast<ScoreSlider*>(group.find(id));
        knob.retained =
            value == initial && draft_.values.contains(name) && draft_.values.at(name) == value;
        knob.hint.name = name + "    " + number(low) + " to " + number(high);
        if (knob.retained)
            knob.hint.name += "    •    Kept at the default. Double-click to follow the code.";
        if (draft_.item || draft_.drawing)
            knob.hint.name += "    •    Right-click to set in other scores";
        if (!knob.dragging()) knob.setValue(normalized(value));
        if (panel_.root().focused() != &field) field.setText(number(value, 5));
    }
    if (rebuild) group.relayout();
}
}  // namespace supple::gui
