// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "midi/midi_target.h"

#include "commands/command_helpers.h"
#include "commands/owner_args.h"
#include "supple/model/active_take.h"
#include "supple/model/source_mapping.h"

namespace supple::engine::detail {

bool followingTake(const model::Session& s, model::Id owner) {
    const model::Item* item = s.items.find(owner);
    const model::Take* take = model::activeTake(s, item);
    return take && take->follow != model::ClipFollow::None;
}

// An item's beats count from its start, a clip's from its own.
Result<MidiTarget> midiTarget(const model::Session& s, const std::string& text) {
    auto id = Id::parse(text);
    const bool clip = id && id->kind == model::Kind::Clip && s.clips.contains(*id);
    const model::Item* it = id && id->kind == model::Kind::Item ? s.items.find(*id) : nullptr;
    if (!it && !clip)
        return Error(id && id->kind == model::Kind::Clip ? unknownCode<model::Clip>()
                                                         : unknownCode<model::Item>(),
                     "no " + text, "/item",
                     "use an item id from track.list or item.add, or a clip id from "
                     "session.describe");
    const auto active = ownerActiveTake(s, *id);
    const model::Take* take = active ? s.takes.find(*active) : nullptr;
    if (!take || !take->source || take->source->kind != model::Kind::Midi)
        return Error("midi.not_midi", text + " has no MIDI take", "/item",
                     "use item.add with notation to create a MIDI item");
    const model::MidiSource* midi = s.midi.find(*take->source);
    if (!midi)
        return Error("midi.unknown", take->source->str() + " is missing from the model", "/item",
                     "load a project containing the item's MIDI source, or recreate the item with "
                     "item.add notation");
    MidiTarget t{*id, *active, *take->source, midi, {}};
    t.frame.ppq = midi->sequence.ppq;
    t.frame.offset = take->startOffset;
    t.frame.rate = take->playrate > 0 ? take->playrate : 1.0;
    t.frame.itemPosition = ownerStartBeat(s, *id);
    t.frame.clip = clip;
    const double cycle = midi->sequence.ppq > 0
                             ? static_cast<double>(midi->sequence.length) / midi->sequence.ppq
                             : 0.0;
    if (it && it->loop && cycle > 0)
        t.frame.shift =
            (take->startOffset -
             model::SourceBeatMapping{take->startOffset, 1.0, cycle}.sourceOffset(true)) /
            t.frame.rate;
    return t;
}

}  // namespace supple::engine::detail
