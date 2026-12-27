// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "midi/midi_editor.h"

#include <algorithm>
#include <cmath>
#include <set>
#include <string>
#include <utility>

#include "midi/midi_editor_internal.h"
#include "midi/midi_event_list.h"
#include "panels/panel_grip.h"
#include "panels/panel_height.h"
#include "plugins/plugin_scales.h"
#include "shell/workspace.h"
#include "supple/engine/music.h"
#include "supple/model/context.h"
#include "supple/ui/controls.h"
#include "supple/ui/scroll_view.h"
#include "supple/ui/text_area.h"
#include "supple/ui/widgets.h"
#include "supple/views/lanes.h"
#include "supple/views/launcher.h"
#include "supple/views/mouse_map.h"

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

MidiEditor::MidiEditor(ui::Root& root, AppActions& actions)
    : root_(root),
      actions_(actions),
      commands_(actions.commands()),
      app_(actions.app()),
      selected_(actions.selection()),
      scales_(std::make_unique<PluginScales>(commands_)) {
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
    buildHeader(*panel);
    auto& body = panel->emplace<EditorBody>();
    body.layout.dir = ui::Layout::Dir::Row;
    body.layout.height = ui::SizeRule::fraction();
    buildRollPane(body);
    eventList_ = std::make_unique<MidiEventList>(root_, *this, app_);
    auto listPane = eventList_->build();
    listPane_ = listPane.get();
    body.add(std::move(listPane));
    buildNotationPane(body);
    body.notation = notationPane_;

    auto overlay = std::make_unique<RollPlayhead>(state_, roll_);
    playhead_ = overlay.get();
    playheadHandle_ = root_.addOverlay(std::move(overlay));
    return panel;
}

void MidiEditor::buildHeader(ui::Node& panel) {
    auto& header = panel.emplace<EditorCommands>();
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
    buildPitchButtons(header);
    // One menu owns every lane under the roll.
    lanesButton_ = &header.emplace<ui::Button>("midi.lanes", "Lanes", [this] { openLanesMenu(); });
    auto& notation = header.emplace<ui::Button>("midi.notation.toggle", "Notation", [this] {
        showPart(notationPane_, !notationPane_->visible);
    });
    auto& events = header.emplace<ui::Button>("midi.list.toggle", "List", [this] {
        const bool list = !listPane_->visible;
        showPart(listPane_, list);
        showPart(rollPane_, !list);
        showPart(roll_, !list);
        eventList_->activate(list);
        if (!list) root_.focus(roll_);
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
}

// The buttons that say how pitches are read.
void MidiEditor::buildPitchButtons(ui::Node& header) {
    // A following take: Written shows the written pitches, the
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
}

void MidiEditor::buildRollPane(ui::Node& body) {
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
            notices().say("Cleared the passage. A plays the whole selection.");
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
    keys_ = &rollRow.emplace<Keys>(state_, *this);
    roll_ = &rollRow.emplace<Roll>(state_, *this);
    buildLanes(left.emplace<LaneView>(*bars_).content());
}

void MidiEditor::buildLanes(ui::Node& lanes) {
    velocity_ = &lanes.emplace<VelocityLane>(state_, *this, roll_);
    turnLane_ = &lanes.emplace<TurnLane>(state_, *this, roll_);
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
    // A MIDI clip's take envelopes and take FX envelopes.
    envColumn_ = &lanes.emplace<ui::Node>("midi.envlanes");
    envColumn_->layout.dir = ui::Layout::Dir::Column;
    envColumn_->layout.height = ui::SizeRule::content();
    applyLanes();
}

void MidiEditor::buildNotationPane(ui::Node& body) {
    auto& pane = body.emplace<ui::Node>("midi.notation");
    notationPane_ = &pane;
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

// Shows or hides a part of the pane; a drag in a hidden one ends.
void MidiEditor::showPart(ui::Node* part, bool shown) {
    if (!part || part->visible == shown) return;
    if (!shown) root_.releaseWithin(part);
    part->visible = shown;
    root_.relayout();
    root_.damageAll();
}

void MidiEditor::applyLanes() {
    const bool notes = state_.velocityShown && !state_.audio;
    showPart(velocity_, notes && !state_.turn);
    showPart(turnLane_, notes && state_.turn.has_value());
    showPart(ccLane_, state_.ccShown && !pressureShown_ && !state_.audio);
    showPart(pressureLane_, pressureShown_ && !state_.audio);
}

// An audio clip's pane keeps the title, the key button, Lanes, Close, the
// waveform and its clip-time lanes.
void MidiEditor::applyMode() {
    const bool audio = state_.audio;
    for (ui::Node* n : midiOnly_) showPart(n, !audio);
    if (audio != audioShown_ && notationPane_) {
        if (audio) notationWasShown_ = notationPane_->visible;
        showPart(notationPane_, !audio && notationWasShown_);
    }
    if (audio && listPane_ && listPane_->visible) {
        eventList_->activate(false);
        showPart(listPane_, false);
        showPart(rollPane_, true);
        showPart(roll_, true);
    }
    audioShown_ = audio;
    applyLanes();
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
    auto r = commands_.tryRun(std::string(name), std::move(args));
    if (!r) {
        notices().error(r.error(), what);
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

const model::Session& MidiEditor::head() const { return app_.head(); }

const views::UnipolarSource& MidiEditor::unipolarSource() const {
    static const views::UnipolarSource none;
    return unipolar_ ? *unipolar_ : none;
}

Status MidiEditor::reload() {
    const model::Session& head = app_.head();
    const auto owner = midiOwner(head, state_.item);
    auto model =
        loadRoll(head, state_.item,
                 {.ccNumber = state_.ccNumber,
                  .written = state_.written,
                  .pass = state_.pass,
                  .mediaDir = app_.mediaDir(),
                  .pluginScale = [this](const model::Envelope& e) { return (*scales_)(e); }});
    if (!model) return std::move(model).error();
    json::Value played;
    if (!model->audio) {
        auto args = json::Value::object({{"item", state_.item}, {"knobs", true}});
        auto r = commands_.tryRun("midi.notes", std::move(args));
        if (!r) return std::move(r).error();
        played = std::move(*r);
    }
    // A reload replaces note indices and CC data: an old preview cannot be
    // committed against the new sequence.
    state_.cancelGesture();
    const bool same = laneOwner_ == state_.item && projectGeneration_ == app_.projectGeneration();
    placeTurnHandles(same ? state_.notes : std::vector<RollNote>{}, model->notes);
    static_cast<RollModel&>(state_) = std::move(*model);
    std::erase_if(state_.selected, [&](std::size_t i) { return i >= state_.notes.size(); });
    if (state_.audio) {
        state_.degrees = false;
        if (keyButton_) keyButton_->setOn(false);
    } else {
        if (turnLane_) static_cast<TurnLane*>(turnLane_)->forgetClick();
        collectKnobs(played);
    }
    projectGeneration_ = app_.projectGeneration();
    version_ = head.version;
    readItem_ = state_.item;
    readTake_ = owner->takeId;
    applyMode();
    refreshEnvLanes();
    refreshFollowCells();
    refreshKeyButton();
    refreshScores();
    if (pressureLane_) static_cast<PressureLane*>(pressureLane_)->refresh(true);
    if (bars_) {
        const auto height = ui::SizeRule::fixed(static_cast<BarStrip*>(bars_)->wanted());
        if (bars_->layout.height.value != height.value) {
            bars_->layout.height = height;
            root_.relayout();
            root_.damageAll();
        }
    }
    titleName_ = rollTitle(head, *owner);
    titleDetails_ = rollDetails(head, *owner, state_);
    titleShared_ = owner->source && owner->source->pooled;
    refreshTitle();
    repaint();
    return {};
}

// The header's Written and Pass cells, only while they apply, and the
// notation's title: the text is the take's written notes, said while the roll
// may show others.
void MidiEditor::refreshFollowCells() {
    showPart(writtenButton_, state_.following);
    if (writtenButton_) writtenButton_->setOn(state_.written);
    showPart(passButton_, state_.following && state_.passesDiffer);
    const std::string pass =
        "Pass " + std::to_string(state_.pass + 1) + " of " + std::to_string(state_.passes);
    if (passButton_ && passButton_->valueText() != pass) {
        passButton_->setText(pass);
        root_.relayout();
    }
    const std::string title = state_.following ? "Notation \u00b7 written" : "Notation";
    if (notationTitle_ && notationTitle_->text() != title) notationTitle_->setText(title);
}

void MidiEditor::peaksReady() {
    if (state_.audio && roll_) roll_->invalidate();
}

void MidiEditor::refreshScores() {
    if (!scores_) return;
    bool show = false;
    const auto item = model::Id::parse(state_.item);
    if (item && item->kind == model::Kind::Item) {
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
    auto r = commands_.tryRun("midi.edit", std::move(args));
    if (!r) {
        notices().error(r.error(), "MIDI");
        return std::move(r).error();
    }
    SUPPLE_TRY(reload());
    if (const auto* count = r->find("merged"); count && count->asInt() > 0)
        notices().say("Identical notes combined · " + std::to_string(count->asInt()) + " fewer");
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
    // following take's own in the written view.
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
    // without one. On a following take degrees count in the take's own key,
    // which midi.edit reads; the sounding view picks the step that sounds
    // nearest the pointer.
    keyButton_->enabled = known || state_.audio;
    if (!known && state_.degrees) {  // nothing to count degrees in
        state_.degrees = false;
        keyButton_->setOn(false);
        // midi.edit refuses degrees on a clip without a key (midi.no_key).
        if (state_.clip)
            notices().error(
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

// The item under its new name, before anything reads or writes one: what is being typed goes on
// and is written to it.
void MidiEditor::idsMoved(const NotedIds& ids) {
    const auto renamed = [&](std::string& item) {
        const auto id = model::Id::parse(item);
        const auto now = id ? ids.now(*id) : std::nullopt;
        item = now ? now->str() : std::string();
    };
    renamed(lastItem_);
    ids.follow(readTake_);
    ids.follow(state_.envSelLane);
    ids.follow(state_.envLastLane);
    if (!isOpen()) return;
    const bool lane = laneOwner_ == state_.item;
    const std::string before = state_.item;
    renamed(state_.item);
    if (state_.item.empty()) {
        // What was typed is about notes that this branch hasn't got.
        textDirty_ = compilePending_ = false;
        state_.item = before;
        return close();
    }
    if (lane) laneOwner_ = state_.item;
    if (eventList_) eventList_->follow(before, state_.item);
    if (panel_) root_.cancelWithin(panel_);
}

std::function<bool()> MidiEditor::sameItem() const {
    return [this, id = model::Id::parse(state_.item), now = noteIds(app_)] {
        const auto here = id ? now(*id) : std::nullopt;
        return here && here->str() == state_.item;
    };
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
    commands_.heldIds().check();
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
                                 ? midiOwner(*previous->session, readItem_)
                                 : std::nullopt;
            sameNotes = was && was->source && readTake_ == owner->takeId &&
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
    } else if (!state_.audio && loadVersion_ != app_.plugins().overridesVersion()) {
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
    // The clip-time lanes' live values (ADR-0096): redrawn when the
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
