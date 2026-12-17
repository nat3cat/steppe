// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A score can play a MIDI part through a recording. The two selectors
// travel independently through draft history and both pin to a written copy.
#include "music_editor.h"

#include <algorithm>
#include <cmath>
#include <set>
#include <utility>
#include "music_widgets.h"
#include "supple/ui/popup.h"
#include "supple/views/lanes.h"

namespace supple::gui {
using namespace music_ui;
namespace {
using model::Id;
using model::Kind;

const model::Item* sourceItem(const model::Session& s, Id id, bool midi) {
    const auto* item = s.items.find(id);
    const auto* take = item && item->activeTake ? s.takes.find(*item->activeTake) : nullptr;
    if (!take || !take->source || take->source->kind != (midi ? Kind::Midi : Kind::Media))
        return nullptr;
    return item;
}

std::string caption(const model::Session& s, Id id, bool midi) {
    const auto* item = sourceItem(s, id, midi);
    if (!item) return midi ? "Missing part" : "Missing recording";
    auto name = views::Lanes::itemLabel(s, *item);
    return name.empty() ? id.str() : name;
}

using music_draft::kSaved;
using music_draft::recipe;
}  // namespace

void MusicEditor::sourceActions() {
    auto choose = [this](const Value& v, Material kind) -> Status {
        if (v.isString()) {
            if (auto id = Id::parse(v.asString())) return fromItem(*id, kind);
        } else {
            for (const auto& selected : state_.selectedItems) {
                auto id = Id::parse(selected);
                if (id && sourceItem(app_.head(), *id, kind == Material::Part))
                    return fromItem(*id, kind);
            }
        }
        return Error("gui.music", kind == Material::Part
                                      ? "select a MIDI item to answer"
                                      : "select an audio item to use as material");
    };
    actions_.addUiFor("ui.music.sample", "Item: make music from audio", "item",
                      [choose](const Value& v) { return choose(v, Material::Recording); });
    actions_.addUiFor("ui.music.part", "Item: answer a MIDI part with music code", "item",
                      [choose](const Value& v) { return choose(v, Material::Part); });
}

Status MusicEditor::fromAudio(Id id) { return fromItem(id, Material::Recording); }
Status MusicEditor::fromPart(Id id) { return fromItem(id, Material::Part); }

Status MusicEditor::fromItem(Id id, Material kind) {
    if (publishing()) return show();
    const bool midi = kind == Material::Part;
    const auto& s = app_.head();
    const auto* item = sourceItem(s, id, midi);
    if (!item)
        return Error("gui.music", midi ? "choose an item with an active MIDI take"
                                       : "choose an item with an active audio take");
    SUPPLE_TRY(readExamples());
    const auto& list = examples_.asArray();
    const auto starter = std::find_if(list.begin(), list.end(), [midi](const auto& e) {
        return str(e, "name") == (midi ? "After the pedal" : "Turning tape");
    });
    if (starter == list.end()) return Error("gui.music", "the example is missing");
    Draft d;
    d.project = app_.projectGeneration();
    d.branch = app_.versions().branch();
    d.position = model::itemSpan(s, *item).startBeat;
    if (midi) {
        d.part = id.str();
        d.length = number(std::round(model::itemLengthBeats(s, *item) * 960.) / 960.);
    } else {
        d.input = id.str();
        const int bar = s.timeMap->barBeat(d.position).bar;
        d.length = number(s.timeMap->beatOfBar(bar + 1) - s.timeMap->beatOfBar(bar));
    }
    d.source = str(*starter, "source");
    d.name = str(*starter, "name");
    if (!draft_.dirty) {
        load(std::move(d));
        return show();
    }
    SUPPLE_TRY(show());
    replace([this, d = std::move(d)]() mutable { load(std::move(d)); });
    return {};
}

bool MusicEditor::followSources() { return sources_.follow(draft_, app_.head()); }

void MusicEditor::sourceLabels(bool ready) {
    auto name = [&](const std::string& selector, bool midi) -> std::string {
        if (conflict_) return "Unavailable";
        if (selector == "none") return "None";
        if (!midi && selector == "file") return "Instrument file";
        if (!midi && selector == "installed") return "Track sample";
        if (!selector.starts_with(kSaved)) {
            if (auto id = Id::parse(selector)) return caption(app_.head(), *id, midi);
            return "Unavailable";
        }
        if (!midi) return "Saved recording";
        if (checked_ && check_.part) {
            const auto& state = check_.part->status;
            if (state == "changed") return "Saved · changed";
            if (state == "missing") return "Saved · missing";
            if (state == "unavailable") return "Saved · unavailable";
        }
        return "Saved part";
    };
    w_.material->setText(name(draft_.input, false) + "…");
    w_.material->hint.name = draft_.input == "file"
                                 ? "Recording from " + draft_.voicePath +
                                       "    Write a take to keep a copy in the project."
                                 : "Read an audio item's source interval before effects. Choose "
                                   "Turning tape or Follow the "
                                   "hits to try it.";
    w_.part->setText(name(draft_.part, true) + "…");
    w_.part->hint.name =
        draft_.part.starts_with(kSaved)
            ? "This score keeps its own notes. Choose Update from the original to read the "
              "performance again."
            : "Read the played notes and pedal from a MIDI item. Try After the pedal.";
    enable(*w_.material, ready);
    enable(*w_.part, ready);
}

void MusicEditor::material(Material kind) {
    if (!valid() || publishing()) return;
    const bool midi = kind == Material::Part;
    const auto& s = app_.head();
    const auto& selector = midi ? draft_.part : draft_.input;
    std::vector<ui::MenuItem> items;
    auto add = [&](std::string value, std::string text, std::string where = {}) {
        auto& choice = items.emplace_back();
        choice.label = std::move(text);
        choice.run = [this, midi, value] {
            auto& target = midi ? draft_.part : draft_.input;
            if (!valid() || publishing() || target == value) return;
            remember();
            target = value;
            followSources();
            changed();
            schedule(Clock::now());
        };
        choice.checked = value == selector;
        choice.shortcut = std::move(where);
    };
    add("none", "None");
    if (!midi && !draft_.sampleInput.empty()) add("installed", "Track sample");
    if (!midi && !draft_.voicePath.empty()) {
        add("file", "Instrument file");
        if (chooseInstrument) {
            auto& locate = items.emplace_back();
            locate.label = "Locate instrument file…";
            locate.run = [this] { chooseVoiceFile(VoiceDialog::Locate); };
        }
    }
    auto saved = draft_.take ? draft_.take : draft_.drawing;
    if (selector.starts_with(kSaved))
        saved = Id::parse(std::string_view(selector).substr(kSaved.size()));
    std::set<Id> seen;
    if (const auto* r = saved ? recipe(s, *saved) : nullptr;
        r && (midi ? r->part.has_value() : r->input.has_value())) {
        add("saved:" + saved->str(), midi ? "Saved part" : "Saved recording");
        if (midi && r->part->item && sourceItem(s, *r->part->item, true)) {
            const auto original = *r->part->item;
            add(original.str(), "Update from " + caption(s, original, true), original.str());
            seen.insert(original);
        }
    }
    auto option = [&](Id id) {
        if (!seen.insert(id).second) return;
        const auto* item = sourceItem(s, id, midi);
        if (!item) return;
        const auto* track = s.tracks.find(item->track);
        const auto bar = s.timeMap->barBeat(model::itemSpan(s, *item).startBeat).bar;
        const auto where = (track && !track->name.empty() ? track->name : item->track.str()) +
                           "    Bar " + std::to_string(bar);
        add(id.str(), caption(s, id, midi) + "   ·   " + id.str(), where);
    };
    for (const auto& text : state_.selectedItems)
        if (auto id = Id::parse(text)) option(*id);
    for (const auto& item : s.items) option(item.id);
    if (items.size() == 1) {
        auto& empty = items.emplace_back();
        empty.label = midi ? "Add a MIDI item to use it here" : "Add an audio item to use it here";
        empty.enabled = false;
    }
    popup(midi ? *w_.part : *w_.material, std::move(items));
}
}  // namespace supple::gui
