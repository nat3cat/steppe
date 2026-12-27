// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Edits of whole objects: what an item, a track or a module owns leaves and
// arrives with it. They change only the transaction; whether an edit is
// allowed (locks, freezes, cycles) is the command's to check.
#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include "supple/model/session.h"

namespace supple::model {

// Takes with their FX, their place in a warp bundle and the MIDI no other take
// plays. The item or clip that lists them is the caller's to change.
void removeTakes(EditTxn& t, std::span<const Id> takes);
void removeItem(EditTxn& t, Id item);
void removeClip(EditTxn& t, Id clip);
// A plug-in, out of the chain it is in.
void removeFx(EditTxn& t, Id fx);
// A route; a channel it is the input of has none then.
void removeRoute(EditTxn& t, Id route);
// Makes `from` (hardware channels, a MIDI device or a rack's Out) the one input
// the channel records. The route it had stays and is redirected.
void setRecordInput(EditTxn& t, Id channel, RouteEnd from, std::optional<MidiRouting> midi = {});
// A module with its cables, its routes and its plug-in.
void removeModule(EditTxn& t, Id module);
void removeRack(EditTxn& t, Id rack);
// A track with its items, clips, FX and routes. Its racks are the caller's to
// remove or move first: another channel may hear them.
void removeTrack(EditTxn& t, Id track);

// Splits an item at a beat inside it ("item.split_range" elsewhere): it keeps
// its left part, and a new item, with copies of its takes, plays the rest.
Result<std::pair<Id, Id>> splitItem(EditTxn& t, Id item, double at);

// A new strip, at `index` among its parent's (by default the last); one without
// a parent joins the masters. Without a name it gets the next free one. `of`: as for
// EditTxn::create.
Id addTrack(EditTxn& t, Track track, std::optional<std::int64_t> index = {},
            std::optional<Id> of = {});

// A chain of plug-ins: a track's, its input chain, or a take's.
struct FxChain {
    Id owner;
    bool input = false;
    bool operator==(const FxChain&) const = default;
};
// The chain `fx` is in; a rack module's plug-in is in none.
std::optional<FxChain> chainOf(const EditTxn& t, Id fx);
std::optional<FxChain> chainOf(const Session& s, Id fx);
// What the pins of a chain's plug-ins can name (ADR-0020): the channels of the strip, of the
// file a take plays, or of the input a track records; never fewer than two.
struct PinPlace {
    enum class Kind : std::uint8_t { Track, Take, Input } kind = Kind::Track;
    int channels = 2;
    const char* what() const {
        return kind == Kind::Track ? "track" : kind == Kind::Take ? "take" : "input";
    }
};
PinPlace pinPlace(const Session& s, const FxChain& chain);
std::vector<Id> chainFx(const EditTxn& t, const FxChain& chain);
// Puts `fx`, which is in no chain, at `index` (0-based; by default the end):
// "fx.index" past the end.
Status insertFx(EditTxn& t, const FxChain& chain, Id fx, std::optional<std::int64_t> index = {});
void takeOutFx(EditTxn& t, Id fx);

}  // namespace supple::model
