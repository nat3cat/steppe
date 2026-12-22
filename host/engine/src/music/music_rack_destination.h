// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// music.write {rack}: generated notes for a rack's Notes module
// (docs/specs/music-racks.md#write-notes-for-a-rack).
#pragma once

#include "music/music_publish.h"

namespace supple::engine::music_code {
// Resolve `selector`, a Notes module (mo_N) or a rack (rk_N) holding exactly
// one, on work.snapshot. Sets work.rack and either work.track (the module's
// source or home channel) or work.newTrack (a new channel routed into it).
Status bindRack(Request& work, const std::string& selector, bool newTrack);
// Before rendering: a rack plays notes, so the score must write MIDI.
Status rackPlaysNotes(const Request& work, const music::Score& score);
// At publication, on the model thread: the module still listens as resolved.
Status rackCurrent(const model::Session& now, const Request& work);
// Within the transaction that made `track`: a MIDI route from it into the
// module. Returns the route id.
Result<Id> wireRack(cmd::Dispatcher& bus, const cmd::Origin& origin, const RackFeed& feed,
                    Id track);
// The write result's `rack` member.
json::Value describeRack(const RackFeed& feed, std::optional<Id> route);
}  // namespace supple::engine::music_code
