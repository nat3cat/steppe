// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The Music window's draft page: its widgets, and what they show.
#include "music/music_editor.h"

#include <SDL3/SDL_keycode.h>
#include <supple/lua/decimal.h>
#include <supple/ui/shortcut.h>
#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>
#include "music/music_inside.h"
#include "music/music_keyboard.h"
#include "music/music_list_widgets.h"
#include "music/music_phrase.h"
#include "music/music_scores.h"
#include "music/music_transfer.h"
#include "music/music_widgets.h"
#include "supple/ui/controls.h"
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

void apply(ui::Button& button, const music_view::Action& action) {
    button.setText(action.text);
    button.hint.name = ui::shortcutLabel(action.hint);
    enable(button, action.enabled);
}
}  // namespace

Status MusicEditor::show() {
    if (panel_.isOpen()) {
        panel_.raise();
        if (auto* list = sheet()) {
            if (list->writing()) return {};
            list->showEditor();
        }
        follow();
        return {};
    }
    SUPPLE_TRY(panel_.ensure());
    auto page = std::make_unique<ui::Node>("music");
    page->layout.dir = Dir::Column;
    buildHeader(*page);
    auto& body = page->emplace<ScoreBody>();
    buildSource(body.emplace<ui::Node>("music.source"));
    auto& settings = body.emplace<ScoreSettings>();
    body.settings = &settings;
    buildSettings(settings);
    buildInstrument(settings);
    lanes_.onCover = [this](bool on) {
        cover_ = on;
        status({});
    };
    lanes_.onCopy = [this] { copyDrawing(); };
    lanes_.buildDrawing(settings);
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

void MusicEditor::buildHeader(ui::Node& page) {
    auto& top = page.emplace<ScoreHeader>();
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
}

void MusicEditor::buildSource(ui::Node& left) {
    left.layout.dir = Dir::Column;
    left.layout.gap = 5;
    left.layout.padding = ui::Insets::all(9);
    w_.code = &left.emplace<ui::TextArea>("music.code", draft_.source);
    w_.code->lua = true;
    w_.code->onAdjust = [this](std::string_view source, std::size_t byte) {
        return tuneNumber(source, byte);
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
}

// Dragging a number in the code: ten steps of its last digit at a time, or
// one with Shift.
std::optional<ui::TextArea::Adjustment> MusicEditor::tuneNumber(std::string_view source,
                                                                std::size_t byte) {
    if (source.size() > ui::TextArea::kLuaMaxBytes) return {};
    auto number = lua::source::decimalAt(source, byte);
    if (!number) return {};
    // An ordinary edit drops the previous selection. A tuning gesture
    // can replay the inspected strike once the revised score checks.
    tuning_ =
        ((mix_ && !draft_.instrument) || loop_ || draft_.env) ? Request{Action::Preview} : strike_;
    tuning_.noteWord.reset();  // number edits replay the written score
    if (tuning_.event && !tuning_.eventLine) tuning_.eventLine = eventLine(tuning_.event);
    return ui::TextArea::Adjustment{
        number->begin(), number->end(),
        [n = std::move(*number), origin = 0.f, previous = 0.f, fine = false, base = 0, current = 0](
            float dx, unsigned mods) mutable {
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
}

void MusicEditor::buildSettings(ui::Node& right) {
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
    wireControls();
    controls_.build(right);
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
}

void MusicEditor::buildInstrument(ui::Node& right) {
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
}

MusicSheet* MusicEditor::sheet() const {
    if (scores_->visible()) return scores_.get();
    return transfer_->visible() ? transfer_.get() : nullptr;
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
    controls_.clear();
    checkedSource_.clear();
    checked_ = false;
    due_.reset();
    if (!publishing()) stop();
}

music_view::Facts MusicEditor::facts() const {
    music_view::Facts f{draft_, app_.head(), check_};
    f.checked = checked_;
    f.sameCode = checkedSource_ == draft_.source;
    f.everChecked = !checkedSource_.empty();
    f.conflict = conflict_;
    f.busy = publishing();
    f.playing = auditioning();
    f.inside = inspecting();
    f.mix = mixing();
    f.cover = cover_;
    f.voice = voice_;
    if (draft_.env) f.lane = laneName(*draft_.env);
    f.voiceProgram = file_->voiceProgram;
    f.rackNotes = rackNotes_;
    f.status = status_;
    f.alert = alert_;
    return f;
}

void MusicEditor::refresh() {
    if (!w_.code) return;
    const auto v = music_view::describe(facts());
    showHeader(v);
    showSource(v);
    showSettings(v);
    showInstrument(v);
    w_.status->hint.name = ui::shortcutLabel(v.status);
    w_.status->setText(w_.status->hint.name);
}

void MusicEditor::showHeader(const music_view::View& v) {
    const bool busy = publishing(), playing = auditioning();
    w_.title->setText(v.title);
    w_.title->setMark(v.mark, "track-orange");
    enable(*w_.examples, !busy);
    enable(*w_.library, !busy);
    enable(*w_.menu, !busy);
    music_ui::show(*w_.mix, !v.gesture && !v.analysis && !v.revising);
    w_.mix->setOn(mixing());
    enable(*w_.mix, v.ready && !v.analysis && !v.gesture && !v.onlyKeys);
    music_ui::show(*w_.loop, !v.revising || !v.offerPhrase);
    enable(*w_.loop, v.ready && !v.analysis && !v.onlyKeys);
    apply(*w_.preview, v.preview);
    w_.preview->icon = playing      ? ui::Icon::Stop
                       : v.onlyKeys ? ui::Icon::Piano
                       : v.analysis ? ui::Icon::File
                                    : ui::Icon::Play;
    w_.preview->setTextColor(playing ? "playing" : "");
    // Opening a file gives one constant key map. A field that commits
    // on blur doesn't invalidate those keys or turn Add into Write.
    w_.addPhrase->layout.width = SizeRule::fixed(v.revising ? 95 : 122);
    music_ui::show(*w_.addPhrase, v.offerPhrase);
    enable(*w_.addPhrase,
           v.ready && v.offerPhrase && checkedSource_ == draft_.source && !voice_.empty());
    music_ui::show(*w_.write, v.revising || !v.offerPhrase);
    apply(*w_.write, v.write);
    w_.write->icon = busy                           ? ui::Icon::Clock
                     : v.revising || draft_.drawing ? ui::Icon::Check
                                                    : ui::Icon::Plus;
}

void MusicEditor::showSource(const music_view::View& v) {
    enable(*w_.readings, checked_);
    // Leave the full height to the code or signal path when a player has
    // no phrase. Follow the displayed score through an in-flight knob edit.
    music_ui::show(*w_.phrase, !v.analysis && !w_.phrase->keysOnly());
    music_ui::show(*w_.readings, v.analysis);
    const bool inside = inspecting(), sameCode = checkedSource_ == draft_.source;
    inspector_.showButton(inside || (v.audio && (checked_ || sameCode)),
                          inside || (v.ready && checked_), v.onlyKeys);
    music_ui::show(*w_.report, checked_ && check_.report && !v.analysis);
    const bool comparingNote = v.audio && noteWords() && sameCode;
    music_ui::show(*w_.summary, !comparingNote);
    words_.setNoteVisible(comparingNote);
    if (comparingNote) noteWordDisplay(v.ready && checked_);
    music_ui::show(*w_.cost, !comparingNote && !v.analysis && !v.gesture && !v.onlyKeys);
    enable(*w_.cost, checked_ && !publishing() && !check_.voiceCosts.empty());
}

void MusicEditor::showSettings(const music_view::View& v) {
    const bool busy = publishing();
    w_.info->setText(v.place);
    apply(*w_.target, v.target);
    sourceLabels(v.ready);
    enable(*w_.length, (v.revising || !draft_.pinned()) && !busy);
    enable(*w_.seed, !busy);
    midiDisplay(v.ready);
    music_ui::show(*w_.keep, v.edited);
    enable(*w_.keep, v.ready && draft_.canKeep);
    w_.keep->setOn(draft_.keepEdits);
    music_ui::show(*w_.editInfo, v.edited);
    if (v.edited) w_.editInfo->setText(v.edits);
    MusicLanes::Drawing drawing;
    drawing.visible = v.gesture;
    drawing.varying = v.covers;
    drawing.copy = draft_.drawing || v.neighbor;
    drawing.info = v.drawing;
    drawing.cover = cover_;
    drawing.ready = v.ready;
    lanes_.showDrawing(drawing);
}

void MusicEditor::showInstrument(const music_view::View& v) {
    auto& keys = *w_.keys;
    music_ui::show(keys, !v.gesture && !voice_.empty());
    if (v.keys) keys.setMap(voice_, *v.keys);
    if (playing_.empty()) keys.setPlaying(-1);
    // A click can commit a numeric field on blur. Keep the last map
    // interactive until its replacement arrives, and validate before sound.
    enable(keys, v.ready && !voice_.empty() && draft_.source == checkedSource_);
    if (!keys.enabled || !keys.visible) keys.endGesture();

    music_ui::show(*w_.voiceRow, v.instrument);
    music_ui::show(*w_.voice, v.instrument);
    apply(*w_.voice, v.voice);
    w_.voice->setTextColor(v.voiceTooLarge ? "meter-hot" : "");
    music_ui::show(*w_.pressure, v.instrument && keys.visible && readsPressure());
    enable(*w_.pressure, keys.enabled);
    music_ui::show(*w_.liveRow, v.instrument);
    music_ui::show(*w_.live, v.instrument);
    apply(*w_.live, v.live);
    music_ui::show(*w_.hold, v.instrument && keys.visible);
    enable(*w_.hold, keys.enabled);
    const bool hasWords = v.instrument && words();
    words_.setKeyVisible(hasWords);
    if (hasWords) wordDisplay(keys.enabled);
    music_ui::show(*w_.liveLabel, v.gesture || (v.instrument && !hasWords));
    w_.liveLabel->setText(v.voiceTitle);
}

void MusicEditor::wireControls() {
    controls_.onStart = [this] { remember(); };
    controls_.onSet = [this](const std::string& name, double value, double initial) {
        if (value == initial)
            draft_.values.erase(name);
        else
            draft_.values[name] = value;
        // Keep hidden and temporarily renamed controls recoverable.
        // Evict only unused names if the draft outgrows the score limit.
        if (draft_.values.size() > 64)
            std::erase_if(draft_.values,
                          [this](const auto& kept) { return !controls_.declares(kept.first); });
        changed();
    };
    controls_.onRest = [this] {
        if (check_.kind != "analysis") hearChange();
    };
    controls_.onRefused = [this](std::string why) { status(std::move(why)); };
    controls_.onMenu = [this](ui::Node& at, const std::string& name, double initial) {
        if (publishing() || !valid() || (!draft_.item && !draft_.drawing)) return;
        popup(at, {menuEntry("Set in other scores…", [this, name, initial] {
                  const auto it = draft_.values.find(name);
                  scores_->control(name, it == draft_.values.end() ? initial : it->second);
              })});
    };
}

void MusicEditor::showControls(const std::vector<music_results::Control>& list) {
    controls_.show(list, draft_.values, draft_.item || draft_.drawing);
}
}  // namespace supple::gui
