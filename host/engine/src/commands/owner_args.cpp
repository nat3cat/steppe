// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "commands/owner_args.h"

#include "commands/command_helpers.h"
#include "supple/model/take_owner.h"

namespace supple::engine {
schema::Schema<std::string> ownerIdArg(const char* what) {
    return schema::string()
        .pattern("^(it|cl)_[0-9]+$", "item or clip id")
        .doc(std::string(what) + " id, e.g. \"it_1\" or \"cl_1\".");
}

schema::Schema<std::string> timelineItemArg() {
    return schema::string()
        .pattern("^(it|cl)_[0-9]+$", "item id")
        .doc("Item id, e.g. \"it_1\" (a clip's id is refused with item.kind).");
}

schema::Schema<double> contentGainArg() {
    return schema::number()
        .range(model::kSilenceDb, 24)
        .unit(units::Unit::dB)
        .doc(
            "On MIDI it is on the velocities, by 10^(dB/20), and what that does is up to the "
            "instrument. A take with an instrument of its own is made louder or softer itself.");
}

Result<Id> existingOwner(const model::Session& s, const std::string& text,
                         const std::string& path) {
    const auto id = Id::parse(text);
    if (id && id->kind == model::Kind::Clip) return existing<model::Clip>(s, text, path);
    return existing<model::Item>(s, text, path);
}

Status refuseClip(const std::string& text, const std::string& path, const std::string& instead) {
    const auto id = Id::parse(text);
    if (id && id->kind == model::Kind::Clip)
        return Error("item.kind", text + " is a clip, and this command places items in time", path,
                     instead);
    return {};
}

Status refuseClipIds(const std::vector<Id>& ids, const std::string& path,
                     const std::string& instead) {
    for (std::size_t k = 0; k < ids.size(); ++k)
        SUPPLE_TRY(refuseClip(ids[k].str(), path + "/" + std::to_string(k), instead));
    return {};
}

std::optional<Id> ownerActiveTake(const model::Session& s, Id owner) {
    if (const model::Item* it = s.items.find(owner)) return it->activeTake;
    if (const model::Clip* c = s.clips.find(owner)) return c->activeTake;
    return std::nullopt;
}

void modifyOwnerTakes(model::EditTxn& t, Id owner,
                      const std::function<void(std::vector<Id>&, std::optional<Id>&)>& f) {
    if (owner.kind == model::Kind::Clip)
        t.modify<model::Clip>(owner, [&](model::Clip& c) { f(c.takes, c.activeTake); });
    else
        t.modify<model::Item>(owner, [&](model::Item& it) { f(it.takes, it.activeTake); });
}

double ownerStartBeat(const model::Session& s, Id owner) {
    if (const model::Item* it = s.items.find(owner)) return model::itemSpan(s, *it).startBeat;
    return 0;
}

std::optional<model::ClipKind> clipKindOfTake(const model::Session& s, Id take) {
    const auto owner = model::takeOwner(s, take);
    if (!owner || owner->kind != model::Kind::Clip) return std::nullopt;
    return s.clips.find(*owner)->kind;
}

std::optional<model::ClipKind> clipKindOfFx(const model::Session& s, Id fx) {
    if (fx.kind != model::Kind::Fx) return std::nullopt;
    for (const auto& e : s.takes)
        if (std::find(e.value->chain.begin(), e.value->chain.end(), fx) != e.value->chain.end())
            return clipKindOfTake(s, e.id);
    return std::nullopt;
}

}  // namespace supple::engine
