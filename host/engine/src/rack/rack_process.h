// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include <cstdint>
#include <vector>

#include "rack/rack_node.h"

namespace supple::engine::detail {

// Sorted, preallocated module lists. Release dropped instances only after
// joining the old job; claim free instances atomically, without waiting.
void adoptRackModules(const std::vector<rack::Instance*>* previous,
                      const std::vector<rack::Instance*>* next, const void* self) SUPPLE_RT;
void claimRackModules(const std::vector<rack::Instance*>& next, const void* self) SUPPLE_RT;

// The clip launcher for a Notes feed (clip_player.cpp): its source track's
// MIDI clips, compiled after its timeline events (main thread); the feed's
// player for a clip (-1: none, an audio clip); a launch applied at the
// rack's switch; this block's clip events into feed.clipEvents.
void compileFeedClips(Plan& p, NotesFeed& feed, const Session& s);
int playerOf(const NotesFeed& feed, Id clip) SUPPLE_RT;
void applyFeedLaunch(NotesFeed& feed, LaunchState::Kind kind, Id clip, std::int64_t anchorSample,
                     double anchorBeat) SUPPLE_RT;
void feedClipMidi(Plan& p, const Node& rack, NotesFeed& feed, std::int64_t pos,
                  std::uint32_t frames) SUPPLE_RT;
// On a playrate plan, while anything but the arrangement holds the source
// track: the clip's notes into the feed's stage, as rateLaunchMidi.
void feedRateMidi(Plan& p, const Node& rack, NotesFeed& feed, std::int64_t pos,
                  std::uint32_t frames) SUPPLE_RT;

// A block in which none of its modules run: it plays silence, sends no notes, and its Mod Outs hold
// (ADR-0096).
void waitRack(Plan& p, Node& n, std::uint32_t frames) SUPPLE_RT;
// One block of a rack node (processNode's for racks).
bool processRack(Plan& p, Node& n, std::int64_t pos, std::uint32_t frames,
                 const host::Transport& transport, const void* self) SUPPLE_RT;
// Cursors to `pos`, for one of:
enum class RackLocate : std::uint8_t {
    // An executor takes the node over, or its plan changes: what is held stays.
    Continue,
    // A loop wrap ends held notes and keeps the modules' history. Where someone
    // holds a note, only the song's end.
    Wrap,
    // One on a playrate plan falls inside a block, which has ended the feeds'
    // notes there and started the loop start's (rackTimelineEvents).
    RateWrap,
    // A seek or a play from a position, where plug-ins are reset, also starts
    // every module afresh, once the executor owns them.
    Seek,
    // One, or a stop, in a rack someone is heard through: the modules play on.
    // The song's notes end, and what keeps time with it begins there.
    RingOn
};
void locateRack(Node& n, std::int64_t pos, RackLocate how) SUPPLE_RT;

}  // namespace supple::engine::detail
