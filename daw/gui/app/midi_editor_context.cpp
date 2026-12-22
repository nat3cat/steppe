// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A clip's and a take's own key and chords, edited from the strip over the roll (ADR-0098).
#include "clip_context_edit.h"
#include "midi_editor.h"
#include "midi_editor_internal.h"
#include "supple/model/context.h"
#include "supple/model/follow.h"
#include "supple/ui/controls.h"
#include "supple/ui/popup.h"
#include "supple/views/chord_field.h"
#include "take_follow.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace supple::gui {

using namespace midi_editor_detail;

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
    auto submit = [this, item = state_.item, beat](const std::string& typed) {
        const auto parts = views::splitKeyText(typed);
        if (!parts) {
            if (actions_.onError)
                actions_.onError("Key: '" + typed +
                                 "' is not a key: a tonic and a scale, "
                                 "Eb major or F# dorian");
            return false;
        }
        const auto clip = midiOwner(app_.head(), item);
        if (!clip || !clip->clip) return false;
        model::ContextPoint p;
        p.type = model::ContextType::Key;
        p.beat = beat;
        p.tonic = parts->first;
        p.scale = parts->second;
        return static_cast<bool>(setClipContext(withContextPoint(clip->clip->context, p)));
    };
    ui::openTextPrompt(root_, {.id = "midi-key-field",
                               .text = std::move(text),
                               .anchor = {at.x, at.y, 1, 1},
                               .submit = std::move(submit)});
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
    items.push_back(ui::MenuItem::divider());
    // The project's key and chords from the playhead, for the clip's length.
    const auto t = app_.transport().state();
    const double from = t ? t->beat : 0.0;
    add("Take from the project at bar " + std::to_string(tm.barBeat(from).bar), true, [this, from] {
        json::Value args = json::Value::object(), place = json::Value::object();
        args["clip"] = state_.item;
        place["at"] = std::max(0.0, from);
        args["context_at"] = std::move(place);
        (void)command("clip.set", std::move(args), {}, "Context");
    });
    add("Clear context", !clip.context.empty(), [this] { (void)setClipContext({}); });
    root_.openMenu("midi.context.menu", std::move(items), ui::Rect{at.x, at.y, 0, 0});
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
    const auto t = app_.transport().state();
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
    root_.openMenu("midi.key.menu", std::move(items), ui::Rect{at.x, at.y, 0, 0});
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
    auto submit = [this, contextBeat = *beat](const std::string& typed) {
        const auto parts = views::splitKeyText(typed);
        if (!parts) {
            if (actions_.onError)
                actions_.onError("Key: '" + typed +
                                 "' is not a key: a tonic and a scale, "
                                 "Eb major or F# dorian");
            return false;
        }
        const auto o = midiOwner(app_.head(), state_.item);
        if (!o || !o->take) return false;
        model::ContextPoint p;
        p.type = model::ContextType::Key;
        p.beat = contextBeat;
        p.tonic = parts->first;
        p.scale = parts->second;
        return static_cast<bool>(setTakeContext(withContextPoint(o->take->context, p)));
    };
    ui::openTextPrompt(root_, {.id = "midi-key-field",
                               .text = std::move(text),
                               .anchor = {at.x, at.y, 1, 1},
                               .submit = std::move(submit)});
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
    items.push_back(ui::MenuItem::divider());
    // The song's key and chords under the item: what a part written on the
    // timeline was written against.
    model::Id itemId = *model::Id::parse(state_.item);
    add("From the song's key and chords", true,
        [this, itemId] { (void)setTakeContext(songContextUnder(app_.head(), itemId)); });
    add("Clear the take's context", !take.context.empty(), [this] { (void)setTakeContext({}); });
    root_.openMenu("midi.take.context.menu", std::move(items), ui::Rect{at.x, at.y, 0, 0});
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

}  // namespace supple::gui
