// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "midi_editor.h"
#include "clip_context_edit.h"
#include "midi_editor_internal.h"
#include "midi_event_list.h"
#include "panel_grip.h"
#include "panel_height.h"
#include "param_menu.h"
#include "plugin_scales.h"
#include "supple/engine/music.h"
#include "supple/harmony/harmony.h"
#include "supple/ui/shortcut.h"
#include "take_follow.h"
#include "workspace.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>

#include "supple/model/context.h"
#include "supple/model/follow.h"
#include "supple/model/schemas.h"
#include "supple/model/source_mapping.h"
#include "supple/notation/notation.h"
#include "supple/peaks/peaks.h"
#include "supple/ui/controls.h"
#include "supple/ui/gl.h"
#include "supple/ui/popup.h"
#include "supple/ui/scroll_view.h"
#include "supple/ui/text_area.h"
#include "supple/ui/text_field.h"
#include "supple/ui/widgets.h"
#include "supple/views/chord_field.h"
#include "supple/views/follow_words.h"
#include "supple/views/item_body.h"
#include "supple/views/lanes.h"
#include "supple/views/launcher.h"
#include "supple/views/mouse_map.h"
#include "supple/views/object_name.h"

namespace supple::gui {

using namespace midi_editor_detail;

namespace {

constexpr auto kCompileDelay = std::chrono::milliseconds(300);
constexpr float kGripHeight = 6;  // the top border that resizes the panel

}  // namespace

// The widgets' shared helpers, declared in midi_editor_internal.h.
namespace midi_editor_detail {
ui::Color velocityColor(const ui::Theme& t, const RollState& s, int velocity, bool selected) {
    const ui::Color base = selected ? t.color("focus") : s.color ? s.color(t) : t.color("accent");
    const ui::Color ground = t.color("ground");
    const float k = 0.45f + 0.55f * static_cast<float>(velocity) / 127.0f;
    return {ground.r + (base.r - ground.r) * k, ground.g + (base.g - ground.g) * k,
            ground.b + (base.b - ground.b) * k, 1};
}

}  // namespace midi_editor_detail

MidiEditor::MidiEditor(ui::Root& root, AppActions& actions, cmd::Dispatcher& dispatcher,
                       engine::EngineApp& app, const views::Selection& selection)
    : root_(root),
      actions_(actions),
      dispatcher_(dispatcher),
      app_(app),
      selected_(selection),
      scales_(std::make_unique<PluginScales>(dispatcher, &app)) {
    // The notes take the colour their item has in the arrangement.
    state_.color = [this](const ui::Theme& theme) {
        const model::Session& s = app_.head();
        if (auto id = model::Id::parse(state_.item)) {
            if (const model::Item* item = s.items.find(*id)) {
                const model::Track* track = s.tracks.find(item->track);
                return views::Lanes::itemColor(theme, *item, track,
                                               track ? track->type : model::StripType::Channel);
            }
            if (const model::Clip* clip = s.clips.find(*id))
                return views::clipColor(theme, s, *clip);  // as its launcher cell
        }
        return theme.color("accent");
    };
    // The selected MIDI item, or the one a caller names.
    actions_.addUiFor("ui.midi.edit", "MIDI: edit selected item", "item",
                      [this](const json::Value& v) -> Status {
                          if (v.isString()) return open(v.asString());
                          for (model::Id item : selected_.items())
                              if (open(item.str())) return {};
                          return Error("gui.midi", "select a MIDI item to edit");
                      });
    actions_.addUi("ui.midi.close", "MIDI: close editor", [this] { close(); });
    // Alt+E: hide the editor, or show it on the item it had last (else the
    // selected clip after a launcher click, the selected MIDI item, the first
    // MIDI item, the first MIDI clip); nothing when there is no MIDI.
    actions_.addUi("ui.midi.toggle", "MIDI: show or hide the editor", [this] {
        if (isOpen()) {
            close();
            return;
        }
        const model::Session& s = app_.head();
        // A MIDI take; an audio clip only when it was open last or picked in
        // the launcher.
        std::set<std::string> picked;
        if (!lastItem_.empty()) picked.insert(lastItem_);
        auto isMidi = [&](const std::string& text) {
            const auto o = midiOwner(s, text);
            return o && (o->source || picked.contains(text));
        };
        std::vector<std::string> candidates;
        if (!lastItem_.empty()) candidates.push_back(lastItem_);
        if (selected_.focusOn(views::Selection::Focus::Clips))
            for (model::Id clip : selected_.clips()) {
                candidates.push_back(clip.str());
                picked.insert(clip.str());
            }
        for (model::Id item : selected_.items()) candidates.push_back(item.str());
        for (const auto& e : s.items) candidates.push_back(e.id.str());
        for (const auto& e : s.clips) candidates.push_back(e.id.str());  // none: a clip
        for (const std::string& it : candidates)
            if (isMidi(it) && open(it)) return;
    });
    actions_.addUi("ui.midi.quantize", "MIDI: quantize selected notes (or all)",
                   [this] { quantize(); });
    actions_.addUi("ui.midi.notes.delete", "MIDI: delete selected notes (or the event list's)",
                   [this] { removeSelected(); });
    // The arrows: a semitone, or a scale degree while the key button is on.
    actions_.addUi("ui.midi.notes.up",
                   "MIDI: transpose selected notes up a semitone (a degree with the key button on)",
                   [this] { state_.degrees ? transposeDegrees(1) : transpose(1); });
    actions_.addUi(
        "ui.midi.notes.down",
        "MIDI: transpose selected notes down a semitone (a degree with the key button on)",
        [this] { state_.degrees ? transposeDegrees(-1) : transpose(-1); });
    actions_.addUi("ui.midi.notes.degree_up", "MIDI: move selected notes up a scale degree",
                   [this] { transposeDegrees(1); });
    actions_.addUi("ui.midi.notes.degree_down", "MIDI: move selected notes down a scale degree",
                   [this] { transposeDegrees(-1); });
    actions_.addUi("ui.midi.notes.octave_up", "MIDI: transpose selected notes up an octave",
                   [this] { transpose(12); });
    actions_.addUi("ui.midi.notes.octave_down", "MIDI: transpose selected notes down an octave",
                   [this] { transpose(-12); });
    actions_.addUi("ui.midi.notes.earlier", "MIDI: move selected notes a grid step earlier",
                   [this] { nudge(-1); });
    actions_.addUi("ui.midi.notes.later", "MIDI: move selected notes a grid step later",
                   [this] { nudge(1); });
    actions_.addUi("ui.midi.notes.copy", "MIDI: copy selected notes", [this] { copySelected(); });
    actions_.addUi("ui.midi.notes.cut", "MIDI: cut selected notes", [this] { cutSelected(); });
    actions_.addUi("ui.midi.notes.paste", "MIDI: paste notes at the playhead", [this] { paste(); });
    actions_.addUi("ui.midi.notes.duplicate", "MIDI: duplicate selected notes after themselves",
                   [this] { duplicate(); });
    actions_.addUi("ui.midi.notes.select_all", "MIDI: select all notes", [this] { selectAll(); });
    actions_.addUi("ui.midi.hear", "MIDI: hear selected notes or stop",
                   [this] { hearSelection(); });
    actions_.addUi("ui.midi.pressure", "MIDI: show or hide finger pressure", [this] {
        if (isOpen() && !state_.audio) pressureLane(!pressureShown_);
    });
    actions_.addUi("ui.midi.words", "MIDI: try a word on selected notes", [this] { openWords(); });
    actions_.addUi("ui.midi.notes.select_none", "MIDI: clear the note selection",
                   [this] { selectNone(); });
}

MidiEditor::~MidiEditor() { closeWords(); }

std::unique_ptr<ui::Node> MidiEditor::build() {
    auto panel = std::make_unique<Panel>(*this);
    panel_ = panel.get();
    panel->layout.dir = ui::Layout::Dir::Column;
    panel->layout.height = ui::SizeRule::fixed(height_);
    panel->layout.minHeight = kMinHeight;
    panel->visible = false;
    auto& grip = panel->emplace<PanelGrip>("midi.grip", kGripHeight);
    grip.size = [this] { return panel_->bounds().h; };
    grip.resize = [this](float h) { setHeight(h); };
    grip.reset = [this] { setHeight(kDefaultHeight); };
    auto& header = panel->emplace<EditorCommands>();
    title_ = &header.emplace<EditorTitle>(state_);
    scores_ = &header.emplace<ui::Button>("midi.scores", "Scores…", [this] {
        if (state_.clip || app_.projectGeneration() != projectGeneration_) return;
        actions_.run("ui.music.update", json::Value::object({{"item", state_.item}}));
    });
    scores_->visible = false;
    for (auto [label, grid] : {std::pair{"1/4", 1.0},
                               {"1/8", 0.5},
                               {"1/16", 0.25},
                               {"1/32", 0.125},
                               {"1/8T", 1.0 / 3}}) {
        const double gv = grid;
        auto& gridButton =
            header.emplace<ui::Button>(std::string("midi.grid.") + label, label, [this, gv] {
                state_.grid = gv;
                state_.lastLength = gv;
                refreshTitle();
                if (roll_) roll_->invalidate();
            });
        gridButton.quiet = true;
        grids_.push_back(&gridButton);
        midiOnly_.push_back(&gridButton);
    }
    // Snap stays for an audio clip: its lanes snap to a seconds grid.
    auto& snap = header.emplace<ui::Button>("midi.snap", "Snap", [this] {
        state_.snap = !state_.snap;
        refreshTitle();
    });
    snap_ = &snap;
    snap.icon = ui::Icon::Magnet;
    snap.hint = {"Snap to grid", {}};
    auto& quantizeButton =
        header.emplace<ui::Button>("midi.quantize", "Quantize", [this] { quantize(); });
    quantizeButton.icon = ui::Icon::Grid;
    quantizeButton.hint = {"Quantize", {}};
    midiOnly_.push_back(&quantizeButton);
    // A following take (gui.md §4.7): Written shows the written pitches, the
    // sounding ones outlined; Pass picks which pass of a looped item whose
    // passes sound differently the roll shows. Each only while it applies.
    writtenButton_ =
        &header.emplace<ui::Toggle>("midi.written", "Written", "accent", [this](bool on) {
            state_.written = on;
            (void)reload();
        });
    writtenButton_->layout.width = ui::SizeRule::content();
    writtenButton_->textSize = "small";
    writtenButton_->offInk = "ink";
    writtenButton_->visible = false;
    passButton_ = &header.emplace<ui::Button>("midi.pass", "Pass 1", [this] { openPassMenu(); });
    passButton_->layout.width = ui::SizeRule::content();
    passButton_->visible = false;
    // The key at the item's start; lit, pitch drags and arrows go by degrees.
    // An audio clip's is its one key point, set from the button's menu.
    keyButton_ = &header.emplace<ui::Toggle>("midi.key", "No key", "accent", [this](bool on) {
        if (state_.audio) {
            keyButton_->setOn(false);
            openAudioKeyMenu();
            return;
        }
        state_.degrees = on;
    });
    keyButton_->layout.width = ui::SizeRule::content();
    keyButton_->textSize = "small";  // as the header's buttons
    keyButton_->offInk = "ink";
    keyButton_->enabled = false;
    // One menu owns every lane under the roll (gui.md §4.7).
    lanesButton_ = &header.emplace<ui::Button>("midi.lanes", "Lanes", [this] { openLanesMenu(); });
    auto& notation = header.emplace<ui::Button>("midi.notation.toggle", "Notation", [this] {
        if (!notationPane_) return;
        notationPane_->visible = !notationPane_->visible;
        if (!notationPane_->visible) root_.releaseWithin(notationPane_);
        root_.relayout();
        root_.damageAll();
    });
    auto& events = header.emplace<ui::Button>("midi.list.toggle", "List", [this] {
        if (!listPane_ || !rollPane_) return;
        listPane_->visible = !listPane_->visible;
        rollPane_->visible = !listPane_->visible;
        roll_->visible = !listPane_->visible;
        eventList_->activate(listPane_->visible);
        if (!listPane_->visible) root_.focus(roll_);
        root_.relayout();
        root_.damageAll();
    });
    lanesButton_->icon = ui::Icon::Automation;
    lanesButton_->hint = {"Edit lanes", {}};
    midiOnly_.push_back(&notation);
    midiOnly_.push_back(&events);
    notation.icon = ui::Icon::Code;
    notation.hint = {"Notation", {}};
    events.icon = ui::Icon::Track;
    events.hint = {"Event list", {}};
    auto& dismiss = header.emplace<ui::Button>("midi.close", "Close", [this] { close(); });
    dismiss.symbol(ui::Icon::Close).hint = {"Close editor", {}};

    auto& body = panel->emplace<EditorBody>();
    body.layout.dir = ui::Layout::Dir::Row;
    body.layout.height = ui::SizeRule::fraction();
    auto& left = body.emplace<ui::Node>("midi.left");
    rollPane_ = &left;
    left.layout.dir = ui::Layout::Dir::Column;
    left.layout.width = ui::SizeRule::fraction();
    bars_ = &left.emplace<BarStrip>(state_, *this, barLabels_, chordLabels_);
    bars_->layout.dir = ui::Layout::Dir::Row;
    bars_->layout.align = ui::Layout::Align::Start;
    rulerHear_ = &bars_->emplace<ui::Button>("midi.bars.hear", "Hear", [this] {
        if (state_.passage) {
            listening_.reset();
            forgetPassage();
            notice("Cleared the passage. A plays the whole selection.");
        } else
            hearSelection();
        root_.focus(roll_);
    });
    rulerHear_->layout.width = ui::SizeRule::fixed(kKeysWidth - 1);
    rulerHear_->layout.height = ui::SizeRule::fixed(BarStrip::kHeight);
    rulerHear_->quiet = true;
    auto& rollRow = left.emplace<ui::Node>("midi.rollrow");
    rollRow.layout.dir = ui::Layout::Dir::Row;
    rollRow.layout.height = ui::SizeRule::fraction();
    auto& keys = rollRow.emplace<Keys>(state_, *this);
    keys_ = &keys;
    auto& roll = rollRow.emplace<Roll>(state_, *this);
    roll_ = &roll;
    auto& lanes = left.emplace<LaneView>(*bars_).content();
    auto& vel = lanes.emplace<VelocityLane>(state_, *this, roll_);
    velocity_ = &vel;
    auto& turn = lanes.emplace<TurnLane>(state_, *this, roll_);
    turnLane_ = &turn;
    ccLane_ = &lanes.emplace<CcLane>(state_, *this, roll_);
    pressureLane_ = &lanes.emplace<PressureLane>(state_, *this, roll_);
    pressureLane_->layout.dir = ui::Layout::Dir::Row;
    pressureLane_->layout.align = ui::Layout::Align::Start;
    pressureLane_->layout.padding = {2, 4, 0, 0};
    pressureLane_->emplace<ui::Node>("midi.pressure.space");
    hear_ = &pressureLane_->emplace<ui::Button>("midi.pressure.hear", "Hear",
                                                [this] { hearSelection(); });
    hear_->layout.width = ui::SizeRule::fixed(50);
    hear_->layout.height = ui::SizeRule::fixed(18);
    // A MIDI clip's take envelopes and take FX envelopes (gui.md §4.7).
    envColumn_ = &lanes.emplace<ui::Node>("midi.envlanes");
    envColumn_->layout.dir = ui::Layout::Dir::Column;
    envColumn_->layout.height = ui::SizeRule::content();
    applyLanes();

    eventList_ = std::make_unique<MidiEventList>(root_, *this, app_);
    auto listPane = eventList_->build();
    listPane_ = listPane.get();
    body.add(std::move(listPane));

    auto& pane = body.emplace<ui::Node>("midi.notation");
    body.notation = notationPane_ = &pane;
    pane.layout.dir = ui::Layout::Dir::Column;
    pane.layout.width = ui::SizeRule::fixed(380);
    pane.layout.padding = ui::Insets{12, 8, 10, 10};
    pane.layout.gap = 7;
    notationTitle_ = &pane.emplace<ui::Heading>("midi.notation.title", ui::Icon::Code, "Notation");
    auto& text = pane.emplace<ui::TextArea>("midi.notation.text");
    text_ = &text;
    text.layout.height = ui::SizeRule::fraction();
    text.onChange = [this](const std::string&) {
        textDirty_ = true;
        compilePending_ = true;
        typedAt_.reset();  // the next pass starts the pause again
    };
    text.onSubmit = [this](const std::string&) { compileText(true, true); };
    text.onFocusChange = [this](bool focused) {
        if (focused) ++typingSession_;
        if (!focused && textDirty_) compileText(true);
    };
    diagnostics_ = &pane.emplace<ui::TextBlock>("midi.notation.diagnostics", "", ui::Font::Mono,
                                                "caption", "ink-quiet");
    diagnostics_->layout.height = ui::SizeRule::content();

    auto overlay = std::make_unique<RollPlayhead>(state_, roll_);
    playhead_ = overlay.get();
    playheadHandle_ = root_.addOverlay(std::move(overlay));
    return panel;
}

Status MidiEditor::open(const std::string& item) {
    forgetPassage();
    listening_.reset();
    closeWords();
    const std::string previous = state_.item;
    state_.item = item;
    state_.selected.clear();
    if (auto r = reload(); !r) {
        state_.item = previous;
        return r;
    }
    lastItem_ = item;
    // Center the view on the notes (or middle C): a following take's as
    // drawn and as outlined, so both show.
    int lo = 127, hi = 0;
    for (std::size_t i = 0; i < state_.notes.size(); ++i) {
        const RollNote& n = state_.notes[i];
        for (const int p : {n.pitch, state_.soundingPitch(i, n).value_or(n.pitch)}) {
            lo = std::min(lo, p);
            hi = std::max(hi, p);
        }
    }
    if (state_.notes.empty()) lo = hi = 60;
    if (panel_) static_cast<Panel*>(panel_)->centrePitches(lo, hi, preferredRowHeight_);
    state_.scrollBeat = -0.25;
    if (roll_ && roll_->bounds().w > 0 && state_.itemLength > 0)
        state_.pixelsPerBeat = std::clamp(
            static_cast<double>(roll_->bounds().w) / (state_.itemLength + 0.5), 20.0, 400.0);
    turnDraft_ = textDirty_ = compilePending_ = false;
    reloadText();
    if (panel_) revealDock(*panel_);
    if (panel_ && !panel_->visible) {
        panel_->visible = true;
        root_.relayout();
    }
    root_.damageAll();
    if (listPane_ && listPane_->visible)
        eventList_->activate(true);
    else if (roll_)
        root_.focus(roll_);
    return {};
}

void MidiEditor::close() {
    forgetPassage();
    listening_.reset();
    closeWords();
    wordLayers_.clear();
    wordPathIssue_.clear();
    if (eventList_) eventList_->activate(false);
    if (textDirty_) compileText(true);
    state_.item.clear();
    laneOwner_.clear();
    state_.knobs.clear();
    state_.turn.reset();
    state_.turnedNotes = 0;
    state_.notes.clear();
    state_.selected.clear();
    state_.drag = RollState::Drag::None;
    state_.velocityNote.reset();
    state_.ccStroke.reset();
    state_.envLanes.clear();
    refreshEnvLanes();
    if (eventList_) eventList_->sync();
    if (panel_ && panel_->visible) {
        root_.releaseWithin(panel_);
        panel_->visible = false;
        root_.relayout();
        root_.damageAll();
    }
}

float MidiEditor::maxHeight() const { return maxPanelHeight(panel_, kMinHeight); }

void MidiEditor::applyHeight() {
    if (!panel_) return;
    const float shown = std::clamp(height_, kMinHeight, maxHeight());
    if (panel_->layout.height.value == shown) return;
    if (pressureLane_) pressureLane_->layout.height = ui::SizeRule::fixed(shown < 320 ? 52 : 68);
    panel_->layout.height = ui::SizeRule::fixed(shown);
    root_.relayout();
    root_.damageAll();
}

void MidiEditor::setHeight(float height) {
    height_ = std::clamp(height, kMinHeight, maxHeight());
    applyHeight();
}

json::Value MidiEditor::saveLayout() const {
    return json::Value::object({{"height", static_cast<double>(height_)},
                                {"velocity", state_.velocityShown},
                                {"cc", state_.ccShown ? state_.ccNumber : 0},
                                {"pressure", pressureShown_},
                                {"written", state_.written}});
}

void MidiEditor::loadLayout(const json::Value& v) {
    // The saved preference as is: the window may be smaller at load than when
    // it was saved, and applyHeight() only shrinks what is laid out.
    if (const json::Value* h = v.find("height");
        h && h->isNumber() && std::isfinite(h->asDouble())) {
        height_ = std::clamp(static_cast<float>(h->asDouble()), kMinHeight, 4000.0f);
        applyHeight();
    }
    if (const json::Value* vel = v.find("velocity"); vel && vel->isBool())
        state_.velocityShown = vel->asBool();
    if (const json::Value* w = v.find("written"); w && w->isBool()) state_.written = w->asBool();
    const auto* pressure = v.find("pressure");
    if (pressure && pressure->isBool())
        pressureShown_ = pressure->asBool();
    else if (v.find("cc"))
        pressureShown_ = false;
    // A controller the menu offers, or 0 for none; anything else is ignored.
    if (const json::Value* cc = v.find("cc"); cc && cc->isNumber()) {
        const double n = cc->asDouble();
        if (n == 0) state_.ccShown = false;
        for (const auto& [number, name] : kCcs)
            if (n == number) {
                state_.ccShown = true;
                state_.ccNumber = number;
            }
    }
    applyLanes();
}

void MidiEditor::applyLanes() {
    bool changed = false;
    auto show = [&](ui::Node* lane, bool shown) {
        if (!lane || lane->visible == shown) return;
        if (!shown) root_.releaseWithin(lane);  // a drag in it ends
        lane->visible = shown;
        changed = true;
    };
    const auto notes = state_.velocityShown && !state_.audio;
    show(velocity_, notes && !state_.turn);
    show(turnLane_, notes && state_.turn.has_value());
    show(ccLane_, state_.ccShown && !pressureShown_ && !state_.audio);
    show(pressureLane_, pressureShown_ && !state_.audio);
    if (!changed) return;
    root_.relayout();
    root_.damageAll();
}

void MidiEditor::applyMode() {
    // An audio clip has no notes: no grid, Snap, Quantize, notation, event
    // list, velocity or CC lane. Its pane keeps the title, the key button,
    // Lanes, Close, the waveform and its clip-time lanes.
    const bool audio = state_.audio;
    bool changed = false;
    auto show = [&](ui::Node* node, bool shown) {
        if (!node || node->visible == shown) return;
        if (!shown) root_.releaseWithin(node);
        node->visible = shown;
        changed = true;
    };
    for (ui::Node* n : midiOnly_) show(n, !audio);
    if (audio) {
        if (notationPane_ && notationPane_->visible) notationWasShown_ = true;
        if (notationPane_ && !notationPane_->visible && !audioShown_) notationWasShown_ = false;
        show(notationPane_, false);
        if (listPane_ && listPane_->visible) {
            eventList_->activate(false);
            show(listPane_, false);
            show(rollPane_, true);
            show(roll_, true);
        }
    } else if (audioShown_) {
        show(notationPane_, notationWasShown_);
    }
    audioShown_ = audio;
    applyLanes();
    if (!changed) return;
    root_.relayout();
    root_.damageAll();
}

void MidiEditor::pressureLane(bool show) {
    pressureShown_ = show;
    applyLanes();
    if (pressureLane_) static_cast<PressureLane*>(pressureLane_)->refresh(true);
}

void MidiEditor::refreshEnvLanes() {
    if (!envColumn_) return;
    std::vector<std::string> wanted;
    for (const RollEnvLane& l : state_.envLanes) wanted.push_back(l.key());
    if (wanted == envNodes_) {
        for (const auto& lane : envColumn_->children()) lane->invalidate();
        return;
    }
    root_.releaseWithin(envColumn_);
    envColumn_->clear();
    for (const std::string& key : wanted) envColumn_->emplace<EnvLane>(state_, *this, roll_, key);
    envNodes_ = std::move(wanted);
    root_.relayout();
    root_.damageAll();
}

Status MidiEditor::command(std::string_view name, json::Value args,
                           std::optional<std::uint64_t> expectedVersion, std::string_view what) {
    if (expectedVersion && (*expectedVersion != app_.head().version ||
                            gestureGeneration_ != app_.projectGeneration())) {
        follow({});
        return Error("gui.midi.stale", "the clip changed during the gesture", "/env",
                     "start the gesture again against the current clip");
    }
    auto r = dispatcher_.execute({std::string(name), std::move(args), kOrigin});
    if (!r) {
        if (actions_.onError) actions_.onError(std::string(what) + ": " + r.error().message);
        return std::move(r).error();
    }
    return reload();
}

std::string_view MidiEditor::wheelBehaviour(unsigned mods) const {
    static const views::MouseMap defaults;
    return (mouse_ ? *mouse_ : defaults).behaviour("midi.wheel", mods);
}

void MidiEditor::zoomRows(float wheel, float anchorY) {
    if (!roll_) return;
    const double offset = static_cast<double>(anchorY - roll_->bounds().y);
    const double at = state_.topPitch - offset / static_cast<double>(state_.rowHeight);
    state_.rowHeight = std::clamp(static_cast<float>(static_cast<double>(state_.rowHeight) *
                                                     std::pow(1.15, static_cast<double>(wheel))),
                                  kMinRowHeight, kMaxRowHeight);
    preferredRowHeight_ = state_.rowHeight;
    state_.topPitch = std::clamp(at + offset / static_cast<double>(state_.rowHeight), 12.0, 127.0);
    roll_->invalidate();
    if (keys_) keys_->invalidate();
}

void MidiEditor::scrollPitch(float wheel) {
    state_.topPitch = std::clamp(state_.topPitch + static_cast<double>(wheel) * 3, 12.0, 127.0);
    if (roll_) roll_->invalidate();
    if (keys_) keys_->invalidate();
}

// A clip's take lanes, in its unit (beats, or seconds for an audio clip);
// an item's are on the timeline.
void MidiEditor::collectEnvLanes(const MidiOwner& owner) {
    state_.envLanes.clear();
    if (owner.clip && owner.clip->activeTake) {
        const model::Session& head = app_.head();
        const model::Id takeId = *owner.clip->activeTake;
        std::vector<std::pair<std::pair<int, std::uint32_t>, RollEnvLane>> lanes;
        for (const auto& e : head.envelopes) {
            const model::Envelope& env = *e.value;
            if (!env.visible) continue;
            int order = 0;
            std::optional<views::EnvScale> scale;
            if (env.target.object == takeId) {
                scale = views::envScale(env);
                order = views::envOrder(env);
            } else if (env.target.object.kind == model::Kind::Fx) {
                const auto at = std::find(owner.take->chain.begin(), owner.take->chain.end(),
                                          env.target.object);
                if (at == owner.take->chain.end()) continue;
                scale = (*scales_)(env);
                order = 100 + static_cast<int>(at - owner.take->chain.begin());
            }
            if (!scale) continue;
            RollEnvLane lane;
            lane.env = e.id;
            lane.target = env.target;
            lane.envelope = env;
            lane.scale = *scale;
            lane.fallback = views::targetValue(head, env.target, *scale);
            lane.title = env.target.object == takeId ? views::envTitle(env) + " (take)"
                                                     : views::envTitle(env, head, &*scale);
            lanes.push_back({{order, e.id.n}, std::move(lane)});
        }
        // A take FX parameter a route shows without an envelope (ADR-0096
        // M5): its value and the band, after the FX's envelopes. A hidden
        // envelope on it gives the lane its curve, as on the timeline.
        std::set<std::pair<model::Id, std::string>> laned;
        for (const auto& l : lanes)
            laned.emplace(l.second.envelope.target.object, l.second.envelope.target.param);
        for (const auto& m : head.modulations) {
            const model::EnvTarget& target = m.value->target;
            if (!m.value->lane || target.object.kind != model::Kind::Fx ||
                laned.contains({target.object, target.param}))
                continue;
            const auto at =
                std::find(owner.take->chain.begin(), owner.take->chain.end(), target.object);
            if (at == owner.take->chain.end()) continue;
            laned.emplace(target.object, target.param);
            const model::Envelope* hidden = nullptr;
            model::Id hiddenId;
            for (const auto& e : head.envelopes)
                if (e.value->target == target) {
                    hidden = e.value.get();
                    hiddenId = e.id;
                }
            model::Envelope probe;
            probe.target = target;
            const auto scale = (*scales_)(hidden ? *hidden : probe);
            if (!scale) continue;
            RollEnvLane lane;
            lane.modOnly = !hidden;
            lane.target = target;
            lane.env = hiddenId;
            lane.envelope = hidden ? *hidden : probe;
            lane.scale = *scale;
            lane.fallback = views::targetValue(head, target, *scale);
            lane.title = views::envTitle(lane.envelope, head, &*scale);
            lanes.push_back({{100 + static_cast<int>(at - owner.take->chain.begin()),
                              hidden ? hiddenId.n : std::numeric_limits<std::uint32_t>::max()},
                             std::move(lane)});
        }
        std::sort(lanes.begin(), lanes.end(),
                  [](const auto& x, const auto& y) { return x.first < y.first; });
        for (auto& l : lanes) state_.envLanes.push_back(std::move(l.second));
    }
}

const model::Session& MidiEditor::head() const { return app_.head(); }

const views::UnipolarSource& MidiEditor::unipolarSource() const {
    static const views::UnipolarSource none;
    return unipolar_ ? *unipolar_ : none;
}

namespace {

RollState::ChordMark chordMarkOf(double beat, const model::ContextPoint& p) {
    const bool known = p.symbol.empty() || model::parseChordPoint(p).has_value();
    return {beat, p.symbol + (known ? "" : "?"), known};
}

// A take's own context on the roll's axis (gui.md §4.7): its points at roll
// beats (item time, the content's first pass) in [lo, hi), each at every
// repeat of its context beat, and the key and chord holding at lo carried in
// there; as project beats (itemPosition + roll beat), as the strip and keyAt
// read them. A note at roll beat t starts at unwrapped source beat
// start_offset + t × playrate, whose context beat is the phase plus that
// (model::contextBeatOf), so a point at context beat c falls at
// (c + k × period − phase − start_offset) / playrate.
void takeContextMarks(const model::Take& take, double itemPosition, double lo, double hi,
                      std::vector<RollState::ChordMark>& chords,
                      std::vector<RollState::KeySpan>& keys) {
    const double rate = take.playrate > 0 ? take.playrate : 1.0;
    struct Mark {
        double at;
        const model::ContextPoint* point;
    };
    std::vector<Mark> marks;
    for (const model::ContextPoint& p : take.context) {
        const double base = (p.beat - take.contextPhase - take.startOffset) / rate;
        if (!take.contextPeriod || !(*take.contextPeriod > 0)) {
            if (base >= lo && base < hi) marks.push_back({base, &p});
            continue;
        }
        const double step = *take.contextPeriod / rate;
        std::size_t n = 0;
        for (double t = base + std::ceil((lo - base) / step) * step; t < hi && n < 4096;
             t += step, ++n)
            marks.push_back({t, &p});
    }
    std::stable_sort(marks.begin(), marks.end(),
                     [](const Mark& a, const Mark& b) { return a.at < b.at; });
    // What holds at lo is carried in there; a mark that repeats the point
    // already holding (the first point, which holds before itself) adds no
    // cell, so it is drawn once, from the left.
    const double from = model::contextBeatOf(take, take.startOffset + lo * rate);
    const model::ContextPoint* lastKey = model::contextKeyPointAt(take.context, from);
    const model::ContextPoint* lastChord = model::contextChordPointAt(take.context, from);
    if (lastKey) keys.push_back({itemPosition + lo, model::parseKey(*lastKey)});
    if (lastChord) chords.push_back(chordMarkOf(itemPosition + lo, *lastChord));
    std::vector<std::pair<double, std::string>> keyChanges;
    for (const Mark& m : marks) {
        if (m.point->type == model::ContextType::Key) {
            if (m.point == lastKey) continue;
            lastKey = m.point;
            keys.push_back({itemPosition + m.at, model::parseKey(*m.point)});
            keyChanges.emplace_back(itemPosition + m.at, model::keyWords(*m.point));
        } else {
            if (m.point == lastChord) continue;
            lastChord = m.point;
            chords.push_back(chordMarkOf(itemPosition + m.at, *m.point));
        }
    }
    // Each key change after the one holding at lo is named in the row (gui.md
    // §4.7): on the cell of a chord at the same beat, else on a cell of its
    // own over the chord holding there.
    const std::vector<RollState::ChordMark> plain = chords;  // the chords alone, unnamed
    for (const auto& [beat, words] : keyChanges) {
        auto at = std::find_if(chords.begin(), chords.end(), [&](const RollState::ChordMark& c) {
            return c.beat >= beat - model::kPlaceSlack;
        });
        if (at != chords.end() && at->beat <= beat + model::kPlaceSlack) {
            at->keyPrefix = at->text.empty() ? words.size() : words.size() + 2;
            at->text = at->text.empty() ? words : words + ": " + at->text;
            continue;
        }
        RollState::ChordMark own{beat, words, true, true};
        const auto holding = std::find_if(
            plain.rbegin(), plain.rend(),
            [&](const RollState::ChordMark& c) { return c.beat < beat - model::kPlaceSlack; });
        if (holding != plain.rend()) {
            if (!holding->text.empty()) own.text += ": " + holding->text;
            own.known = holding->known;
        }
        chords.insert(at, std::move(own));
    }
}

}  // namespace

Status MidiEditor::reload() {
    const auto owner = midiOwner(app_.head(), state_.item);
    if (!owner) return Error("gui.midi", "no MIDI source", "/item");
    state_.frameShift = rollFrameShift(*owner);
    if (owner->audio) {
        // An audio clip neither follows nor has a written view.
        state_.following = false;
        state_.sounds.clear();
        state_.soundsAt = nullptr;
        state_.writtenKeyAt = nullptr;
        state_.writtenPlace = nullptr;
        state_.songPlace = nullptr;
        state_.otherChords.clear();
        state_.rowLabel.clear();
        state_.otherLabel.clear();
        if (writtenButton_) writtenButton_->visible = false;
        if (passButton_) passButton_->visible = false;
        return reloadAudio();
    }
    auto args = json::Value::object({{"item", state_.item}, {"knobs", true}});
    auto r = dispatcher_.execute({"midi.notes", std::move(args), kOrigin});
    if (!r) return std::move(r).error();
    // A reload replaces note indices and CC data; an old preview cannot be
    // committed against the new sequence (including undo and item switches).
    state_.cancelGesture();
    state_.audio = false;
    state_.wave.reset();
    const model::Take* take = owner->take;
    const model::MidiSource* source = owner->source;
    // A clip sits at beat 0 for the roll: its bars count from its start.
    state_.clip = owner->clip != nullptr;
    state_.itemPosition = owner->item ? model::itemSpan(app_.head(), *owner->item).startBeat : 0.0;
    state_.itemLength =
        owner->item ? model::itemLengthBeats(app_.head(), *owner->item) : owner->clip->length;
    const double rate = take->playrate > 0 ? take->playrate : 1.0;
    std::vector<RollNote> previous;
    if (laneOwner_ == state_.item && projectGeneration_ == app_.projectGeneration())
        previous.swap(state_.notes);
    if (turnLane_) static_cast<TurnLane*>(turnLane_)->forgetClick();
    state_.notes.clear();
    state_.notes.reserve(source->sequence.notes.size());
    state_.turnedNotes = 0;
    for (const auto& n : source->sequence.notes) {
        RollNote note;
        note.pitch = n.pitch;
        note.start =
            (static_cast<double>(n.start) / source->sequence.ppq - take->startOffset) / rate +
            state_.frameShift;
        note.length = static_cast<double>(n.length) / (source->sequence.ppq * rate);
        note.velocity = n.velocity;
        note.channel = n.channel + 1;
        if (!n.turns.empty()) {
            note.turns = std::make_shared<const std::vector<midi::Turn>>(n.turns);
            ++state_.turnedNotes;
        }
        note.releaseVelocity = n.offVelocity;
        state_.notes.push_back(std::move(note));
    }
    placeTurnHandles(previous, state_.notes);
    collectKnobs(*r);
    applyMode();
    std::erase_if(state_.selected, [&](std::size_t i) { return i >= state_.notes.size(); });
    // A following take (ADR-0098 amended, gui.md §4.7): what each note sounds
    // as, from model::soundingNotes as the engine compiles it, in the pass
    // shown; and a reading for previews and the pencil (model::placeAt). A
    // clip has no place: its roll is as written.
    state_.following = false;
    state_.sounds.clear();
    state_.soundsAt = nullptr;
    state_.writtenKeyAt = nullptr;
    state_.passes = 1;
    {
        // The places notes are named by, as midi.get names them (ADR-0100):
        // an item's written note at its unwrapped source beat (the roll's
        // beat less frameShift, through the offset and playrate), a clip's
        // where it first sounds (ClipContextAxis, as midi.edit), and a heard
        // note at its song beat.
        const auto ownerId = model::Id::parse(state_.item);
        const auto takeId = owner->item ? owner->item->activeTake : owner->clip->activeTake;
        if (ownerId && takeId) {
            state_.writtenPlace = [this, id = *ownerId, takeId = *takeId, clip = state_.clip,
                                   start = state_.itemPosition, shift = state_.frameShift,
                                   offset = take->startOffset,
                                   rate](double rollBeat) -> harmony::Place {
                const model::Session& s = app_.head();
                const model::Take* t = s.takes.find(takeId);
                if (!t) return {};
                if (clip) {
                    const model::Clip* c = s.clips.find(id);
                    if (!c) return {};
                    return model::clipNamePlace(*c, clipContextAxis(*c).contextBeat(rollBeat));
                }
                return model::writtenNamePlace(s, *t, start, offset + (rollBeat - shift) * rate);
            };
        } else {
            state_.writtenPlace = nullptr;
        }
        state_.songPlace = nullptr;
        if (owner->item)
            state_.songPlace = [this](double songBeat) {
                return model::songNamePlace(app_.head(), songBeat);
            };
    }
    state_.passShift = 0;
    state_.passesDiffer = false;
    const auto itemId = owner->item ? model::Id::parse(state_.item) : std::nullopt;
    if (itemId && take->follow != model::ClipFollow::None) {
        state_.following = true;
        const model::Session& head = app_.head();
        const auto heard = model::soundingNotes(head, *itemId, state_.itemPosition,
                                                state_.itemPosition + state_.itemLength);
        int last = 0;
        std::vector<int> first(state_.notes.size(), -1);
        for (const model::SoundingNote& o : heard) {
            last = std::max(last, static_cast<int>(o.pass));
            if (o.pass < 0 || o.note >= first.size()) continue;
            int& f = first[o.note];
            if (f < 0)
                f = o.sounds.pitch;
            else if (f != o.sounds.pitch)
                state_.passesDiffer = true;
        }
        state_.passes = last + 1;
        state_.pass = std::clamp(state_.pass, 0, state_.passes - 1);
        state_.sounds.assign(state_.notes.size(), {});
        // Every occurrence in a pass has the same shift (the pass's whole
        // loop lengths over the playrate), a chased note's too: its song beat
        // is where its start would have sounded. So a pass whose heard notes
        // all lie before the take's offset still gives the pass's shift.
        bool shiftSet = false;
        for (const model::SoundingNote& o : heard) {
            if (o.pass != state_.pass || o.note >= state_.sounds.size()) continue;
            const double shift = o.songBeat - (state_.itemPosition + state_.notes[o.note].start);
            state_.sounds[o.note] = {o.sounds.pitch, shift};
            if (!shiftSet) {
                state_.passShift = shift;
                shiftSet = true;
            }
        }
        // A note not heard in this pass (before the item's start, past its
        // end): what it would sound as there, by the place rule past the
        // edges (model::notePlace at its unwrapped source beat, then
        // soundingKey), not its written pitch.
        for (std::size_t i = 0; i < state_.notes.size(); ++i) {
            if (state_.sounds[i].pitch >= 0) continue;
            const RollNote& n = state_.notes[i];
            const model::NotePlace place =
                model::notePlace(*take, state_.itemPosition,
                                 take->startOffset + (n.start + state_.passShift) * rate);
            // Before the song's start no item can sound, and the song has no
            // key there: its context at beat 0 is read, as its first point
            // holds before itself.
            const harmony::Followed f = model::soundingKey(
                take->context, take->follow, *head.contextView, place.contextBeat,
                std::max(0.0, place.songBeat), n.channel - 1, n.pitch);
            state_.sounds[i] = {f.pitch, state_.passShift, false};
        }
        state_.soundsAt = [this, id = *itemId](int pitch, int channel, double beat) {
            const auto place = model::placeAt(app_.head(), id, beat);
            if (!place) return pitch;
            return model::soundsAt(*place, channel - 1, pitch).pitch;
        };
        state_.writtenKeyAt = [this, id = *itemId](double beat) -> std::optional<harmony::Key> {
            const auto place = model::placeAt(app_.head(), id, beat);
            return place ? place->take.key : std::nullopt;
        };
        // Where each pass starts sounding: its first heard note's song beat.
        passStarts_.assign(static_cast<std::size_t>(state_.passes), -1.0);
        for (const model::SoundingNote& o : heard) {
            if (o.pass < 0) continue;
            double& at = passStarts_[static_cast<std::size_t>(o.pass)];
            if (at < 0 || o.songBeat < at) at = o.songBeat;
        }
    } else {
        state_.pass = 0;
        passStarts_.clear();
    }
    {
        // The header's Written and Pass cells, only while they apply.
        const bool written = state_.following, pass = state_.following && state_.passesDiffer;
        bool moved = false;
        if (writtenButton_) {
            moved = moved || writtenButton_->visible != written;
            writtenButton_->visible = written;
            writtenButton_->setOn(state_.written);
        }
        if (passButton_) {
            moved = moved || passButton_->visible != pass;
            passButton_->visible = pass;
            const std::string text =
                "Pass " + std::to_string(state_.pass + 1) + " of " + std::to_string(state_.passes);
            if (passButton_->valueText() != text) {
                passButton_->setText(text);
                moved = true;
            }
        }
        // The notation and the list are the take's text: written notes,
        // said while the roll may show others (gui.md §4.7).
        if (notationTitle_) {
            const std::string title = state_.following ? "Notation \u00b7 written" : "Notation";
            if (notationTitle_->text() != title) notationTitle_->setText(title);
        }
        if (moved) root_.relayout();
    }
    state_.cc.clear();
    for (const json::Value& c : (*r)["cc"].asArray()) {
        if (c.find("number")->asInt() != state_.ccNumber || c.find("channel"))
            continue;  // channel 1
        state_.cc.push_back({c.find("beat")->asDouble() + state_.frameShift,
                             static_cast<int>(c.find("value")->asInt())});
    }
    collectEnvLanes(*owner);
    refreshEnvLanes();
    // Bars in a generous window around the item.
    state_.barLines.clear();
    const auto& map = *app_.head().timeMap;
    const int firstBar = std::max(1, map.barBeat(std::max(0.0, state_.itemPosition - 64)).bar);
    state_.firstBar = firstBar;
    for (int bar = firstBar; bar < firstBar + 512; ++bar) {
        const double at = map.beatOfBar(bar);
        if (at > state_.itemPosition + state_.itemLength + 64) break;
        state_.barLines.push_back(at);
    }
    // The context in the same window (ADR-0095): what holds at its start and
    // the changes in it. A clip has no place in time: it reads its own
    // context (ADR-0098), in clip beats, as midi.edit does, so the shading,
    // the spelling and a degree drag's preview agree with what the engine
    // commits. Without one no key holds.
    state_.keys.clear();
    state_.chords.clear();
    state_.keyMarks.clear();
    state_.contextShift = 0;
    state_.contextEnd = 0;
    if (state_.clip) {
        // The roll's axis is the take's content; a looped clip's context is
        // read through its loop window, as midi.edit reads it (review round
        // 77, L1). The strip shows the first pass.
        const model::Clip& clip = *owner->clip;
        const ClipContextAxis axis = clipContextAxis(clip);
        for (const auto& [beat, key] : clipKeySpans(clip)) state_.keys.push_back({beat, key});
        state_.contextShift = axis.from;
        state_.contextEnd = axis.from + axis.shownEnd();
        for (const model::ContextPoint& p : clip.context) {
            if (p.beat >= axis.shownEnd() - 1e-9) continue;  // a later pass
            const double at = p.beat + axis.from;
            if (p.type == model::ContextType::Key) {
                state_.keyMarks.push_back({at, model::keyWords(p), model::parseKey(p).has_value()});
                continue;
            }
            const bool known = p.symbol.empty() || model::parseChordPoint(p).has_value();
            state_.chords.push_back({at, p.symbol + (known ? "" : "?"), known});
        }
    } else {
        const model::Session& head = app_.head();
        const double lo = state_.itemPosition - 64;
        const double hi = state_.itemPosition + state_.itemLength + 64;
        for (const auto& k : head.contextView->keys) {
            if (k.beat > hi) break;
            const model::ContextPoint* p = head.context.find(k.id);
            if (!p) continue;
            if (k.beat <= lo) state_.keys.clear();
            state_.keys.push_back({k.beat, model::parseKey(*p)});
        }
        for (const auto& k : head.contextView->chords) {
            if (k.beat > hi) break;
            const model::ContextPoint* p = head.context.find(k.id);
            if (!p) continue;
            if (k.beat <= lo) state_.chords.clear();
            const bool known = p->symbol.empty() || model::parseChordPoint(*p).has_value();
            state_.chords.push_back({k.beat, p->symbol + (known ? "" : "?"), known});
        }
    }
    // A take's own context (gui.md §4.7): the strip's second row, dim; in the
    // written view of a following take its first, the song's second, and the
    // shading, the spelling and the key button read the take's.
    state_.otherChords.clear();
    state_.rowLabel.clear();
    state_.otherLabel.clear();
    state_.chordsEnd.reset();
    state_.otherEnd.reset();
    if (!state_.clip && !take->context.empty()) {
        std::vector<RollState::ChordMark> takeChords;
        std::vector<RollState::KeySpan> takeKeys;
        takeContextMarks(*take, state_.itemPosition, -64.0, state_.itemLength, takeChords,
                         takeKeys);
        if (state_.following && state_.written) {
            state_.otherChords = std::move(state_.chords);
            state_.chords = std::move(takeChords);
            state_.keys = std::move(takeKeys);
            state_.rowLabel = "take";
            state_.otherLabel = "song";
            state_.chordsEnd = state_.itemLength;
        } else {
            state_.otherChords = std::move(takeChords);
            state_.rowLabel = "song";
            state_.otherLabel = "take";
            state_.otherEnd = state_.itemLength;
        }
    }
    refreshKeyButton();
    if (bars_) {
        const float h = static_cast<BarStrip*>(bars_)->wanted();
        if (bars_->layout.height.value != h) {
            bars_->layout.height = ui::SizeRule::fixed(h);
            root_.relayout();
            root_.damageAll();
        }
    }
    projectGeneration_ = app_.projectGeneration();
    version_ = app_.head().version;
    if (pressureLane_) static_cast<PressureLane*>(pressureLane_)->refresh(true);
    refreshScores();
    if (title_) {
        // The track, then the item or clip as the arrangement names it;
        // an unnamed one by views::objectName's words, which say its track.
        const model::Session& head = app_.head();
        std::string name;
        if (const auto id = model::Id::parse(state_.item)) name = views::objectName(head, *id);
        if (owner->clip) {
            name = owner->clip->name.empty() ? name + " · clip"
                                             : views::objectName(head, owner->track) + " — " +
                                                   owner->clip->name + " · clip";
        }
        if (auto id = model::Id::parse(state_.item))
            if (const model::Item* it = head.items.find(*id)) {
                const std::string label = views::Lanes::itemLabel(head, *it);
                const auto track = views::objectName(head, it->track);
                if (!label.empty()) name = label == track ? label : track + " — " + label;
            }
        titleName_ = std::move(name);
        titleShared_ = source->pooled;
        titleDetails_ =
            std::to_string(state_.notes.size()) + (state_.notes.size() == 1 ? " note" : " notes");
        if (r->find("poly_pressure_count")) titleDetails_ += " · Finger pressure";
        // A following take says how: "follows D major → E minor" (its own key
        // at the item's start, the song's there), or "written in D major".
        if (state_.following) {
            const model::ContextPoint* own = model::contextKeyPointAt(
                take->context, model::contextBeatOf(*take, take->startOffset));
            const std::string written = own ? model::keyWords(*own) : "no key";
            if (state_.written) {
                titleDetails_ += " · written in " + written;
            } else {
                const auto songId = model::keyPointAt(app_.head(), state_.itemPosition);
                const model::ContextPoint* song =
                    songId ? app_.head().context.find(*songId) : nullptr;
                titleDetails_ += " · follows " + written + " " + std::string(views::kFollowMark) +
                                 " " + (song ? model::keyWords(*song) : std::string("no key"));
            }
        }
        // Named when one key holds over every such note: "3 outside A minor".
        // The notes as the view draws them (a following take's sounding ones).
        std::size_t outside = 0;
        std::optional<harmony::Key> which;
        bool one = true;
        for (std::size_t i = 0; i < state_.notes.size(); ++i) {
            RollNote n = state_.notes[i];
            n.pitch = state_.drawnPitch(i, n);
            if (!state_.outsideKey(n)) continue;
            const auto key = state_.keyAt(state_.itemPosition + n.start);
            one = one && (!which || which == key);
            which = key;
            ++outside;
        }
        if (outside > 0) {
            std::string scale(harmony::scaleName(which->scale));
            std::replace(scale.begin(), scale.end(), '_', ' ');
            titleDetails_ += " · " + std::to_string(outside) + " outside " +
                             (one ? harmony::printPitchClass(which->tonic) + " " + scale
                                  : std::string("the key"));
        }
        refreshTitle();
    }
    repaint();
    return {};
}

// An audio clip (gui.md §4.7, mock 93): its active take's waveform in
// seconds of played time from the clip's start, the clip's end marked, the
// key button its one key point; no notes, chords, grid or notation.
Status MidiEditor::reloadAudio() {
    const model::Session& head = app_.head();
    const auto owner = midiOwner(head, state_.item);
    if (!owner || !owner->audio || !owner->clip) return Error("gui.midi", "no audio", "/item");
    state_.cancelGesture();
    state_.audio = true;
    state_.clip = true;
    state_.itemPosition = 0;
    state_.itemLength = owner->clip->length;  // seconds: an audio clip's unit
    state_.notes.clear();
    state_.selected.clear();
    state_.cc.clear();
    state_.barLines.clear();
    state_.keys.clear();
    state_.chords.clear();
    state_.keyMarks.clear();
    state_.contextShift = 0;
    state_.contextEnd = 0;
    state_.degrees = false;
    if (keyButton_) keyButton_->setOn(false);
    RollState::Wave wave;
    wave.take = *owner->take;
    wave.hash = owner->audio->hash;
    const std::filesystem::path path(owner->audio->path);
    wave.path = path.is_absolute() ? path : app_.mediaDir() / path;
    wave.gain =
        static_cast<float>(std::pow(10.0, (owner->clip->gainDb + owner->take->gainDb) / 20));
    wave.loop = owner->clip->loop.on;
    wave.label = owner->take->name;
    if (wave.label.empty()) {
        const auto& takes = owner->clip->takes;
        const auto at = std::find(takes.begin(), takes.end(), *owner->clip->activeTake);
        wave.label = "Take " + std::to_string(at - takes.begin() + 1);
    }
    state_.wave = std::move(wave);
    collectEnvLanes(*owner);  // in seconds, the clip's unit
    refreshEnvLanes();
    applyMode();
    refreshKeyButton();
    if (bars_ && bars_->layout.height.value != static_cast<BarStrip*>(bars_)->wanted()) {
        bars_->layout.height = ui::SizeRule::fixed(static_cast<BarStrip*>(bars_)->wanted());
        root_.relayout();
    }
    projectGeneration_ = app_.projectGeneration();
    version_ = head.version;
    refreshScores();
    if (title_) {
        char seconds[32];
        std::snprintf(seconds, sizeof seconds, "%.2f s", owner->clip->length);
        // An unnamed clip by views::objectName's words, which say its track.
        const auto clipId = model::Id::parse(state_.item);
        const std::string clipName =
            owner->clip->name.empty() && clipId
                ? views::objectName(head, *clipId)
                : views::objectName(head, owner->track) + " \u2014 " + owner->clip->name;
        titleName_ = clipName;
        titleShared_ = false;
        titleDetails_ = std::string("clip · ") + seconds;
        refreshTitle();
    }
    root_.damageAll();
    return {};
}

void MidiEditor::peaksReady() {
    if (state_.audio && roll_) roll_->invalidate();
}

void MidiEditor::refreshScores() {
    if (!scores_) return;
    bool show = false;
    const auto item = model::Id::parse(state_.item);
    if (item && item->kind == model::Kind::Item && actions_.registry().find("ui.music.update")) {
        const auto readers = engine::music_code::readers(app_.head(), *item);
        if (readers.total) {
            const auto count =
                std::to_string(readers.total) + (readers.total == 1 ? " score" : " scores");
            scores_->setText(count + "…");
            scores_->setTextColor(readers.changed || !readers.available ? "accent" : "");
            scores_->hint.name =
                !readers.available
                    ? "The scores cannot read this MIDI item. Check its length and contents."
                : readers.changed ? std::to_string(readers.changed) +
                                        (readers.changed == 1 ? " score uses" : " scores use") +
                                        " an earlier performance. Choose which to update."
                                  : "Show the scores that use this MIDI performance";
            show = true;
        }
    }
    if (scores_->visible != show) {
        scores_->visible = show;
        root_.relayout();
    }
}

void MidiEditor::refreshTitle() {
    if (!title_) return;
    snap_->primary = state_.snap;
    snap_->invalidate();
    const auto snapSuffix = state_.snap ? "" : " · snap off";
    if (state_.audio) {
        title_->describe(titleName_, titleDetails_ + snapSuffix, false);
        return;
    }
    const double g = state_.grid;
    std::string grid = g >= 1                         ? "1/4"
                       : g >= 0.5                     ? "1/8"
                       : std::abs(g - 1.0 / 3) < 1e-9 ? "1/8T"
                       : g >= 0.25                    ? "1/16"
                                                      : "1/32";
    for (auto* button : grids_) {
        button->primary = button->valueText() == grid;
        button->invalidate();
    }
    title_->describe(titleName_, titleDetails_ + " · grid " + grid + snapSuffix, titleShared_);
}

const std::vector<std::string>& MidiEditor::otherChordLabels() const {
    static const std::vector<std::string> none;
    return bars_ ? static_cast<const BarStrip*>(bars_)->otherLabels_ : none;
}

void MidiEditor::refuse(const std::string& message) {
    if (actions_.onError) actions_.onError(message);
}

void MidiEditor::notice(const std::string& message) {
    if (actions_.onNotice) actions_.onNotice(message);
}

std::uint64_t MidiEditor::beginGesture() {
    follow({});
    gestureGeneration_ = app_.projectGeneration();
    return app_.head().version;
}

Status MidiEditor::edit(json::Value ops, std::optional<std::uint64_t> expectedVersion) {
    if (state_.audio)  // an audio clip has no notes; the note actions do nothing
        return Error("gui.midi.audio", "an audio clip has no notes", "/item",
                     "open a MIDI item or clip to edit notes");
    if (expectedVersion && (*expectedVersion != app_.head().version ||
                            gestureGeneration_ != app_.projectGeneration())) {
        follow({});
        return Error("gui.midi.stale", "the MIDI item changed during the gesture", "/item",
                     "start the gesture again against the current item");
    }
    auto args = json::Value::object({{"item", state_.item}, {"ops", std::move(ops)}});
    auto r = dispatcher_.execute({"midi.edit", std::move(args), kOrigin});
    if (!r) {
        if (actions_.onError) actions_.onError("MIDI: " + r.error().message);
        return std::move(r).error();
    }
    SUPPLE_TRY(reload());
    if (const auto* count = r->find("merged"); count && count->asInt() > 0)
        notice("Identical notes combined · " + std::to_string(count->asInt()) + " fewer");
    state_.selected.clear();
    for (const json::Value& i : (*r)["notes"].asArray())
        if (i.asInt() >= 0 && static_cast<std::size_t>(i.asInt()) < state_.notes.size())
            state_.selected.insert(static_cast<std::size_t>(i.asInt()));
    if (!text_ || !text_->focused()) reloadText();
    return {};
}

void MidiEditor::repaint() {
    for (ui::Node* node : {roll_, bars_, keys_, velocity_, turnLane_, ccLane_})
        if (node) node->invalidate();
    if (pressureLane_ && pressureLane_->visible) pressureLane_->invalidate();
    repaintLanes();
}

void MidiEditor::repaintLanes() {
    if (envColumn_)
        for (const auto& lane : envColumn_->children()) lane->invalidate();
}

void MidiEditor::refreshKeyButton() {
    if (!keyButton_) return;
    const model::Session& head = app_.head();
    // An item's key at its start; a clip's own at its start (ADR-0098); a
    // following take's own in the written view (gui.md §4.7).
    const model::ContextPoint* point = nullptr;
    const auto owner =
        state_.clip || state_.following ? midiOwner(head, state_.item) : std::optional<MidiOwner>{};
    if (owner && owner->clip) {
        point = model::keyPointAt(*owner->clip, 0.0);
    } else if (owner && owner->take && state_.following && state_.written) {
        point = model::contextKeyPointAt(
            owner->take->context, model::contextBeatOf(*owner->take, owner->take->startOffset));
    } else if (const auto id = model::keyPointAt(head, state_.itemPosition)) {
        point = head.context.find(*id);
    }
    const bool known = point && model::parseKey(*point);
    std::string text = point ? model::keyWords(*point) : "No key";
    // An audio clip's button sets its key (it has no degrees), with or
    // without one. On a following take degrees count in the take's own key
    // (midi.edit reads it, X4d); the sounding view picks the step that
    // sounds nearest the pointer.
    keyButton_->enabled = known || state_.audio;
    if (!known && state_.degrees) {  // nothing to count degrees in
        state_.degrees = false;
        keyButton_->setOn(false);
        // midi.edit refuses degrees on a clip without a key (midi.no_key).
        if (state_.clip && actions_.onError)
            actions_.onError(
                "MIDI: degree mode is off: the clip has no key; give it a "
                "context with a key at its start");
    }
    if (text == keyText_) return;
    keyText_ = text;
    keyButton_->setText(std::move(text));
    root_.relayout();
}

bool MidiEditor::autoScrolling() const {
    return roll_ && static_cast<const Roll*>(roll_)->autoScrolling();
}

bool MidiEditor::autoScroll(double seconds) {
    return roll_ && static_cast<Roll*>(roll_)->autoScroll(seconds);
}

void MidiEditor::sync(std::chrono::steady_clock::time_point now) {
    if (!isOpen()) return;
    // A drag held at the roll's edge scrolls by the time since the last pass
    // (capped, so a stalled frame is not a jump).
    if (autoScrolling()) {
        const double seconds = edgeClock_.step(now);
        if (autoScroll(seconds) || seconds == 0) root_.requestAnimationFrame();
    } else {
        edgeClock_.reset();
    }
    follow(now);
    if (pressureLane_ && pressureLane_->visible)
        static_cast<PressureLane*>(pressureLane_)->refresh();
    syncHearing();
    pollWords();
}

// The editor follows the window, the session, the text's pending compile and
// the playhead. A gesture calls it too, to start from the session as it is:
// with no time, since it is not a pass, and the pause after typing is not
// counted there.
void MidiEditor::follow(std::optional<std::chrono::steady_clock::time_point> pass) {
    if (!isOpen()) return;
    applyHeight();  // a smaller window or a taller neighbour shrinks the panel
    if (playhead_ && roll_) static_cast<RollPlayhead*>(playhead_)->place(roll_->bounds());
    const bool replaced = app_.projectGeneration() != projectGeneration_;
    if (replaced || app_.head().version != version_) {
        if (replaced) {
            textDirty_ = false;
            compilePending_ = false;
            root_.releaseWithin(panel_);
        }
        // The item went away (undo, delete): close; otherwise reload both views.
        const auto owner = midiOwner(app_.head(), state_.item);
        if (!owner) {
            close();
            return;
        }
        // The selected notes are indices: they hold as long as the take is the
        // same one and its notes are as they were, whatever else changed.
        bool sameNotes = false;
        if (!replaced && owner->source && !state_.selected.empty()) {
            const auto* previous = app_.versions().version(version_);
            const auto was = previous && previous->session
                                 ? midiOwner(*previous->session, state_.item)
                                 : std::nullopt;
            sameNotes = was && was->source && was->takeId == owner->takeId &&
                        was->source->sequence.notes == owner->source->sequence.notes;
        }
        if (!sameNotes) state_.selected.clear();
        if (!reload()) {
            close();
            return;
        }
        if (replaced || !text_ || !text_->focused() || !textDirty_ || state_.turnedNotes ||
            turnDraft_)
            reloadText();
    } else if (!state_.audio && loadVersion_ != app_.loadOverridesVersion()) {
        // A plug-in may now block or accept these notes. Their indices and
        // the notation draft are unchanged by a loading preference.
        if (!reload()) {
            close();
            return;
        }
    }
    // The pause after typing is counted in the passes' time, from the first
    // pass after the last keystroke (in the app, the pass that keystroke woke).
    if (compilePending_ && pass) {
        if (!typedAt_) {
            typedAt_ = *pass;
        } else if (*pass - *typedAt_ >= kCompileDelay) {
            compilePending_ = false;  // a failed compile waits for the next edit
            compileText(true);
        }
    }
    if (eventList_ && listPane_ && listPane_->visible) eventList_->sync();
    const double playheadBefore = state_.playheadBeat;
    if (state_.clip) {  // a clip's playhead: where the launcher plays it
        double beat = -1;
        const auto id = model::Id::parse(state_.item);
        for (const auto& t : app_.launchState())
            if (id && t.clip == *id && t.plays == engine::TrackLaunch::Plays::Clip && t.position)
                beat = *t.position;
        if (beat != state_.playheadBeat) {
            state_.playheadBeat = beat;
            root_.requestAnimationFrame();
        }
    } else if (auto t = app_.transport().state()) {
        const double beat = t->playing ? t->beat : -1;
        if (beat != state_.playheadBeat) {
            state_.playheadBeat = beat;
            root_.requestAnimationFrame();
        }
    }
    // The clip-time lanes' live values (ADR-0096 M5): redrawn when the
    // offsets or the playhead under them move, and once more as they stop.
    if (live_ && !state_.envLanes.empty()) {
        const bool moved = state_.playheadBeat != playheadBefore && !live_->empty();
        if (*live_ != liveDrawn_ || moved) {
            liveDrawn_ = *live_;
            repaintLanes();
        }
    }
}

std::optional<std::chrono::steady_clock::time_point> MidiEditor::nextDeadline() const {
    if (!isOpen()) return {};
    std::optional<std::chrono::steady_clock::time_point> next;
    // Typed in since the last pass: a pass is due at once, to start the pause.
    if (compilePending_)
        next = typedAt_ ? *typedAt_ + kCompileDelay : std::chrono::steady_clock::time_point{};
    if (listening_ || hearingWords()) {
        const auto poll = std::chrono::steady_clock::now() + std::chrono::milliseconds(25);
        if (!next || poll < *next) next = poll;
    }
    return next;
}

}  // namespace supple::gui
