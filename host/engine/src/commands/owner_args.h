// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Commands on a take take the item or the clip that holds it (ADR-0097).
#pragma once

#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "supple/base/result.h"
#include "supple/model/session.h"
#include "supple/schema/schema.h"

namespace supple::engine {

// The `item` argument of a content command, which takes an item or a clip;
// merges remap both kinds.
schema::Schema<std::string> ownerIdArg(const char* what = "Item or clip");
// The `item` argument of a timeline command: a clip's id is accepted only so
// that refuseClip can say what to use instead.
schema::Schema<std::string> timelineItemArg();
// The `gain_db` of an item, a take or a clip.
schema::Schema<double> contentGainArg();
// An item or a clip by id, else it.unknown or cl.unknown with candidates.
Result<model::Id> existingOwner(const model::Session& s, const std::string& text,
                                const std::string& path);
// item.kind when `text` names a clip: timeline commands place material in
// time, and a clip has no place in time. `instead` is the hint.
Status refuseClip(const std::string& text, const std::string& path, const std::string& instead);
// item.kind for the first clip among `ids` (at path/k).
Status refuseClipIds(const std::vector<model::Id>& ids, const std::string& path,
                     const std::string& instead);
// An owner's active take, if any.
std::optional<model::Id> ownerActiveTake(const model::Session& s, model::Id owner);
// Edits an owner's takes and active take.
void modifyOwnerTakes(
    model::EditTxn& t, model::Id owner,
    const std::function<void(std::vector<model::Id>&, std::optional<model::Id>&)>& f);
// Where an owner's content starts, in beats: an item's start, 0 for a clip.
double ownerStartBeat(const model::Session& s, model::Id owner);
// The kind of the clip holding `take`, or nullopt when an item holds it.
std::optional<model::ClipKind> clipKindOfTake(const model::Session& s, model::Id take);
// The kind of the clip whose take's FX `fx` is, or nullopt for any other FX.
// Its envelopes are in clip time, as the take's own.
std::optional<model::ClipKind> clipKindOfFx(const model::Session& s, model::Id fx);

}  // namespace supple::engine
