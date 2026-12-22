// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The same pinned editor can draw one existing lane at a time. A copy
// always asks the engine for a fresh block. It never overwrites a neighbor.
#include "music/music_editor.h"

#include <algorithm>
#include "music/music_phrase.h"
#include "music/music_widgets.h"
#include "supple/ui/popup.h"
#include "supple/views/envelope_lane.h"

namespace supple::gui {
using namespace music_ui;
namespace {
bool supported(const model::Envelope& lane) {
    return model::mixerEnvelope(lane.target) && lane.target.param != "mute" &&
           lane.target.param != "pan_boost" && !lane.points.empty();
}
}  // namespace

Status MusicEditor::draw(model::Id target, double position, double length) {
    if (publishing()) return show();
    if (target.kind == model::Kind::AutoItem) return open(target.str());
    const auto* lane = app_.head().envelopes.find(target);
    if (!lane || !supported(*lane))
        return Error("gui.music", "Choose a volume, pan or width lane with a point.");
    if (draft_.dirty) {
        SUPPLE_TRY(show());
        if (valid() && draft_.env == target && !draft_.drawing && draft_.position == position)
            return {};
        const auto generation = app_.projectGeneration();
        const auto branch = app_.versions().branch();
        auto current = [this, generation, branch] {
            return app_.projectGeneration() == generation && app_.versions().branch() == branch;
        };
        std::vector<ui::MenuItem> choices{{"Continue original draft", {}, [] {}}};
        if (draft_.env)
            choices.push_back({"Move draft here", {}, [this, current, target, position] {
                                   if (current()) moveDrawing(target, position);
                               }});
        choices.push_back(
            {"Discard and start here…", {}, [this, current, target, position, length] {
                 replace([this, current, target, position, length] {
                     if (!current() || !app_.head().envelopes.contains(target))
                         return status("The chosen lane has changed.");
                     draft_.dirty = false;
                     if (auto s = draw(target, position, length); !s) {
                         draft_.dirty = true;
                         status(s.error().message);
                     }
                 });
             }});
        popup(*w_.menu, std::move(choices));
        return {};
    }
    SUPPLE_TRY(readExamples());
    const auto& first = gestures_.front();
    Draft d;
    d.project = app_.projectGeneration();
    d.branch = app_.versions().branch();
    d.env = target;
    d.position = std::max(0., position);
    d.length = number(length);
    d.source = first.source;
    d.name = first.name;
    load(std::move(d));
    return show();
}

std::string MusicEditor::laneName(model::Id id) const {
    const auto& s = app_.head();
    if (const auto* e = s.envelopes.find(id)) {
        auto title = views::laneTitle(*e, s);
        if (title.owner.empty() && e->target.object.kind == model::Kind::Track)
            title.owner = model::trackLabel(s, e->target.object);
        return title.headerText();
    }
    return "Missing lane";
}

bool MusicEditor::followLane() {
    const auto& s = app_.head();
    const auto& lane = s.envelopes.entry(*draft_.env)->value;
    const auto* t = s.tracks.find(lane->target.object);
    const bool locked = t && t->locked;
    bool updated = !drawings_.sameStorage(s.autoItems) || lane_ != lane || locked != laneLocked_;
    if (lane_ != lane) cover_ = false;
    lane_ = lane;
    laneLocked_ = locked;
    drawings_ = s.autoItems;
    if (draft_.drawing && draft_.base.get() != s.autoItems.find(*draft_.drawing)) {
        if (auto d = read(draft_.drawing->str())) {
            music_draft::followDrawing(draft_, *d);
            updated = true;
        }
    }
    return updated;
}

void MusicEditor::moveDrawing(model::Id env, double position) {
    if (publishing() || !draft_.env) return;
    const auto* e = app_.head().envelopes.find(env);
    if (!e || !supported(*e)) return status("Choose an available mixer lane.");
    auto d = draft_;
    music_draft::moveToProject(d, app_.projectGeneration(), app_.versions().branch());
    d.env = env;
    d.position = std::max(0., position);
    d.dirty = true;
    load(std::move(d), true);
}

void MusicEditor::copyDrawing() {
    if (publishing() || !draft_.env || app_.projectGeneration() != draft_.project ||
        app_.versions().branch() != draft_.branch)
        return;
    double length = 0;
    if (!parse(draft_.length, length) || length <= 0) return status("Choose a length first.");
    double from = draft_.position;
    if (const auto* current =
            draft_.drawing ? app_.head().autoItems.find(*draft_.drawing) : nullptr)
        from = current->position + current->length;
    std::vector<std::pair<double, double>> spans;
    for (const auto& item : app_.head().autoItems)
        if (item.value->envelope == draft_.env)
            spans.emplace_back(item.value->position, item.value->position + item.value->length);
    std::sort(spans.begin(), spans.end());
    for (auto [a, b] : spans) {
        if (from + length <= a + 1e-10) break;
        from = std::max(from, b);
    }
    moveDrawing(*draft_.env, from);
}

void MusicEditor::laneMenu() {
    std::vector<ui::MenuItem> rows;
    const auto position = draft_.position;
    for (const auto& e : app_.head().envelopes) {
        if (!supported(*e.value)) continue;
        rows.push_back({laneName(e.id), e.id.str(), [this, id = e.id, position] {
                            if (valid() && !draft_.pinned() && id != draft_.env)
                                moveDrawing(id, position);
                        }});
        rows.back().checked = e.id == draft_.env;
    }
    if (!rows.empty()) popup(*w_.target, std::move(rows));
}

void MusicEditor::laneActions(std::vector<ui::MenuItem>& items) {
    const bool same =
        app_.projectGeneration() == draft_.project && app_.versions().branch() == draft_.branch;
    items.push_back({"Keep code on a free span",
                     {},
                     [this] { copyDrawing(); },
                     same && app_.head().envelopes.contains(*draft_.env)});
    if (draft_.drawing && same) {
        items.push_back({"Reload drawing",
                         {},
                         [this] {
                             replace([this] {
                                 if (!draft_.drawing ||
                                     app_.projectGeneration() != draft_.project ||
                                     app_.versions().branch() != draft_.branch)
                                     return;
                                 auto d = read(draft_.drawing->str());
                                 if (d)
                                     load(std::move(*d));
                                 else
                                     status(d.error().message);
                             });
                         },
                         app_.head().autoItems.contains(*draft_.drawing)});
    }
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
