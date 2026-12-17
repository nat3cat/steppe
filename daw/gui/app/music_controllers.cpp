// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Audition one controller choice at a time. Changing a lane here cannot
// replace anything in the piano roll. Write creates a new take as usual.
#include "music_lanes.h"

#include <supple/ui/controls.h>
#include <supple/ui/popup.h>
#include <map>
#include "music_editor.h"
#include "music_list_widgets.h"
#include "music_phrase.h"
#include "music_widgets.h"

namespace supple::gui {
using namespace music_ui;
namespace {
std::string caption(const std::string& id) {
    const auto colon = id.find(':');
    if (!id.starts_with("ch") || colon == id.npos || colon < 3) return id;
    const auto key = id.substr(colon + 1);
    static const std::map<std::string, std::string> labels{
        {"cc64", "Damper pedal"}, {"cc1", "Mod wheel"},          {"cc2", "Breath"},
        {"cc4", "Foot"},          {"cc5", "Glide time"},         {"cc7", "Volume"},
        {"cc10", "Pan"},          {"cc11", "Expression"},        {"cc65", "Portamento"},
        {"cc66", "Sostenuto"},    {"cc67", "Soft pedal"},        {"cc68", "Legato"},
        {"cc71", "Resonance"},    {"cc72", "Release"},           {"cc73", "Attack"},
        {"cc74", "Cutoff"},       {"pressure", "Pressure"},      {"program", "Bank and program"},
        {"bend", "Pitch bend"},   {"parameters", "RPN and NRPN"}};
    const auto it = labels.find(key);
    const auto name = it != labels.end()        ? it->second
                      : key.starts_with("cc")   ? "CC " + key.substr(2)
                      : key.starts_with("poly") ? "Key pressure " + key.substr(4)
                                                : key;
    return name + "   ·   Ch " + id.substr(2, colon - 2);
}
std::string description(const music_results::MidiLane& lane) {
    const auto& owner = lane.owner;
    if (owner == "cleared") return "Cleared by hand";
    const auto count = lane.events;
    if (!count) return "Removed by code";
    return (owner == "played" ? "Played" : "Code") + std::string("   ·   ") +
           std::to_string(count) + (count == 1 ? " change" : " changes");
}
}  // namespace

void MusicLanes::buildMidi(ui::Node& right) {
    midiLane_ = &button(right, "music.midi.lane", "", [this] { onLaneMenu(); });
    midiLane_->layout.height = SizeRule::fixed(28);
    midiInfo_ = &label(right, "music.midi.info", "");
    midiInfo_->layout.height = SizeRule::fixed(20);
    codeLane_ = &right.emplace<ui::Toggle>("music.midi.code", "Use code for this lane",
                                           "track-teal", [this](bool on) {
                                               if (!canReset_ || lane_.empty()) return;
                                               onCodeLane(lane_, on);
                                           });
    codeLane_->layout.width = SizeRule::fraction();
    codeLane_->layout.height = SizeRule::fixed(27);
    codeLane_->offInk = "ink";
}

void MusicLanes::buildDrawing(ui::Node& right) {
    laneInfo_ = &label(right, "music.lane.info", "");
    laneInfo_->layout.height = SizeRule::fixed(22);
    cover_ = &right.emplace<ui::Toggle>("music.cover", "Cover original curve", "track-orange",
                                        [this](bool on) { onCover(on); });
    cover_->layout.height = SizeRule::fixed(28);
    cover_->layout.width = SizeRule::fraction();
    cover_->offInk = "ink";
    cover_->textSize = "small";
    cover_->hint.name =
        "Allow the drawing to mask this curve. Removing it brings back the original points.";
    copy_ = &button(right, "music.copy", "Copy to free span", [this] { onCopy(); });
    copy_->layout.height = SizeRule::fixed(30);
    copy_->hint.name = "Keep the original points and prepare a new drawing on the same lane";
}

void MusicLanes::clear() {
    midiLane_ = copy_ = nullptr;
    midiInfo_ = laneInfo_ = nullptr;
    codeLane_ = cover_ = nullptr;
}

const music_results::MidiLane* MusicLanes::select(const music_results::Check& check,
                                                  const std::set<std::string>& codeLanes) {
    canReset_ = false;
    const auto& lanes = check.midiLanes;
    if (!lanes || lanes->empty()) {
        lane_.clear();
        return nullptr;
    }
    // Prefer a player's lane, then the damper (heard by the reference
    // voice). Keep the choice through a new check if it is still there.
    const music_results::MidiLane* selection = nullptr;
    int best = -1;
    for (const auto& lane : *lanes) {
        const auto& id = lane.id;
        const auto rank =
            id == lane_ ? 4
                        : (lane.playerChanged ? 2 : 0) + static_cast<int>(id.ends_with(":cc64"));
        if (rank > best) {
            best = rank;
            selection = &lane;
        }
    }
    const auto& lane = *selection;
    lane_ = lane.id;
    midiLane_->setText(caption(lane_) + (lanes->size() > 1 ? "…" : ""));
    midiLane_->hint.name =
        caption(lane_) + "    " + lane_ +
        (lanes->size() > 1 ? "    Choose which MIDI lane to see under the notes." : "");
    canReset_ = lane.playerChanged;
    const bool reset = codeLanes.contains(lane_);
    codeLane_->setOn(reset);
    const auto alternative = reset ? lane.playedEvents : lane.codeEvents;
    codeLane_->hint.name = std::string(reset ? "Bring back your lane" : "Use the program's lane") +
                           (alternative ? " (" + std::to_string(alternative) +
                                              (alternative == 1 ? " change)" : " changes)")
                                        : " (empty)") +
                           ". Other edits stay in place.";
    const auto info = description(lane);
    midiInfo_->setText(info +
                       (canReset_ && !reset && lane.codeChanged ? "   ·   Code changed" : ""));
    midiInfo_->hint.name =
        info +
        ". The reference voice follows the damper pedal. Use In mix to hear the track instrument.";
    return selection;
}

void MusicLanes::showMidi(const music_results::Check& check, bool visible, bool ready,
                          bool keepEdits) {
    visible = visible && !lane_.empty();
    show(*midiLane_, visible);
    show(*midiInfo_, visible);
    show(*codeLane_, visible && canReset_ && keepEdits);
    // A press can first commit a number field and schedule a check. The
    // edited lane still belongs to the same guarded MIDI performance.
    enable(*codeLane_, ready);
    const auto& lanes = check.midiLanes;
    enable(*midiLane_, visible && ready && lanes && lanes->size() > 1);
}

ui::Node& MusicLanes::midiAnchor() const { return *midiLane_; }

std::vector<ui::MenuItem> MusicLanes::menu(const std::vector<music_results::MidiLane>& lanes,
                                           const std::function<void(std::string)>& choose) const {
    std::vector<ui::MenuItem> items;
    for (const auto& lane : lanes)
        items.push_back({caption(lane.id), description(lane),
                         [choose, id = lane.id] { choose(id); }, true, false, lane.id == lane_});
    return items;
}

void MusicLanes::showDrawing(const Drawing& d) {
    show(*laneInfo_, d.visible);
    show(*cover_, d.visible && d.varying);
    show(*copy_, d.visible && d.copy);
    laneInfo_->setText(d.info);
    cover_->setOn(d.cover);
    enable(*cover_, d.ready);
    enable(*copy_, d.ready);
}

void MusicEditor::midiWidgets(ui::Node& right) {
    lanes_.onLaneMenu = [this] { midiMenu(); };
    lanes_.onCodeLane = [this](const std::string& lane, bool on) {
        if (!draft_.keepEdits) return;
        if (on)
            draft_.codeLanes.insert(lane);
        else
            draft_.codeLanes.erase(lane);
        alert_.clear();
        schedule(Clock::now());
        if (app_.engine()) request({Action::Preview});
    };
    lanes_.buildMidi(right);
}

void MusicEditor::midiSelect() {
    if (const auto* lane = lanes_.select(check_, draft_.codeLanes))
        w_.phrase->setMidiLane(check_, lane);
}

void MusicEditor::midiDisplay(bool ready) {
    lanes_.showMidi(check_, !draft_.env && !draft_.source.empty() && !checkedSource_.empty(), ready,
                    draft_.keepEdits);
}

void MusicEditor::midiMenu() {
    const auto& lanes = check_.midiLanes;
    if (!lanes) return;
    popup(lanes_.midiAnchor(), lanes_.menu(*lanes, [this](std::string id) {
        if (publishing() || conflict_) return;
        lanes_.choose(std::move(id));
        midiSelect();
        refresh();
    }));
}
}  // namespace supple::gui
