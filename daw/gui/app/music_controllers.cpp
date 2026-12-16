// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Audition one controller choice at a time. Changing a lane here cannot
// replace anything in the piano roll. Write creates a new take as usual.
#include "music_editor.h"

#include <supple/ui/controls.h>
#include <supple/ui/popup.h>
#include <map>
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
std::string description(const Value& lane) {
    const auto owner = str(lane, "owner");
    if (owner == "cleared") return "Cleared by hand";
    const auto count = lane.find("events")->asInt();
    if (!count) return "Removed by code";
    return (owner == "played" ? "Played" : "Code") + std::string("   ·   ") +
           std::to_string(count) + (count == 1 ? " change" : " changes");
}
}  // namespace

void MusicEditor::midiWidgets(ui::Node& right) {
    w_.midiLane = &button(right, "music.midi.lane", "", [this] { midiMenu(); });
    w_.midiLane->layout.height = SizeRule::fixed(28);
    w_.midiInfo = &label(right, "music.midi.info", "");
    w_.midiInfo->layout.height = SizeRule::fixed(20);
    w_.codeLane = &right.emplace<ui::Toggle>(
        "music.midi.code", "Use code for this lane", "track-teal", [this](bool on) {
            if (!draft_.keepEdits || !canResetLane_ || midiLane_.empty()) return;
            if (on)
                draft_.codeLanes.insert(midiLane_);
            else
                draft_.codeLanes.erase(midiLane_);
            alert_.clear();
            schedule(Clock::now());
            if (app_.engine()) request({Action::Preview});
        });
    w_.codeLane->layout.width = SizeRule::fraction();
    w_.codeLane->layout.height = SizeRule::fixed(27);
    w_.codeLane->offInk = "ink";
}
void MusicEditor::midiSelect() {
    canResetLane_ = false;
    const auto* lanes = result_.find("midi_lanes");
    if (!lanes || !lanes->size()) {
        midiLane_.clear();
        return;
    }
    // Prefer a player's lane, then the damper (heard by the reference
    // voice). Keep the choice through a new check if it is still there.
    const Value* selection = nullptr;
    int best = -1;
    for (const auto& lane : lanes->asArray()) {
        const auto id = str(lane, "id");
        const auto rank = id == midiLane_ ? 4
                                          : (lane.find("player_changed")->asBool() ? 2 : 0) +
                                                static_cast<int>(id.ends_with(":cc64"));
        if (rank > best) {
            best = rank;
            selection = &lane;
        }
    }
    const auto& lane = *selection;
    midiLane_ = str(lane, "id");
    w_.phrase->setMidiLane(result_, selection);
    w_.midiLane->setText(caption(midiLane_) + (lanes->size() > 1 ? "…" : ""));
    w_.midiLane->hint.name =
        caption(midiLane_) + "    " + midiLane_ +
        (lanes->size() > 1 ? "    Choose which MIDI lane to see under the notes." : "");
    canResetLane_ = lane.find("player_changed")->asBool();
    const bool reset = draft_.codeLanes.contains(midiLane_);
    w_.codeLane->setOn(reset);
    const auto alternative = lane.find(reset ? "played_events" : "code_events")->asInt();
    w_.codeLane->hint.name =
        std::string(reset ? "Bring back your lane" : "Use the program's lane") +
        (alternative
             ? " (" + std::to_string(alternative) + (alternative == 1 ? " change)" : " changes)")
             : " (empty)") +
        ". Other edits stay in place.";
    const auto info = description(lane);
    w_.midiInfo->setText(info + (canResetLane_ && !reset && lane.find("code_changed")->asBool()
                                     ? "   ·   Code changed"
                                     : ""));
    w_.midiInfo->hint.name =
        info +
        ". The reference voice follows the damper pedal. Use In mix to hear the track instrument.";
}
void MusicEditor::midiDisplay(bool ready) {
    auto show = [](ui::Node& node, bool visible) {
        if (node.visible == visible) return;
        node.visible = visible;
        node.relayout();
    };
    const bool visible =
        !draft_.env && !midiLane_.empty() && !draft_.source.empty() && !checkedSource_.empty();
    show(*w_.midiLane, visible);
    show(*w_.midiInfo, visible);
    show(*w_.codeLane, visible && canResetLane_ && draft_.keepEdits);
    // A press can first commit a number field and schedule a check. The
    // edited lane still belongs to the same guarded MIDI performance.
    enable(*w_.codeLane, ready);
    const auto* lanes = result_.find("midi_lanes");
    enable(*w_.midiLane, visible && ready && lanes && lanes->size() > 1);
}
void MusicEditor::midiMenu() {
    const auto* lanes = result_.find("midi_lanes");
    if (!lanes) return;
    std::vector<ui::MenuItem> items;
    for (const auto& lane : lanes->asArray()) {
        const auto id = str(lane, "id");
        items.push_back({caption(id), description(lane),
                         [this, id] {
                             if (publishing() || conflict_) return;
                             midiLane_ = id;
                             midiSelect();
                             refresh();
                         },
                         true, false, id == midiLane_});
    }
    popup(*w_.midiLane, std::move(items));
}
}  // namespace supple::gui
