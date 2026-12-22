// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What the hit, stretch and quantize commands take, and what they refuse.
#pragma once

#include <string>
#include <utility>
#include <vector>

#include "commands/command_validation.h"
#include "supple/cmd/bus.h"
#include "supple/model/session.h"

namespace supple::engine {

// An unlocked take with an audio source.
Result<model::Id> audioTake(const model::Session& s, const std::string& text);
// Unlocked items, each once, whose active takes are audio.
Result<std::vector<model::Id>> audioItems(const model::Session& s,
                                          const std::vector<std::string>& names);
// The item that plays `take`; null for a clip's.
const model::Item* itemOfTake(const model::Session& s, model::Id take);
// Only a take of an item that does not loop warps, and only with its pitch kept.
Status checkWarpable(const model::Session& s, model::Id take);
// Takes `take` out of its warp bundle, which needs two members to stay one.
void leaveWarpBundle(model::EditTxn& t, const model::Session& s, model::Id take);

// Registers a command with the tags and errors these share.
template <class Args, class Output>
void addAudioCommand(cmd::Registry& registry, cmd::Command<Args, Output> command) {
    command.tags = {"audio", "warp"};
    command.errors = {
        {"audio.*", "invalid, absent or stale source hits or incompatible items",
         "detect current audio hits; align item spans and use a finer grid or lower strength"},
        {"warp.*", "unsupported map, mode, bundle or preparation budget",
         "use nonlooped Signalsmith pitch preservation and ordered anchors; include all peers or "
         "detach"},
        {"item.locked", "a target item or warp peer is locked",
         "unlock the affected item with item.set"},
        {"take.unknown", "the take no longer exists", "choose a current take from take.list"}};
    addChecked(registry, std::move(command));
}

}  // namespace supple::engine
