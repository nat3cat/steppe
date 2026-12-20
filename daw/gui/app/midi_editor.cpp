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
#include "supple/views/item_body.h"
#include "supple/views/lanes.h"
#include "supple/views/launcher.h"
#include "supple/views/mouse_map.h"
#include "supple/views/object_name.h"

namespace supple::gui {

using namespace midi_editor_detail;

namespace {

const cmd::Origin kOrigin{cmd::Origin::Type::Ui, "gui", {}};
constexpr auto kCompileDelay = std::chrono::milliseconds(300);
constexpr float kGripHeight = 6;  // the top border that resizes the panel
// The controllers the Lanes menu offers: mod wheel, volume, pan, expression,
// sustain.
constexpr std::pair<int, const char*> kCcs[] = {
    {1, "mod"}, {7, "volume"}, {10, "pan"}, {11, "expression"}, {64, "sustain"}};

const char* shapeName(model::PointShape shape) {
    switch (shape) {
        case model::PointShape::Linear:
            return "linear";
        case model::PointShape::Square:
            return "square";
        case model::PointShape::Slow:
            return "slow";
        case model::PointShape::FastStart:
            return "fast_start";
        case model::PointShape::FastEnd:
            return "fast_end";
        case model::PointShape::Bezier:
            return "bezier";
    }
    return "linear";
}

}  // namespace

// The widgets' shared helpers, declared in midi_editor_internal.h.
namespace midi_editor_detail {
double timeStep(double pixelsPerSecond, double room) {
    for (double step : {0.01, 0.02, 0.05, 0.1, 0.2, 0.5, 1.0, 2.0, 5.0, 10.0, 15.0, 30.0, 60.0,
                        120.0, 300.0, 600.0})
        if (step * pixelsPerSecond >= room) return step;
    return 1200.0;
}
std::string timeLabel(double seconds, double step) {
    const double s = std::max(0.0, seconds);
    const int minutes = static_cast<int>(s / 60);
    char text[32];
    std::snprintf(text, sizeof text, step < 0.1 ? "%d:%05.2f" : "%d:%04.1f", minutes,
                  s - minutes * 60.0);
    return text;
}

ui::Color velocityColor(const ui::Theme& t, const RollState& s, int velocity, bool selected) {
    const ui::Color base = selected ? t.color("focus") : s.color ? s.color(t) : t.color("accent");
    const ui::Color ground = t.color("ground");
    const float k = 0.45f + 0.55f * static_cast<float>(velocity) / 127.0f;
    return {ground.r + (base.r - ground.r) * k, ground.g + (base.g - ground.g) * k,
            ground.b + (base.b - ground.b) * k, 1};
}

}  // namespace midi_editor_detail

std::optional<harmony::Key> RollState::keyAt(double projectBeat) const {
    std::optional<harmony::Key> key;
    for (const KeySpan& k : keys) {
        if (k.beat > projectBeat) break;
        key = k.key;
    }
    return key;
}

bool RollState::outsideKey(const RollNote& note) const {
    if (note.channel == 10) return false;  // General MIDI drums
    const auto key = keyAt(itemPosition + note.start);
    if (!key) return false;
    const int pc = ((note.pitch % 12) + 12) % 12;
    const std::vector<int> classes = harmony::keyPitchClasses(*key);
    return std::find(classes.begin(), classes.end(), pc) == classes.end();
}

std::optional<int> RollState::soundingPitch(std::size_t i, const RollNote& n) const {
    if (!following || i >= sounds.size() || i >= notes.size() || sounds[i].pitch < 0)
        return std::nullopt;
    const RollNote& stored = notes[i];
    if (n.pitch == stored.pitch && n.start == stored.start && n.channel == stored.channel)
        return sounds[i].pitch;
    // A preview: the note as it would be, at the place it would start (the start rule).
    if (!soundsAt) return std::nullopt;
    return soundsAt(n.pitch, n.channel, itemPosition + n.start + sounds[i].shift);
}

std::optional<harmony::Key> RollState::degreeKeyAt(std::size_t i, double projectBeat) const {
    if (!following || !writtenKeyAt) return keyAt(projectBeat);
    const double shift = i < sounds.size() && sounds[i].pitch >= 0 ? sounds[i].shift : passShift;
    return writtenKeyAt(projectBeat + shift);
}

harmony::Place RollState::heardPlace(double rollBeat, double shift) const {
    return songPlace ? songPlace(itemPosition + rollBeat + shift) : harmony::Place{};
}

harmony::Place RollState::namePlace(std::size_t i, const RollNote& n) const {
    if (soundingView()) return heardPlace(n.start, i < sounds.size() ? sounds[i].shift : passShift);
    return writtenPlace ? writtenPlace(n.start) : harmony::Place{};
}

int RollState::drawnPitch(std::size_t i, const RollNote& n) const {
    if (!soundingView()) return n.pitch;
    return soundingPitch(i, n).value_or(n.pitch);
}

bool RollState::outsideItem(std::size_t i, const RollNote& n) const {
    if (following && i < sounds.size() && sounds[i].pitch >= 0) return !sounds[i].heard;
    constexpr double kSlack = 1e-9;
    return n.start + n.length <= kSlack || n.start >= itemLength - kSlack;
}

std::string RollState::heldTakeChord(double beat) const {
    std::string out = "r";
    for (const ChordMark& m : rowLabel == "take" ? chords : otherChords) {
        if (m.keyOnly || std::abs(m.beat - beat) >= 1e-6) continue;
        std::string chord = m.text.substr(std::min(m.keyPrefix, m.text.size()));
        if (!chord.empty()) out = std::move(chord);
    }
    return out;
}

std::optional<int> RollState::outlinePitch(std::size_t i, const RollNote& n) const {
    // A note not heard has no outline (gui.md §4.7): it is drawn dim instead.
    if (i < sounds.size() && !sounds[i].heard) return std::nullopt;
    const auto heard = soundingPitch(i, n);
    if (!heard || *heard == n.pitch) return std::nullopt;
    return soundingView() ? n.pitch : *heard;
}

double RollState::audioGrid() const { return timeStep(pixelsPerBeat, 20); }

double RollState::snapBeat(double itemBeat) const {
    // An audio clip's axis is seconds: its grid is in seconds, set by the
    // zoom (audioGrid), not the project's beats.
    if (snap && audio) return std::round(itemBeat / audioGrid()) * audioGrid();
    if (!snap || grid <= 0) return itemBeat;
    const double project = itemPosition + itemBeat;
    return std::round(project / grid) * grid - itemPosition;
}

// ----------------------------------------------------------------- MidiEditor

double rollFrameShift(const MidiOwner& owner) {
    if (!owner.item || !owner.item->loop || !owner.take || !owner.source) return 0;
    const auto& seq = owner.source->sequence;
    if (seq.ppq <= 0 || seq.length <= 0) return 0;
    const double rate = owner.take->playrate > 0 ? owner.take->playrate : 1.0;
    const double cycle = static_cast<double>(seq.length) / seq.ppq;
    const model::SourceBeatMapping mapping{owner.take->startOffset, rate, cycle};
    return (owner.take->startOffset - mapping.sourceOffset(true)) / rate;
}

std::optional<MidiOwner> midiOwner(const model::Session& s, const std::string& text) {
    const auto id = model::Id::parse(text);
    if (!id) return std::nullopt;
    MidiOwner o;
    std::optional<model::Id> take;
    if (const model::Item* item = s.items.find(*id)) {
        o.item = item;
        o.track = item->track;
        take = item->activeTake;
    } else if (const model::Clip* clip = s.clips.find(*id)) {
        o.clip = clip;
        o.track = clip->track;
        take = clip->activeTake;
    } else {
        return std::nullopt;
    }
    o.take = take ? s.takes.find(*take) : nullptr;
    o.source = o.take && o.take->source ? s.midi.find(*o.take->source) : nullptr;
    // An audio clip opens too (its waveform and lanes); an audio item does
    // not: its take is edited on the timeline.
    if (!o.source && o.clip && o.take && o.take->source) o.audio = s.media.find(*o.take->source);
    if (!o.source && !o.audio) return std::nullopt;
    return o;
}

MidiEditor::MidiEditor(ui::Root& root, AppActions& actions, cmd::Dispatcher& dispatcher,
                       engine::EngineApp& app, UiState& ui)
    : root_(root),
      actions_(actions),
      dispatcher_(dispatcher),
      app_(app),
      ui_(ui),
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
                          for (const std::string& it : ui_.selectedItems)
                              if (open(it)) return {};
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
        if (ui_.clipsFocused)  // a launcher cell was clicked last
            for (const std::string& c : ui_.selectedClips) {
                candidates.push_back(c);
                picked.insert(c);
            }
        for (const std::string& it : ui_.selectedItems) candidates.push_back(it);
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
    grip.height = [this] { return panel_->bounds().h; };
    grip.resize = [this](float h) { setHeight(h); };
    grip.reset = [this] { setHeight(kDefaultHeight); };
    auto& header = panel->emplace<EditorCommands>();
    title_ = &header.emplace<EditorTitle>(state_);
    scores_ = &header.emplace<ui::Button>("midi.scores", "Scores…", [this] {
        if (state_.clip || app_.projectGeneration() != projectGeneration_) return;
        if (const auto* action = actions_.registry().find("ui.music.update")) {
            auto status = actions_.run(*action, json::Value::object({{"item", state_.item}}));
            if (!status && actions_.onError) actions_.onError(status.error().message);
        }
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
    dismiss.quiet = dismiss.iconOnly = true;
    dismiss.icon = ui::Icon::Close;
    dismiss.hint = {"Close editor", {}};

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
    auto repaint = [this] {
        if (roll_) roll_->invalidate();
        if (bars_) bars_->invalidate();
        if (keys_) keys_->invalidate();
        if (velocity_) velocity_->invalidate();
        if (turnLane_) turnLane_->invalidate();
        if (pressureLane_ && pressureLane_->visible) pressureLane_->invalidate();
        if (ccLane_) ccLane_->invalidate();
        if (envColumn_)
            for (const auto& lane : envColumn_->children()) lane->invalidate();
    };
    roll.repaintAll = repaint;
    vel.repaintAll = repaint;
    turn.repaintAll = repaint;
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
    state_.ccDraft.clear();
    state_.ccErasing = false;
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

void MidiEditor::openLanesMenu() {
    std::vector<ui::MenuItem> items;
    auto add = [&](std::string label, bool checked, std::function<void()> run) {
        ui::MenuItem m;
        m.label = std::move(label);
        m.checked = checked;
        m.run = std::move(run);
        items.push_back(std::move(m));
    };
    // An audio clip has no notes: no velocity or CC lane.
    if (!state_.audio)
        add("Velocity", state_.velocityShown && !state_.turn, [this] {
            if (state_.turn) return pickLane(nullptr);
            state_.velocityShown = !state_.velocityShown;
            applyLanes();
        });
    if (!state_.audio && !state_.knobs.empty()) {
        add("Turn a knob…", state_.velocityShown && state_.turn.has_value(), [this] {
            const auto b = lanesButton_->bounds();
            openTurnMenu({b.x, b.bottom()});
        });
        if (state_.turn && state_.velocityShown)
            add("Hide turns", false, [this] {
                state_.velocityShown = false;
                applyLanes();
            });
    }
    if (!state_.audio && (!wordLayers_.empty() || !wordPathIssue_.empty())) {
        add("Try a word…", false, [this] { openWords(); });
        items.back().enabled = !state_.selected.empty();
    }
    // The CC lane shows one controller: picking another switches it, picking
    // the shown one hides the lane.
    for (const auto& [number, name] : kCcs) {
        if (state_.audio) break;
        const int n = number;
        add("CC " + std::to_string(n) + " " + name,
            !pressureShown_ && state_.ccShown && state_.ccNumber == n, [this, n] {
                if (!pressureShown_ && state_.ccShown && state_.ccNumber == n) {
                    state_.ccShown = false;
                } else {
                    pressureShown_ = false;
                    state_.ccShown = true;
                    state_.ccNumber = n;
                    if (isOpen()) (void)reload();
                }
                applyLanes();
            });
    }
    if (!state_.audio)
        add("Finger pressure", pressureShown_, [this] { pressureLane(!pressureShown_); });
    // A MIDI clip's take envelopes and its take FX's parameters, in clip time.
    const auto owner = isOpen() ? midiOwner(app_.head(), state_.item) : std::nullopt;
    const ui::Rect b = lanesButton_ ? lanesButton_->bounds() : ui::Rect{};
    if (owner && owner->clip && owner->clip->activeTake) {
        const model::Session& head = app_.head();
        const model::Id take = *owner->clip->activeTake;
        auto shown = [&](const model::EnvTarget& target) {
            for (const auto& e : head.envelopes)
                if (e.value->target == target) return e.value->visible;
            return false;
        };
        // A MIDI take's envelope shapes what an instrument in its take FX
        // plays (env.take_midi otherwise); an audio take's shapes its audio.
        bool instrument = owner->audio != nullptr;
        for (model::Id fx : owner->take->chain)
            if (const model::FxInstance* f = head.fx.find(fx))
                if (auto info = app_.findPlugin(f->plugin.id)) instrument |= info->instrument;
        ui::MenuItem rule;
        rule.separator = true;
        if (!items.empty()) items.push_back(rule);
        for (const auto& [param, label] :
             {std::pair{"volume", "Take volume"}, {"pan", "Take pan"}, {"mute", "Take mute"}}) {
            const model::EnvTarget target{take, param};
            const bool on = shown(target);
            add(label, on, [this, target, on] { (void)showEnvelope(target, !on); });
            items.back().enabled = instrument;
        }
        if (!instrument) {
            ui::MenuItem why;
            why.label = "Take envelopes need an instrument in Take FX";
            why.enabled = false;
            items.push_back(why);
        }
        for (model::Id fx : owner->take->chain) {
            const model::FxInstance* f = head.fx.find(fx);
            if (!f) continue;
            const std::string effect = f->label.empty() ? f->plugin.name : f->label;
            items.push_back(rule);
            // Its envelopes, then the whole parameter list.
            for (const auto& e : head.envelopes) {
                if (e.value->target.object != fx) continue;
                const auto scale = (*scales_)(*e.value);
                const std::string name = scale && scale->param && !scale->param->name.empty()
                                             ? scale->param->name
                                             : e.value->target.param;
                const model::EnvTarget target = e.value->target;
                const bool on = e.value->visible;
                add(effect + " \u00b7 " + name, on,
                    [this, target, on] { (void)showEnvelope(target, !on); });
            }
            // A parameter a route shows without an envelope (ADR-0096 M5).
            for (const RollEnvLane& l : state_.envLanes) {
                if (!l.modOnly || l.target.object != fx) continue;
                const model::EnvTarget target = l.target;
                const std::string name = l.scale.param && !l.scale.param->name.empty()
                                             ? l.scale.param->name
                                             : l.target.param;
                add(effect + " \u00b7 " + name, true,
                    [this, target] { (void)showEnvelope(target, false); });
            }
            const ui::Point at{b.x, b.bottom()};
            add(effect + ": parameters\u2026", false, [this, fx, at] { openFxParamsMenu(fx, at); });
        }
    }
    root_.openPopup(
        ui::makeMenu("midi.lanes.menu", std::move(items), [this] { root_.closePopup(); }),
        ui::Rect{b.x, b.bottom(), 0, 0}, ui::Placement::Below);
}

void MidiEditor::openFxParamsMenu(model::Id fx, ui::Point at) {
    auto args = json::Value::object({{"fx", fx.str()}, {"full", true}});
    auto described = dispatcher_.execute({"fx.describe", std::move(args), kOrigin});
    if (!described) {
        if (actions_.onError) actions_.onError("Lanes: " + described.error().message);
        return;
    }
    const model::Session& head = app_.head();
    std::vector<ui::MenuItem> items;
    if (const json::Value* ps = described->find("params"); ps && ps->isObject())
        for (const auto& m : ps->asObject()) {
            auto d = params::fromDescription(m.key, m.value);
            if (!d || ((*d)->spec.flags & (params::kReadonly | params::kHidden))) continue;
            const model::EnvTarget target{fx, m.key};
            const bool on = laneShown(head, target);  // an envelope's or a route's lane
            ui::MenuItem item;
            item.label = (*d)->name.empty() ? m.key : (*d)->name;
            item.checked = on;
            item.run = [this, target, on] { (void)showEnvelope(target, !on); };
            items.push_back(std::move(item));
        }
    if (items.empty()) {
        ui::MenuItem none;
        none.label = "No described parameters";
        none.enabled = false;
        items.push_back(std::move(none));
    }
    root_.openPopup(
        ui::makeMenu("midi.lanes.params", std::move(items), [this] { root_.closePopup(); }),
        ui::Rect{at.x, at.y, 0, 0}, ui::Placement::Below);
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

Status MidiEditor::setEnvPoints(model::Id env, const std::vector<model::EnvPoint>& points,
                                std::optional<std::uint64_t> expectedVersion) {
    json::Value args = json::Value::object(), list = json::Value::array();
    args["env"] = env.str();
    for (const model::EnvPoint& pt : points) {
        json::Value p = json::Value::object();
        p[state_.audio ? "seconds" : "beat"] = pt.pos;  // the clip's unit
        p["value"] = pt.value;
        p["shape"] = shapeName(pt.shape);
        if (pt.tension != 0) p["tension"] = pt.tension;
        list.push_back(std::move(p));
    }
    args["points"] = std::move(list);
    return command("env.points.set", std::move(args), expectedVersion);
}

Status MidiEditor::showEnvelope(const model::EnvTarget& target, bool shown) {
    const model::Session& head = app_.head();
    // A modulated parameter: its envelope's `visible` and every route's
    // `lane` together, one undo step, as the parameter menus do (§2).
    for (const auto& m : head.modulations)
        if (m.value->target == target) {
            Status ok = setLaneShown(dispatcher_, head, target, shown, json::Value::object(), 0);
            if (!ok) {
                if (actions_.onError) actions_.onError("Lanes: " + ok.error().message);
                return ok;
            }
            return reload();
        }
    for (const auto& e : head.envelopes) {
        if (e.value->target != target) continue;
        if (e.value->visible == shown) return {};
        auto args = json::Value::object({{"env", e.id.str()}, {"visible", shown}});
        return command("env.set", std::move(args));
    }
    if (!shown) return {};
    // None yet: one point at the clip's start, at the parameter's value now.
    model::Envelope probe;
    probe.target = target;
    const auto scale =
        target.object.kind == model::Kind::Fx ? (*scales_)(probe) : views::envScale(probe);
    if (!scale) {
        Error error("gui.lanes", "the parameter has no lane", "/param",
                    "pick a parameter the plug-in describes");
        if (actions_.onError) actions_.onError("Lanes: " + error.message);
        return error;
    }
    json::Value args = json::Value::object(), points = json::Value::array(),
                point = json::Value::object();
    args[target.object.kind == model::Kind::Fx ? "fx" : "take"] = target.object.str();
    args["param"] = target.param;
    point[state_.audio ? "seconds" : "beat"] = 0.0;  // the clip's unit
    point["value"] = views::targetValue(head, target, *scale);
    points.push_back(std::move(point));
    args["points"] = std::move(points);
    return command("env.add", std::move(args));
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
    if (roll_) roll_->invalidate();
    if (bars_) bars_->invalidate();
    if (keys_) keys_->invalidate();
    if (velocity_) velocity_->invalidate();
    if (turnLane_) turnLane_->invalidate();
    if (pressureLane_ && pressureLane_->visible) pressureLane_->invalidate();
    if (ccLane_) ccLane_->invalidate();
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

namespace {
std::function<midi::Meter(int)> meterAtItem(const model::Session& session, double beat) {
    const auto map = session.timeMap;
    const int first = map->barBeat(std::max(0.0, beat)).bar;
    return [map, first](int bar) {
        const auto meter = map->meterAt(std::max(1, first + bar - 1));
        return midi::Meter{meter.numerator, meter.denominator};
    };
}
}  // namespace

std::optional<std::string> MidiEditor::modelText(bool named) const {
    const auto owner = midiOwner(app_.head(), state_.item);
    if (!owner || !owner->source) return std::nullopt;
    notation::DecompileOptions options;
    options.meterAt = meterAtItem(
        app_.head(), owner->item ? model::itemSpan(app_.head(), *owner->item).startBeat : 0.0);
    if (named && state_.writtenPlace && owner->take) {
        // Each note by the place the roll's label reads (ADR-0100), from its
        // source tick to its roll beat.
        const double ppq = owner->source->sequence.ppq > 0
                               ? static_cast<double>(owner->source->sequence.ppq)
                               : 960.0;
        const double offset = owner->take->startOffset;
        const double rate = owner->take->playrate > 0 ? owner->take->playrate : 1.0;
        options.placeAt = [this, ppq, offset, rate](std::int64_t tick) {
            return state_.writtenPlace((static_cast<double>(tick) / ppq - offset) / rate +
                                       state_.frameShift);
        };
    }
    auto text = notation::decompile(owner->source->sequence, options);
    if (!text) return std::nullopt;
    return std::move(*text);
}

void MidiEditor::reloadText() {
    if (!text_) return;
    text_->readOnly = state_.turnedNotes != 0;
    if (textDirty_ && (state_.turnedNotes || turnDraft_) && text_->text() != appliedText_) {
        // The plain score cannot replace a turned sequence, even if its
        // printed notes are unchanged. Keep the incomplete draft copyable
        // across changes and focus loss, until it is explicitly dismissed.
        turnDraft_ = textConflict_ = true;
        compilePending_ = false;
        text_->onCancel = [this] {
            textDirty_ = false;
            reloadText();
        };
        showDiagnostics(
            {},
            state_.turnedNotes
                ? "Notes now have turns. Copy your draft or press Escape to see the notes."
                : ui::shortcutLabel("Draft kept. Ctrl+Enter applies it. Escape shows the notes."));
        return;
    }
    turnDraft_ = false;
    text_->onCancel = {};
    auto text = modelText(true);
    if (!text) {
        showDiagnostics({}, "notation unavailable: the item has no MIDI it can show");
        return;
    }
    // The pane names notes as the roll does; whether the MIDI changed under a
    // draft is judged on the default table's text, which a chord edit leaves
    // as it was.
    appliedText_ = std::move(*text);
    baseText_ = modelText().value_or(std::string());
    text_->setText(appliedText_);
    textDirty_ = textConflict_ = false;
    showDiagnostics(
        {}, state_.turnedNotes
                ? "Plain notation · read only while notes have knob turns. Edit in the roll."
                : "");
}

void MidiEditor::showDiagnostics(const std::vector<ui::TextArea::Mark>& marks,
                                 const std::string& summary) {
    if (text_) text_->setMarks(marks);
    if (diagnostics_) diagnostics_->setText(summary);
    root_.relayout();
}

void MidiEditor::compileText(bool write, bool submit) {
    if (!text_ || state_.item.empty()) return;
    const std::string text = text_->text();
    if (state_.turnedNotes || (turnDraft_ && !submit)) {
        reloadText();
        return;
    }
    notation::CompileContext cc;
    cc.ppq = app_.head().project->ppq;
    cc.meterAt = meterAtItem(app_.head(), state_.itemPosition);
    auto compiled = notation::compile(text, cc);
    if (!compiled) {
        const Error& e = compiled.error();
        std::vector<ui::TextArea::Mark> marks;
        std::string summary;
        auto addOne = [&](const Error& x) {
            if (x.loc) marks.push_back({x.loc->line, x.loc->column, x.message, true});
            if (!summary.empty()) summary += "\n";
            summary +=
                (x.loc ? std::to_string(x.loc->line) + ":" + std::to_string(x.loc->column) + "  "
                       : "") +
                x.message + (x.hint.empty() ? "" : " — " + x.hint);
        };
        if (e.details.empty()) addOne(e);
        for (const Error& d : e.details) addOne(d);
        showDiagnostics(marks, summary);
        return;
    }
    std::string summary;
    for (const auto& w : compiled->warnings) summary += (summary.empty() ? "" : "\n") + w.message;
    showDiagnostics(
        {}, summary.empty() ? std::to_string(compiled->sequence.notes.size()) + " notes" : summary);
    if (!write || text == appliedText_) {
        textDirty_ = text != appliedText_;
        return;
    }
    // The draft replaces the whole sequence: if the MIDI changed elsewhere
    // since it was loaded, only an explicit Enter overwrites that change.
    if (const auto current = modelText(); current && *current != baseText_ && !submit) {
        textConflict_ = true;
        textDirty_ = true;
        showDiagnostics(
            {}, ui::shortcutLabel("the MIDI changed elsewhere while you typed: Ctrl+Enter applies "
                                  "your text over that change"));
        return;
    }
    if (textConflict_ && !submit) return;
    auto args = json::Value::object({{"item", state_.item}, {"notation", text}});
    cmd::Origin origin = kOrigin;
    origin.gesture =
        "notation:" + state_.item + ":" + std::to_string(typingSession_);  // one per focus
    auto r = dispatcher_.execute({"midi.write", std::move(args), origin});
    if (!r) {
        showDiagnostics({}, r.error().message);
        return;
    }
    appliedText_ = text;
    baseText_ = modelText().value_or(std::string());
    textDirty_ = textConflict_ = turnDraft_ = false;
    text_->onCancel = {};
    (void)reload();
}

void MidiEditor::openPassMenu() {
    if (!passButton_ || state_.passes < 2) return;
    std::vector<ui::MenuItem> items;
    const auto& map = *app_.head().timeMap;
    for (int k = 0; k < state_.passes; ++k) {
        std::string text = "Pass " + std::to_string(k + 1);
        const auto i = static_cast<std::size_t>(k);
        if (i < passStarts_.size() && passStarts_[i] >= 0)
            text += " \u00b7 bar " + std::to_string(map.barBeat(passStarts_[i]).bar);
        items.push_back({std::move(text), "", [this, k] {
                             state_.pass = k;
                             (void)reload();
                         }});
    }
    root_.openPopup(ui::makeMenu("midi.pass.menu", items, [this] { root_.closePopup(); }),
                    passButton_->bounds(), ui::Placement::Below);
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

void MidiEditor::editChord(double beat, ui::Point at) {
    views::ChordFieldHost host{
        [this]() -> const model::Session& { return app_.head(); },
        [this](const std::string& command, json::Value args) {
            auto r = dispatcher_.execute({command, std::move(args), kOrigin});
            if (!r && actions_.onError) actions_.onError("Chord: " + r.error().message);
            return static_cast<bool>(r);
        },
        [this](double b) { return bars_ ? static_cast<BarStrip*>(bars_)->chordX(b) : 0.0f; }};
    if (state_.clip) {
        // The clip's own chord at that clip beat: chord.set {at, symbol}
        // becomes a point of the clip's context.
        const std::string item = state_.item;
        // The field works in roll beats; the clip's points are in clip beats.
        const double shift = state_.contextShift;
        host.symbolAt = [this, item, shift](double b) {
            const auto owner = midiOwner(app_.head(), item);
            if (!owner || !owner->clip) return std::string();
            for (const model::ContextPoint& p : owner->clip->context)
                if (p.type == model::ContextType::Chord && std::abs(p.beat + shift - b) < 1e-6)
                    return p.symbol;
            return std::string();
        };
        host.run = [this, item](const std::string& command, json::Value args) {
            const auto owner = midiOwner(app_.head(), item);
            if (command != "chord.set" || !owner || !owner->clip) return false;
            const auto clipAt = clipBeatAt(args["at"].asDouble());
            if (!clipAt) return false;
            model::ContextPoint p;
            p.type = model::ContextType::Chord;
            p.beat = *clipAt;
            p.symbol = args["symbol"].asString();
            return static_cast<bool>(setClipContext(withContextPoint(owner->clip->context, p)));
        };
    }
    views::openChordField(root_, std::move(host), beat, at);
}

void MidiEditor::editClipKey(double beat, ui::Point at) {
    const auto owner = midiOwner(app_.head(), state_.item);
    if (!owner || !owner->clip) return;
    // It starts from the clip's key there, else the project's at its start,
    // else C major.
    std::string text = "C major";
    if (const model::ContextPoint* p = model::keyPointAt(*owner->clip, beat))
        text = model::keyWords(*p);
    else if (const auto id = model::keyPointAt(app_.head(), 0.0))
        if (const model::ContextPoint* project = app_.head().context.find(*id))
            text = model::keyWords(*project);
    auto field = std::make_unique<ui::TextField>("midi-key-field", text);
    field->layout.width = ui::SizeRule::fixed(200);
    field->selectAll();
    const std::string item = state_.item;
    field->onSubmit = [this, item, beat](const std::string& typed) {
        const auto parts = views::splitKeyText(typed);
        if (!parts) {
            if (actions_.onError)
                actions_.onError("Key: '" + typed +
                                 "' is not a key: a tonic and a scale, "
                                 "Eb major or F# dorian");
            return;
        }
        const auto clip = midiOwner(app_.head(), item);
        if (!clip || !clip->clip) return;
        model::ContextPoint p;
        p.type = model::ContextType::Key;
        p.beat = beat;
        p.tonic = parts->first;
        p.scale = parts->second;
        if (setClipContext(withContextPoint(clip->clip->context, p))) root_.closePopup();
    };
    root_.openPopup(std::move(field), {at.x, at.y, 1, 1});
}

void MidiEditor::openContextMenu(double rollBeat, std::optional<double> rollChord, ui::Point at) {
    const auto owner = midiOwner(app_.head(), state_.item);
    if (!owner || !owner->clip) return;
    const model::Clip& clip = *owner->clip;
    const time::TimeMap& tm = *app_.head().timeMap;
    // The menu's beats are the clip's; the strip's are the roll's.
    const double beat = rollBeat - state_.contextShift;
    const std::optional<double> chord =
        rollChord ? std::optional<double>(*rollChord - state_.contextShift) : std::nullopt;
    // A key goes at the start of the bar under the pointer, inside the part
    // of the clip the strip shows.
    double barStart = tm.beatOfBar(tm.barBeat(std::max(0.0, beat)).bar);
    if (barStart >= clipContextAxis(clip).shownEnd()) barStart = 0;
    std::vector<ui::MenuItem> items;
    auto add = [&](std::string label, bool enabled, std::function<void()> run) {
        ui::MenuItem m;
        m.label = std::move(label);
        m.enabled = enabled;
        m.run = std::move(run);
        items.push_back(std::move(m));
    };
    const int bar = tm.barBeat(barStart).bar;
    add(barStart == 0 ? "Key\u2026" : "Key at bar " + std::to_string(bar) + "\u2026", true,
        [this, barStart, at] { editClipKey(barStart, at); });
    add("Chord\u2026", true, [this, rollBeat, at] { editChord(rollBeat, at); });
    const model::ContextPoint* key = nullptr;
    for (const model::ContextPoint& p : clip.context)
        if (p.type == model::ContextType::Key && std::abs(p.beat - barStart) < 1e-6) key = &p;
    if (key) {
        const model::ContextPoint gone = *key;
        add("Remove key " + model::keyWords(gone), true, [this, gone] {
            if (const auto o = midiOwner(app_.head(), state_.item); o && o->clip)
                (void)setClipContext(withContextPoint(o->clip->context, gone, true));
        });
    }
    if (chord) {
        model::ContextPoint gone;
        gone.type = model::ContextType::Chord;
        gone.beat = *chord;
        for (const model::ContextPoint& p : clip.context)
            if (p.type == model::ContextType::Chord && std::abs(p.beat - *chord) < 1e-6)
                gone.symbol = p.symbol;
        add("Remove chord" + (gone.symbol.empty() ? std::string() : " " + gone.symbol), true,
            [this, gone] {
                if (const auto o = midiOwner(app_.head(), state_.item); o && o->clip)
                    (void)setClipContext(withContextPoint(o->clip->context, gone, true));
            });
    }
    ui::MenuItem rule;
    rule.separator = true;
    items.push_back(rule);
    // The project's key and chords from the playhead, for the clip's length.
    const auto t = app_.transport("get");
    const double from = t ? t->beat : 0.0;
    add("Take from the project at bar " + std::to_string(tm.barBeat(from).bar), true, [this, from] {
        json::Value args = json::Value::object(), place = json::Value::object();
        args["clip"] = state_.item;
        place["at"] = std::max(0.0, from);
        args["context_at"] = std::move(place);
        (void)command("clip.set", std::move(args), {}, "Context");
    });
    add("Clear context", !clip.context.empty(), [this] { (void)setClipContext({}); });
    root_.openPopup(
        ui::makeMenu("midi.context.menu", std::move(items), [this] { root_.closePopup(); }),
        ui::Rect{at.x, at.y, 0, 0}, ui::Placement::Below);
}

void MidiEditor::openAudioKeyMenu() {
    const auto owner = midiOwner(app_.head(), state_.item);
    if (!owner || !owner->clip || !keyButton_) return;
    // An audio clip holds at most one point, a key at 0 (ADR-0098): set it,
    // remove it, or take the project's at the playhead.
    const ui::Rect b = keyButton_->bounds();
    const ui::Point at{b.x, b.bottom()};
    std::vector<ui::MenuItem> items;
    auto add = [&](std::string label, std::function<void()> run) {
        ui::MenuItem m;
        m.label = std::move(label);
        m.run = std::move(run);
        items.push_back(std::move(m));
    };
    add("Key\u2026", [this, at] { editClipKey(0.0, at); });
    if (const model::ContextPoint* key = model::keyPointAt(*owner->clip, 0.0)) {
        const model::ContextPoint gone = *key;
        add("Remove key " + model::keyWords(gone), [this, gone] {
            if (const auto o = midiOwner(app_.head(), state_.item); o && o->clip)
                (void)setClipContext(withContextPoint(o->clip->context, gone, true));
        });
    }
    const auto t = app_.transport("get");
    const double from = t ? t->beat : 0.0;
    const time::TimeMap& tm = *app_.head().timeMap;
    add("Take from the project at bar " + std::to_string(tm.barBeat(std::max(0.0, from)).bar),
        [this, from] {
            json::Value args = json::Value::object(), place = json::Value::object();
            args["clip"] = state_.item;
            place["at"] = std::max(0.0, from);
            args["context_at"] = std::move(place);
            (void)command("clip.set", std::move(args), {}, "Context");
        });
    root_.openPopup(ui::makeMenu("midi.key.menu", std::move(items), [this] { root_.closePopup(); }),
                    ui::Rect{at.x, at.y, 0, 0}, ui::Placement::Below);
}

void MidiEditor::openEnvLaneMenu(model::Id env, ui::Point at, double pos, double value) {
    const RollEnvLane* lane = nullptr;
    for (const RollEnvLane& l : state_.envLanes)
        if (!l.modOnly && l.env == env) lane = &l;
    if (!lane) return;
    const bool picked = state_.envSelLane == env && !state_.envSel.empty();
    const std::vector<model::EnvPoint> points = lane->envelope.points;
    const model::EnvTarget target = lane->envelope.target;
    std::vector<ui::MenuItem> items;
    auto add = [&](std::string label, std::function<void()> run, bool enabled = true,
                   std::string shortcut = {}) {
        ui::MenuItem m;
        m.label = std::move(label);
        m.run = std::move(run);
        m.enabled = enabled;
        m.shortcut = std::move(shortcut);
        items.push_back(std::move(m));
    };
    auto rule = [&] {
        ui::MenuItem m;
        m.separator = true;
        items.push_back(std::move(m));
    };
    add("Insert point", [this, env, points, pos, value] {
        model::EnvPoint pt;
        pt.pos = pos;
        pt.value = value;
        std::vector<model::EnvPoint> next = points;
        next.insert(
            std::upper_bound(next.begin(), next.end(), pos,
                             [](double beat, const model::EnvPoint& p) { return beat < p.pos; }),
            pt);
        state_.envSelLane = env;
        state_.envSel = {{pos, value}};
        (void)setEnvPoints(env, next);
    });
    rule();
    add(
        "Select all points",
        [this, env, points] {
            state_.envSelLane = env;
            state_.envSel.clear();
            for (const model::EnvPoint& p : points) state_.envSel.push_back({p.pos, p.value});
            refreshEnvLanes();
        },
        !points.empty());
    add(
        "Copy points", [this] { copyEnvSelection(); }, picked,
        actions_.keysFor("ui.midi.notes.copy"));
    add(
        "Cut points",
        [this] {
            copyEnvSelection();
            deleteEnvSelection();
        },
        picked, actions_.keysFor("ui.midi.notes.cut"));
    add(
        "Paste points", [this, env, pos] { (void)pasteEnvPoints(env, pos); }, canPasteEnv(),
        actions_.keysFor("ui.midi.notes.paste"));
    add(
        "Delete points", [this] { deleteEnvSelection(); }, picked,
        actions_.keysFor("ui.midi.notes.delete"));
    add(
        "Point shape\u2026",
        [this, at] {
            std::vector<ui::MenuItem> shapes;
            const RollEnvLane* l = nullptr;
            for (const RollEnvLane& x : state_.envLanes)
                if (!x.modOnly && x.env == state_.envSelLane) l = &x;
            for (auto [label, shape] : {std::pair{"Linear", model::PointShape::Linear},
                                        {"Square", model::PointShape::Square},
                                        {"Slow start/end", model::PointShape::Slow},
                                        {"Fast start", model::PointShape::FastStart},
                                        {"Fast end", model::PointShape::FastEnd},
                                        {"Bezier", model::PointShape::Bezier}}) {
                ui::MenuItem m;
                m.label = label;
                bool all = l != nullptr, any = false;
                if (l)
                    for (const model::EnvPoint& p : l->envelope.points)
                        if (state_.envSelected(l->env, p)) {
                            any = true;
                            all = all && p.shape == shape;
                        }
                m.checked = any && all;
                const model::PointShape s = shape;
                m.run = [this, s] { shapeEnvSelection(s); };
                shapes.push_back(std::move(m));
            }
            // Opened from the lane's menu as it closes.
            root_.openPopup(ui::makeMenu("midi.env.shape.menu", std::move(shapes),
                                         [this] { root_.closePopup(); }),
                            {at.x, at.y, 1, 1});
        },
        picked);
    rule();
    add("Hide", [this, target] { (void)showEnvelope(target, false); });
    root_.openPopup(ui::makeMenu("midi.env.menu", std::move(items), [this] { root_.closePopup(); }),
                    ui::Rect{at.x, at.y, 0, 0}, ui::Placement::Below);
}

void MidiEditor::repaintLanes() {
    if (envColumn_)
        for (const auto& lane : envColumn_->children()) lane->invalidate();
}

void MidiEditor::copyEnvSelection() {
    for (const RollEnvLane& l : state_.envLanes) {
        if (l.modOnly || l.env != state_.envSelLane) continue;
        std::vector<model::EnvPoint> picked;
        for (const model::EnvPoint& p : l.envelope.points)
            if (state_.envSelected(l.env, p)) picked.push_back(p);
        if (picked.empty()) return;
        envClip_ = views::copyPoints(l.envelope.points, picked, l.scale,
                                     views::envUnit(l.envelope, l.scale));
        envClipAt_ = picked.front().pos;
        return;
    }
}

bool MidiEditor::pasteEnvPoints(model::Id env, std::optional<double> pos) {
    if (envClip_.empty()) return false;
    for (const RollEnvLane& l : state_.envLanes) {
        if (l.modOnly || l.env != env) continue;
        const views::EnvEdit edit =
            views::pastePoints(l.envelope.points, envClip_, pos.value_or(envClipAt_), l.scale,
                               views::envUnit(l.envelope, l.scale));
        state_.envSelLane = env;
        state_.envSel.clear();
        for (const model::EnvPoint& p : edit.selected) state_.envSel.push_back({p.pos, p.value});
        (void)setEnvPoints(env, edit.points);
        return true;
    }
    return false;
}

void MidiEditor::deleteEnvSelection() {
    for (const RollEnvLane& l : state_.envLanes) {
        if (l.modOnly || l.env != state_.envSelLane) continue;
        std::vector<model::EnvPoint> next;
        for (const model::EnvPoint& p : l.envelope.points)
            if (!state_.envSelected(l.env, p)) next.push_back(p);
        state_.envSel.clear();
        if (next.size() != l.envelope.points.size()) (void)setEnvPoints(l.env, next);
        return;
    }
}

void MidiEditor::shapeEnvSelection(model::PointShape shape) {
    for (const RollEnvLane& l : state_.envLanes) {
        if (l.modOnly || l.env != state_.envSelLane) continue;
        std::vector<model::EnvPoint> next = l.envelope.points;
        bool changed = false;
        for (model::EnvPoint& p : next)
            if (state_.envSelected(l.env, p) && p.shape != shape) {
                p.shape = shape;
                changed = true;
            }
        if (changed) (void)setEnvPoints(l.env, next);
        return;
    }
}

std::optional<double> MidiEditor::clipBeatAt(double rollBeat) {
    const auto owner = midiOwner(app_.head(), state_.item);
    if (!owner || !owner->clip) return std::nullopt;
    const ClipContextAxis axis = clipContextAxis(*owner->clip);
    const double beat = rollBeat - axis.from;
    if (axis.looping && (beat < -1e-9 || beat >= axis.shownEnd() - 1e-9)) {
        if (actions_.onError)
            actions_.onError(
                "Context: a looped clip's key and chords go inside its loop, "
                "the part of the roll they are shown over");
        return std::nullopt;
    }
    return std::max(0.0, beat);
}

void MidiEditor::moveClipPoint(model::ContextType type, double rollFrom, double rollTo, bool copy) {
    const auto owner = midiOwner(app_.head(), state_.item);
    if (!owner || !owner->clip) return;
    const double from = rollFrom - state_.contextShift;
    const auto landing = clipBeatAt(rollTo);
    if (!landing) return;
    const double to = *landing;
    std::optional<model::ContextPoint> held;
    for (const model::ContextPoint& p : owner->clip->context)
        if (p.type == type && std::abs(p.beat - from) < 1e-6) held = p;
    if (!held) return;
    std::vector<model::ContextPoint> points =
        copy ? owner->clip->context : withContextPoint(owner->clip->context, *held, true);
    model::ContextPoint moved = *held;
    moved.beat = to;
    (void)setClipContext(withContextPoint(std::move(points), moved));
}

Status MidiEditor::setClipContext(const std::vector<model::ContextPoint>& points) {
    const auto owner = midiOwner(app_.head(), state_.item);
    if (!owner || !owner->clip) return Error("gui.midi", "no clip is open", "/clip");
    auto args = json::Value::object({{"clip", state_.item}});
    // An audio clip's length is in seconds: its text is bar 1 only, a key
    // and holds (ADR-0098).
    args["context"] =
        clipLeadSheet(points, *app_.head().timeMap, state_.audio ? 0.0 : owner->clip->length);
    return command("clip.set", std::move(args), {}, "Context");
}

std::optional<double> MidiEditor::takeBeatAt(double projectBeat) const {
    const auto owner = midiOwner(app_.head(), state_.item);
    const auto id = owner && owner->item ? model::Id::parse(state_.item) : std::nullopt;
    if (!id || !owner->take) return std::nullopt;
    const auto place = model::placeAt(app_.head(), *id, projectBeat);
    if (!place) return std::nullopt;
    double beat = std::max(0.0, std::round(place->contextBeat * 960.0) / 960.0);
    if (owner->take->contextPeriod && beat >= *owner->take->contextPeriod - 1e-9) beat = 0;
    return beat;
}

Status MidiEditor::setTakeContext(const std::vector<model::ContextPoint>& points) {
    const model::Session& head = app_.head();
    const auto owner = midiOwner(head, state_.item);
    if (!owner || !owner->item || !owner->take || !owner->item->activeTake)
        return Error("gui.midi", "no item take is open", "/take");
    auto args =
        json::Value::object({{"take", owner->item->activeTake->str()},
                             {"context", takeLeadSheet(head, *owner->item, *owner->take, points)}});
    return command("take.set", std::move(args), {}, "Context");
}

void MidiEditor::editTakeChord(double projectBeat, ui::Point at) {
    views::ChordFieldHost host{
        [this]() -> const model::Session& { return app_.head(); },
        [](const std::string&, json::Value) { return false; },
        [this](double b) { return bars_ ? static_cast<BarStrip*>(bars_)->chordX(b) : 0.0f; }};
    // The take's chord holding at that place: the field starts from it.
    host.symbolAt = [this](double b) {
        const auto owner = midiOwner(app_.head(), state_.item);
        const auto beat = takeBeatAt(b);
        if (!owner || !owner->take || !beat) return std::string();
        const model::ContextPoint* p = model::contextChordPointAt(owner->take->context, *beat);
        return p ? p->symbol : std::string();
    };
    host.run = [this](const std::string& command, json::Value args) {
        const auto owner = midiOwner(app_.head(), state_.item);
        if (command != "chord.set" || !owner || !owner->take) return false;
        const auto beat = takeBeatAt(args["at"].asDouble());
        if (!beat) return false;
        // The chord the field was opened on is replaced where it stands.
        model::ContextPoint p;
        p.type = model::ContextType::Chord;
        p.beat = *beat;
        if (const model::ContextPoint* held =
                model::contextChordPointAt(owner->take->context, *beat);
            held && std::abs(held->beat - *beat) < 1.0 / 960.0)
            p.beat = held->beat;
        p.symbol = args["symbol"].asString();
        return static_cast<bool>(setTakeContext(withContextPoint(owner->take->context, p)));
    };
    views::openChordField(root_, std::move(host), projectBeat, at);
}

void MidiEditor::editTakeKey(double projectBeat, ui::Point at) {
    const model::Session& head = app_.head();
    const auto owner = midiOwner(head, state_.item);
    const auto beat = takeBeatAt(projectBeat);
    if (!owner || !owner->take || !beat) return;
    // It starts from the take's key there, else the song's, else C major.
    std::string text = "C major";
    if (const model::ContextPoint* p = model::contextKeyPointAt(owner->take->context, *beat))
        text = model::keyWords(*p);
    else if (const auto id = model::keyPointAt(head, projectBeat))
        if (const model::ContextPoint* song = head.context.find(*id)) text = model::keyWords(*song);
    auto field = std::make_unique<ui::TextField>("midi-key-field", text);
    field->layout.width = ui::SizeRule::fixed(200);
    field->selectAll();
    const double contextBeat = *beat;
    field->onSubmit = [this, contextBeat](const std::string& typed) {
        const auto parts = views::splitKeyText(typed);
        if (!parts) {
            if (actions_.onError)
                actions_.onError("Key: '" + typed +
                                 "' is not a key: a tonic and a scale, "
                                 "Eb major or F# dorian");
            return;
        }
        const auto o = midiOwner(app_.head(), state_.item);
        if (!o || !o->take) return;
        model::ContextPoint p;
        p.type = model::ContextType::Key;
        p.beat = contextBeat;
        p.tonic = parts->first;
        p.scale = parts->second;
        if (setTakeContext(withContextPoint(o->take->context, p))) root_.closePopup();
    };
    root_.openPopup(std::move(field), {at.x, at.y, 1, 1});
}

void MidiEditor::openTakeContextMenu(double projectBeat, std::optional<double> chord,
                                     ui::Point at) {
    const model::Session& head = app_.head();
    const auto owner = midiOwner(head, state_.item);
    if (!owner || !owner->item || !owner->take || !model::takeIsMidi(*owner->take)) return;
    const model::Take& take = *owner->take;
    const time::TimeMap& tm = *head.timeMap;
    // A key goes at the start of the bar under the pointer, or at the item's
    // start when that bar began before it.
    const double barStart =
        std::max(state_.itemPosition, tm.beatOfBar(tm.barBeat(std::max(0.0, projectBeat)).bar));
    std::vector<ui::MenuItem> items;
    auto add = [&](std::string label, bool enabled, std::function<void()> run) {
        ui::MenuItem m;
        m.label = std::move(label);
        m.enabled = enabled;
        m.run = std::move(run);
        items.push_back(std::move(m));
    };
    const bool atStart = barStart <= state_.itemPosition + 1e-9;
    add(atStart ? "Key\u2026" : "Key at bar " + std::to_string(tm.barBeat(barStart).bar) + "\u2026",
        true, [this, barStart, at] { editTakeKey(barStart, at); });
    add("Chord\u2026", true,
        [this, at, beat = chord.value_or(projectBeat)] { editTakeChord(beat, at); });
    const auto keyBeat = takeBeatAt(barStart);
    for (const model::ContextPoint& p : take.context)
        if (keyBeat && p.type == model::ContextType::Key &&
            std::abs(p.beat - *keyBeat) < 1.0 / 960.0) {
            const model::ContextPoint gone = p;
            add("Remove key " + model::keyWords(gone), true, [this, gone] {
                if (const auto o = midiOwner(app_.head(), state_.item); o && o->take)
                    (void)setTakeContext(withContextPoint(o->take->context, gone, true));
            });
        }
    if (chord)
        if (const auto beat = takeBeatAt(*chord))
            if (const model::ContextPoint* p = model::contextChordPointAt(take.context, *beat)) {
                const model::ContextPoint gone = *p;
                add("Remove chord" + (gone.symbol.empty() ? std::string() : " " + gone.symbol),
                    true, [this, gone] {
                        if (const auto o = midiOwner(app_.head(), state_.item); o && o->take)
                            (void)setTakeContext(withContextPoint(o->take->context, gone, true));
                    });
            }
    ui::MenuItem rule;
    rule.separator = true;
    items.push_back(rule);
    // The song's key and chords under the item: what a part written on the
    // timeline was written against.
    model::Id itemId = *model::Id::parse(state_.item);
    add("From the song's key and chords", true,
        [this, itemId] { (void)setTakeContext(songContextUnder(app_.head(), itemId)); });
    add("Clear the take's context", !take.context.empty(), [this] { (void)setTakeContext({}); });
    root_.openPopup(
        ui::makeMenu("midi.take.context.menu", std::move(items), [this] { root_.closePopup(); }),
        ui::Rect{at.x, at.y, 0, 0}, ui::Placement::Below);
}

void MidiEditor::moveTakePoint(model::ContextType type, double fromProject, double toProject,
                               bool copy) {
    const auto owner = midiOwner(app_.head(), state_.item);
    if (!owner || !owner->take) return;
    const auto from = takeBeatAt(fromProject);
    const auto to = takeBeatAt(std::max(state_.itemPosition, toProject));
    if (!from || !to) return;
    const std::vector<model::ContextPoint>& context = owner->take->context;
    const model::ContextPoint* held = type == model::ContextType::Chord
                                          ? model::contextChordPointAt(context, *from)
                                          : model::contextKeyPointAt(context, *from);
    if (!held) return;
    std::vector<model::ContextPoint> points =
        copy ? context : withContextPoint(context, *held, true);
    model::ContextPoint moved = *held;
    moved.beat = *to;
    (void)setTakeContext(withContextPoint(std::move(points), moved));
}

namespace {
void copyTurns(const RollNote& n, json::Value& op) {
    if (!n.turns) return;
    auto list = json::Value::array();
    for (const auto& offset : *n.turns)
        list.push_back(json::Value::object(
            {{"knob", model::toJson(*offset.knob)}, {"amount", offset.amount}}));
    op["turns"] = std::move(list);
}
json::Value selectionOf(const RollState& s) {
    json::Value sel = json::Value::array();
    for (std::size_t i : s.selected) sel.push_back(static_cast<std::int64_t>(i));
    return sel;
}
}  // namespace

void MidiEditor::selectAll() {
    state_.selected.clear();
    for (std::size_t i = 0; i < state_.notes.size(); ++i) state_.selected.insert(i);
    if (roll_) roll_->invalidate();
    if (velocity_) velocity_->invalidate();
    if (turnLane_) turnLane_->invalidate();
    if (pressureLane_ && pressureLane_->visible) pressureLane_->invalidate();
}

void MidiEditor::selectNone() {
    state_.selected.clear();
    if (roll_) roll_->invalidate();
    if (velocity_) velocity_->invalidate();
    if (turnLane_) turnLane_->invalidate();
    if (pressureLane_ && pressureLane_->visible) pressureLane_->invalidate();
}

void MidiEditor::quantize() {
    if (!isOpen()) return;
    auto op = json::Value::object({{"op", "quantize"}, {"grid", state_.grid}});
    if (!state_.selected.empty()) op["notes"] = selectionOf(state_);
    json::Value ops = json::Value::array();
    ops.push_back(std::move(op));
    (void)edit(std::move(ops));
}

void MidiEditor::transpose(int semitones) {
    if (!isOpen() || state_.selected.empty()) return;
    auto op = json::Value::object(
        {{"op", "move"}, {"notes", selectionOf(state_)}, {"semitones", semitones}});
    json::Value ops = json::Value::array();
    ops.push_back(std::move(op));
    (void)edit(std::move(ops));
}

void MidiEditor::transposeDegrees(int degrees) {
    if (!isOpen() || state_.selected.empty()) return;
    auto op = json::Value::object(
        {{"op", "transpose_degrees"}, {"notes", selectionOf(state_)}, {"degrees", degrees}});
    json::Value ops = json::Value::array();
    ops.push_back(std::move(op));
    (void)edit(std::move(ops));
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

void MidiEditor::nudge(int steps) {
    if (!isOpen() || state_.selected.empty()) return;
    auto op = json::Value::object(
        {{"op", "move"}, {"notes", selectionOf(state_)}, {"beats", steps * state_.grid}});
    json::Value ops = json::Value::array();
    ops.push_back(std::move(op));
    (void)edit(std::move(ops));
}

void MidiEditor::removeSelected() {
    if (!isOpen()) return;
    if (!state_.envSel.empty()) {  // a clip-time lane was clicked last
        deleteEnvSelection();
        return;
    }
    if (eventList_ && listPane_ && listPane_->visible) {  // its notes and controls
        eventList_->removeSelected();
        return;
    }
    if (state_.selected.empty()) return;
    auto op = json::Value::object({{"op", "remove"}, {"notes", selectionOf(state_)}});
    json::Value ops = json::Value::array();
    ops.push_back(std::move(op));
    (void)edit(std::move(ops));
}

void MidiEditor::duplicate() {
    if (!isOpen() || state_.selected.empty()) return;
    double first = 1e18, end = -1e18;
    for (std::size_t i : state_.selected) {
        first = std::min(first, state_.notes[i].start);
        end = std::max(end, state_.notes[i].start + state_.notes[i].length);
    }
    // After the selection, on the grid.
    const double span =
        std::max(state_.grid, std::ceil((end - first) / state_.grid - 1e-9) * state_.grid);
    json::Value ops = json::Value::array();
    for (std::size_t i : state_.selected) {
        const RollNote& n = state_.notes[i];
        auto op = json::Value::object({{"op", "add"},
                                       {"pitch", n.pitch},
                                       {"start", n.start + span - state_.frameShift},
                                       {"length", n.length},
                                       {"velocity", n.velocity}});
        if (n.channel != 1) op["channel"] = n.channel;
        copyTurns(n, op);
        ops.push_back(std::move(op));
    }
    (void)edit(std::move(ops));
}

void MidiEditor::copySelected() {
    if (!isOpen()) return;
    if (!state_.envSel.empty()) {  // a clip-time lane's points were picked last
        copyEnvSelection();
        return;
    }
    if (state_.selected.empty()) return;
    double first = 1e18;
    for (std::size_t i : state_.selected) first = std::min(first, state_.notes[i].start);
    clipboard_.clear();
    for (std::size_t i : state_.selected) {
        RollNote n = state_.notes[i];
        n.start -= first;
        clipboard_.push_back(n);
    }
}

void MidiEditor::cutSelected() {
    copySelected();
    removeSelected();
}

void MidiEditor::paste(std::optional<double> itemBeat) {
    if (!isOpen()) return;
    // After a press on a clip-time lane its copied points paste there, at the
    // clip time they were copied from.
    if (!itemBeat && state_.envLastLane && pasteEnvPoints(*state_.envLastLane)) return;
    if (clipboard_.empty()) return;
    const double at = itemBeat.value_or(
        state_.clip ? std::max(0.0, state_.playheadBeat)
                    : std::max(0.0, actions_.context().playheadBeats - state_.itemPosition));
    json::Value ops = json::Value::array();
    for (const RollNote& n : clipboard_) {
        auto op = json::Value::object({{"op", "add"},
                                       {"pitch", n.pitch},
                                       {"start", at + n.start - state_.frameShift},
                                       {"length", n.length},
                                       {"velocity", n.velocity}});
        if (n.channel != 1) op["channel"] = n.channel;
        copyTurns(n, op);
        ops.push_back(std::move(op));
    }
    (void)edit(std::move(ops));
}

void MidiEditor::openNoteMenu(ui::Point at, double itemBeat) {
    const bool any = !state_.selected.empty();
    std::vector<ui::MenuItem> items;
    auto add = [&](std::string label, const char* action, bool enabled, std::function<void()> run) {
        ui::MenuItem m;
        m.label = std::move(label);
        m.shortcut = actions_.keysFor(action);
        m.enabled = enabled;
        m.run = std::move(run);
        items.push_back(std::move(m));
    };
    if (!wordLayers_.empty() || !wordPathIssue_.empty())
        add("Try a word…", "ui.midi.words", any, [this] { openWords(); });
    add("Delete", "ui.midi.notes.delete", any, [this] { removeSelected(); });
    add("Copy", "ui.midi.notes.copy", any, [this] { copySelected(); });
    add("Cut", "ui.midi.notes.cut", any, [this] { cutSelected(); });
    add("Paste", "ui.midi.notes.paste", canPaste(), [this, itemBeat] { paste(itemBeat); });
    add("Duplicate", "ui.midi.notes.duplicate", any, [this] { duplicate(); });
    add(listening_       ? "Stop audition"
        : state_.passage ? "Hear marked passage"
                         : "Hear selection",
        "ui.midi.hear", listening_.has_value() || (any && app_.engine()),
        [this] { hearSelection(); });
    add(pressureShown_ ? "Hide finger pressure" : "Draw finger pressure", "ui.midi.pressure",
        pressureShown_ || state_.selected.size() == 1, [this] { pressureLane(!pressureShown_); });
    root_.openPopup(ui::makeMenu("midi.menu", std::move(items), [this] { root_.closePopup(); }),
                    ui::Rect{at.x, at.y, 0, 0}, ui::Placement::Below);
}

bool MidiEditor::autoScrolling() const {
    return roll_ && static_cast<const Roll*>(roll_)->autoScrolling();
}

bool MidiEditor::autoScroll(double seconds) {
    if (!roll_ || !static_cast<Roll*>(roll_)->autoScroll(seconds)) return false;
    if (keys_) keys_->invalidate();
    if (velocity_) velocity_->invalidate();
    if (turnLane_) turnLane_->invalidate();
    if (pressureLane_ && pressureLane_->visible) pressureLane_->invalidate();
    return true;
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
        // Keep the curve in view through controller changes, undo and
        // redo. Only carry a note index across the same immutable take
        // when every note is unchanged. A reload still cancels a stroke.
        bool sameNotes = false;
        if (pressureShown_ && !replaced && owner->source && state_.selected.size() == 1) {
            const auto* previous = app_.versions().version(version_);
            if (previous && previous->session) {
                const auto was = midiOwner(*previous->session, state_.item);
                sameNotes = was && was->take == owner->take && was->source &&
                            was->source != owner->source &&
                            was->source->sequence.notes == owner->source->sequence.notes;
            }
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
            if (id && t.clip == *id && t.plays == engine::Engine::TrackLaunch::Plays::Clip &&
                t.position)
                beat = *t.position;
        if (beat != state_.playheadBeat) {
            state_.playheadBeat = beat;
            root_.requestAnimationFrame();
        }
    } else if (auto t = app_.transport("get")) {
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
