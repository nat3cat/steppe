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

const model::MusicRecipe* recipe(const model::Session& s, Id id) {
    if (id.kind == Kind::Take) {
        const auto* take = s.takes.find(id);
        return take && take->music ? &*take->music : nullptr;
    }
    const auto* drawing = id.kind == Kind::AutoItem ? s.autoItems.find(id) : nullptr;
    return drawing && drawing->music ? &*drawing->music : nullptr;
}

std::string caption(const model::Session& s, Id id, bool midi) {
    const auto* item = sourceItem(s, id, midi);
    if (!item) return midi ? "Missing part" : "Missing recording";
    auto name = views::Lanes::itemLabel(s, *item);
    return name.empty() ? id.str() : name;
}

constexpr std::string_view kSaved = "saved:";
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

// A fader move is no reason to read an entire MIDI sequence. Watch just the
// saved recipe, its original item and the active source, including pool edits.
bool MusicEditor::followSources() {
    const auto& s = app_.head();
    auto watch = [&](const std::string& selector, bool midi, SourceVersion& last) {
        SourceVersion v;
        const bool saved = selector.starts_with(kSaved);
        auto id = Id::parse(std::string_view(selector).substr(saved ? kSaved.size() : 0));
        if (saved && id) {
            if (id->kind == Kind::Take) {
                if (const auto* t = s.takes.entry(*id)) v.binding = t->rev;
            } else if (const auto* a = s.autoItems.entry(*id))
                v.binding = a->rev;
            const auto* r = recipe(s, *id);
            id = midi && r && r->part ? std::optional(r->part->item) : std::nullopt;
        }
        const auto* item = id ? s.items.entry(*id) : nullptr;
        if (item) {
            v.item = item->rev;
            const auto* take =
                item->value->activeTake ? s.takes.entry(*item->value->activeTake) : nullptr;
            if (take) {
                v.take = take->rev;
                if (midi && take->value->source)
                    if (const auto* source = s.midi.entry(*take->value->source))
                        v.midi = source->rev;
            }
        }
        return std::exchange(last, v) != v;
    };
    bool recheck = watch(draft_.input, false, recordingRev_);
    recheck |= watch(draft_.part, true, partRev_);
    return recheck;
}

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
        if (const auto* part = result_.find("part"); checked_ && part) {
            const auto state = str(*part, "status");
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
    if (!midi && draft_.sampleFx) add("installed", "Track sample", draft_.sampleFx->str());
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
        if (midi && sourceItem(s, r->part->item, true)) {
            const auto original = r->part->item;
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

void MusicEditor::keepSources(Draft& next) const {
    auto keep = [&](const std::string& source, std::string& dest) {
        if (source.starts_with(kSaved)) {
            auto id = Id::parse(std::string_view(source).substr(kSaved.size()));
            if (!id || !recipe(app_.head(), *id)) return;
        }
        dest = source;
    };
    next.sampleFx = draft_.sampleFx;
    next.sampleGuard = draft_.sampleGuard;
    next.voicePath = draft_.voicePath;
    next.voiceHash = draft_.voiceHash;
    keep(draft_.input, next.input);
    keep(draft_.part, next.part);
}

// Writing pins the current choices. Undoing a later code edit must not
// reconnect that draft to a piano roll that may have changed since the write.
void MusicEditor::pinSources(const Sources& written, const Sources& saved) {
    auto pin = [&](Sources& x) {
        if (x.input == written.input &&
            (written.input != "file" ||
             (x.voicePath == written.voicePath && x.voiceHash == written.voiceHash))) {
            x.input = saved.input;
            x.voicePath.clear();
            x.voiceHash.clear();
            x.sampleFx.reset();
            x.sampleGuard.clear();
        }
        if (x.part == written.part) x.part = saved.part;
    };
    pin(draft_);
    for (auto& change : undo_) pin(change.content);
    for (auto& change : redo_) pin(change.content);
}
}  // namespace supple::gui
