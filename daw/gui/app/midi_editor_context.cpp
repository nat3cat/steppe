// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The open clip's or item take's own key and chords (ADR-0098), edited from
// the strip over the roll. Beats here are the strip's: project beats over an
// item, whose repeats of a looped context all edit its one period, and roll
// beats over a clip, which shows its first pass.
#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "clip_context_edit.h"
#include "midi_editor.h"
#include "midi_editor_internal.h"
#include "supple/model/context.h"
#include "supple/model/follow.h"
#include "supple/ui/controls.h"
#include "supple/ui/popup.h"
#include "supple/views/chord_field.h"
#include "take_follow.h"

namespace supple::gui {

using namespace midi_editor_detail;

namespace {

using model::ContextPoint;
using model::ContextType;

constexpr double kTick = 1.0 / 960.0;  // context points lie on this grid

const std::vector<ContextPoint>& pointsOf(const MidiOwner& owner) {
    return owner.clip ? owner.clip->context : owner.take->context;
}

// The point a gesture at context beat `beat` means: the one that starts there
// on a clip, whose points are drawn once each; the one holding there on a
// take, whose first point is also drawn from the item's start.
const ContextPoint* pointAt(const MidiOwner& owner, ContextType type, double beat) {
    const auto& points = pointsOf(owner);
    if (!owner.clip)
        return type == ContextType::Chord ? model::contextChordPointAt(points, beat)
                                          : model::contextKeyPointAt(points, beat);
    const auto at = std::ranges::find_if(points, [&](const ContextPoint& p) {
        return p.type == type && std::abs(p.beat - beat) < kTick / 2;
    });
    return at == points.end() ? nullptr : &*at;
}

}  // namespace

std::optional<MidiOwner> MidiEditor::contextOwner() const {
    auto owner = midiOwner(app_.head(), state_.item);
    if (!owner || !owner->take) return std::nullopt;
    if (!owner->clip && !model::takeIsMidi(*owner->take)) return std::nullopt;
    return owner;
}

std::optional<double> MidiEditor::contextBeatAt(double stripBeat) const {
    const auto owner = contextOwner();
    if (!owner) return std::nullopt;
    if (state_.audio) return 0.0;  // an audio clip holds one point, a key at its start
    if (owner->clip) {
        const ClipContextAxis axis = clipContextAxis(*owner->clip);
        const double beat = stripBeat - axis.from;
        if (!axis.looping || (beat >= -1e-9 && beat < axis.shownEnd() - 1e-9))
            return std::max(0.0, beat);
        return std::nullopt;
    }
    const auto place = model::placeAt(app_.head(), owner->id, stripBeat);
    if (!place) return std::nullopt;
    const double beat = std::max(0.0, std::round(place->contextBeat / kTick) * kTick);
    const auto& period = owner->take->contextPeriod;
    return period && beat >= *period - 1e-9 ? 0.0 : beat;
}

std::optional<double> MidiEditor::contextLandingAt(double stripBeat) {
    const auto beat = contextBeatAt(stripBeat);
    if (!beat && state_.clip)
        refuse(
            "Context: a looped clip's key and chords go inside its loop, "
            "the part of the roll they are shown over");
    return beat;
}

Status MidiEditor::setContext(const std::vector<ContextPoint>& points) {
    const model::Session& head = app_.head();
    const auto owner = contextOwner();
    if (!owner) return Error("gui.midi", "no clip or item take is open", "/item");
    auto args = json::Value::object();
    if (!owner->clip) {
        args["take"] = owner->takeId->str();
        args["context"] = takeLeadSheet(head, *owner->item, *owner->take, points);
        return command("take.set", std::move(args), {}, "Context");
    }
    // An audio clip's length is in seconds: its text is bar 1 only.
    args["clip"] = state_.item;
    args["context"] =
        clipLeadSheet(points, *head.timeMap, state_.audio ? 0.0 : owner->clip->length);
    return command("clip.set", std::move(args), {}, "Context");
}

Status MidiEditor::setContextPoint(const ContextPoint& point, bool remove) {
    const auto owner = contextOwner();
    return setContext(owner ? withContextPoint(pointsOf(*owner), point, remove)
                            : std::vector<ContextPoint>{});
}

void MidiEditor::moveContextPoint(ContextType type, double from, double to, bool copy) {
    const auto owner = contextOwner();
    const auto start = contextBeatAt(from);
    const ContextPoint* held = owner && start ? pointAt(*owner, type, *start) : nullptr;
    if (!held) return;
    const auto landing = contextLandingAt(std::max(state_.itemPosition, to));
    if (!landing) return;
    ContextPoint moved = *held;
    moved.beat = *landing;
    auto points =
        copy ? pointsOf(*owner) : withContextPoint(pointsOf(*owner), *held, /*remove=*/true);
    (void)setContext(withContextPoint(std::move(points), moved));
}

void MidiEditor::editSongChord(double beat, ui::Point at) {
    views::openChordField(
        root_,
        {.session = [this]() -> const model::Session& { return app_.head(); },
         .run =
             [this](const std::string& command, json::Value args) {
                 auto r = dispatcher_.execute({command, std::move(args), kOrigin});
                 if (!r) refuse("Chord: " + r.error().message);
                 return static_cast<bool>(r);
             },
         .xAt = [this](double b) { return static_cast<BarStrip*>(bars_)->chordX(b); }},
        beat, at);
}

void MidiEditor::editContextChord(double beat, ui::Point at) {
    views::ChordFieldHost host;
    host.session = [this]() -> const model::Session& { return app_.head(); };
    host.xAt = [this](double b) { return static_cast<BarStrip*>(bars_)->chordX(b); };
    host.symbolAt = [this](double b) {
        const auto owner = contextOwner();
        const auto place = contextBeatAt(b);
        const ContextPoint* chord =
            owner && place ? pointAt(*owner, ContextType::Chord, *place) : nullptr;
        return chord ? chord->symbol : std::string();
    };
    // The field writes chord.set {at, symbol}: here a point of the context.
    host.run = [this, item = state_.item](const std::string& command, json::Value args) {
        const auto owner = contextOwner();
        if (command != "chord.set" || !owner || state_.item != item) return false;
        const auto place = contextLandingAt(args["at"].asDouble());
        if (!place) return false;
        ContextPoint chord;
        chord.type = ContextType::Chord;
        chord.beat = *place;
        chord.symbol = args["symbol"].asString();
        if (const ContextPoint* held = pointAt(*owner, ContextType::Chord, *place);
            held && std::abs(held->beat - *place) < kTick)
            chord.beat = held->beat;  // the one the field was opened on
        return static_cast<bool>(setContextPoint(chord));
    };
    views::openChordField(root_, std::move(host), beat, at);
}

void MidiEditor::editContextKey(double beat, ui::Point at) {
    const model::Session& head = app_.head();
    const auto owner = contextOwner();
    const auto place = contextBeatAt(beat);
    if (!owner || !place) return;
    // It starts from the key holding there, else the song's (at its start for
    // a clip, which has no place), else C major.
    const ContextPoint* key = owner->clip ? model::keyPointAt(*owner->clip, *place)
                                          : model::contextKeyPointAt(owner->take->context, *place);
    if (!key)
        if (const auto song = model::keyPointAt(head, owner->clip ? 0.0 : beat))
            key = head.context.find(*song);
    ui::openTextPrompt(
        root_, {.id = "midi-key-field",
                .text = key ? model::keyWords(*key) : "C major",
                .anchor = {at.x, at.y, 1, 1},
                .submit = [this, item = state_.item, place = *place](const std::string& typed) {
                    const auto parts = views::splitKeyText(typed);
                    if (!parts) {
                        refuse("Key: '" + typed +
                               "' is not a key: a tonic and a scale, Eb major or F# dorian");
                        return false;
                    }
                    if (state_.item != item) return false;
                    ContextPoint point;
                    point.type = ContextType::Key;
                    point.beat = place;
                    point.tonic = parts->first;
                    point.scale = parts->second;
                    return static_cast<bool>(setContextPoint(point));
                }});
}

// Remove key, where one starts at strip beat `beat`.
void MidiEditor::addRemoveKeyRow(std::vector<ui::MenuItem>& items, double beat) {
    const auto owner = contextOwner();
    const auto place = contextBeatAt(beat);
    const ContextPoint* key = owner && place ? pointAt(*owner, ContextType::Key, *place) : nullptr;
    if (key && std::abs(key->beat - *place) < kTick)
        items.push_back({.label = "Remove key " + model::keyWords(*key),
                         .run = [this, gone = *key] { (void)setContextPoint(gone, true); }});
}

// The project's key and chords from the playhead, for a clip's length.
void MidiEditor::addFromProjectRow(std::vector<ui::MenuItem>& items) {
    const auto transport = app_.transport().state();
    const double from = std::max(0.0, transport ? transport->beat : 0.0);
    const int bar = app_.head().timeMap->barBeat(from).bar;
    items.push_back(
        {.label = "Take from the project at bar " + std::to_string(bar), .run = [this, from] {
             (void)command(
                 "clip.set",
                 json::Value::object(
                     {{"clip", state_.item}, {"context_at", json::Value::object({{"at", from}})}}),
                 {}, "Context");
         }});
}

void MidiEditor::openContextMenu(double beat, std::optional<double> chord, ui::Point at) {
    const auto owner = contextOwner();
    if (!owner) return;
    const time::TimeMap& map = *app_.head().timeMap;
    // A key goes at the start of the bar under the pointer, or at the start
    // of the item or clip when that bar began before it (or, on a looped
    // clip, lies past the pass shown).
    const double start = owner->clip ? state_.contextShift : state_.itemPosition;
    const double origin = owner->clip ? start : 0.0;  // where bar 1 is
    double bar = origin + map.beatOfBar(map.barBeat(std::max(0.0, beat - origin)).bar);
    if (bar < start || (owner->clip && bar >= state_.contextEnd)) bar = start;
    const std::string key =
        bar <= start + 1e-9 ? "Key…"
                            : "Key at bar " + std::to_string(map.barBeat(bar - origin).bar) + "…";
    std::vector<ui::MenuItem> items;
    items.push_back({.label = key, .run = [this, bar, at] { editContextKey(bar, at); }});
    items.push_back({.label = "Chord…", .run = [this, at, place = chord.value_or(beat)] {
                         editContextChord(place, at);
                     }});
    addRemoveKeyRow(items, bar);
    const auto place = chord ? contextBeatAt(*chord) : std::nullopt;
    if (const ContextPoint* gone = place ? pointAt(*owner, ContextType::Chord, *place) : nullptr)
        items.push_back(
            {.label = "Remove chord" + (gone->symbol.empty() ? std::string() : " " + gone->symbol),
             .run = [this, gone = *gone] { (void)setContextPoint(gone, true); }});
    items.push_back(ui::MenuItem::divider());
    if (owner->clip)
        addFromProjectRow(items);
    else  // what a part written on the timeline was written against
        items.push_back({.label = "From the song's key and chords", .run = [this, id = owner->id] {
                             (void)setContext(songContextUnder(app_.head(), id));
                         }});
    items.push_back({.label = owner->clip ? "Clear context" : "Clear the take's context",
                     .run = [this] { (void)setContext({}); },
                     .enabled = !pointsOf(*owner).empty()});
    root_.openMenu("midi.context.menu", std::move(items), ui::Rect{at.x, at.y, 0, 0});
}

void MidiEditor::openAudioKeyMenu() {
    if (!contextOwner() || !keyButton_) return;
    const ui::Rect b = keyButton_->bounds();
    const ui::Point at{b.x, b.bottom()};
    std::vector<ui::MenuItem> items;
    items.push_back({.label = "Key…", .run = [this, at] { editContextKey(0, at); }});
    addRemoveKeyRow(items, 0);
    addFromProjectRow(items);
    root_.openMenu("midi.key.menu", std::move(items), ui::Rect{at.x, at.y, 0, 0});
}

}  // namespace supple::gui
