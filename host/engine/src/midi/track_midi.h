// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A track's MIDI in the render plan: its stream, the sends between tracks and
// racks, and the FX chain as a MIDI bus.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "rack/rack_node.h"

namespace supple::engine::detail {

// MIDI sends (ADR-0068): preallocation on main, collection at the destination,
// and carrying voices and queues at adoption (audio thread, no cross-executor
// MIDI). A track's MIDI stream per block: beginTrackMidi (releases), its
// inputs into midiStage, finishTrackMidi (voice slots, midiPreFx/midiPostFx).
Status prepareRackMidi(Plan& p);
// The most item notes `events` hold at once, with a margin: voice storage.
std::size_t timelineVoiceBound(const std::vector<TimedEvent>& events);
// The most of `events`, which are sorted, within any `frames`.
std::size_t mostEventsWithin(const std::vector<TimedEvent>& events, std::int64_t frames);
void beginTrackMidi(Node& node, bool playing, bool hearDevice) SUPPLE_RT;
void rackTimelineEvents(Plan& plan, Node& node, NotesFeed& feed, std::int64_t pos,
                        std::uint32_t frames) SUPPLE_RT;
void finishTrackMidi(Node& node) SUPPLE_RT;
// A seek or restart: the stream holds nothing (its sends see a new epoch).
void resetTrackMidi(Node& node) SUPPLE_RT;
// Before a strip's put-back of the song's controllers at a `cut` it plays
// through: what its sends still hold of the song is over, and what a player who
// is not heard any more had moved goes to rest.
void leaveSends(Plan& p, Node& target, bool cut) SUPPLE_RT;
void addRackMidi(Plan& p, Node& target, std::int64_t pos, std::uint32_t frames,
                 bool playing) SUPPLE_RT;
// What a send from `tap` of `source` has passed on by the source's frame `at` and still holds
// there, in its order, before the send's channels. False: it can't be looked up in the song.
bool sentPast(const Plan& p, const Node& source, model::Tap tap, std::int64_t at,
              StreamPast& past) SUPPLE_RT;
void carryRackMidi(Plan& to, Plan& from, NodeClass toClass, NodeClass fromClass) SUPPLE_RT;
// The MIDI send of `old` (in `from`) that `edge` continues: the first in
// `old.in` order that sameSend accepts (carryRackMidi). kNoEdge: none.
std::size_t matchSend(const Plan& to, const Edge& edge, const Plan& from,
                      const Node& old) SUPPLE_RT;
bool sameSend(const Plan& to, const Edge& edge, const Plan& from, const Edge& old) SUPPLE_RT;
// The FX chain as a MIDI bus, in processNode: beginMidiBus before the note
// target's releases (which note-output stages run; which plug-ins join the
// stream, one that `plays` on from before the block; releases of what no
// longer reaches a stage; false: the pre-FX stream does not reach the note
// target), tellJoined for those that join and fillMidiBus after
// finishTrackMidi, feedMidiBus before and stageMidiBus after each stage,
// finishMidiBus (midiPostFx) after the chain.
// `beginsToHear`: whether the stage's plug-in, which can run, holds nothing of its notes: it is new
// here, or was reset. It counts as told from then on.
bool beginsToHear(Stage& st) SUPPLE_RT;
bool midiBusReaches(const Node& node, int part, std::size_t at) SUPPLE_RT;
bool beginMidiBus(Node& node, const void* self, bool plays) SUPPLE_RT;
void tellJoined(const Plan& p, Node& node, std::int64_t pos) SUPPLE_RT;
void fillMidiBus(Node& node) SUPPLE_RT;
void feedMidiBus(Node& node, Stage& st, std::size_t k) SUPPLE_RT;
void stageMidiBus(Node& node, Stage& st) SUPPLE_RT;
void finishMidiBus(Node& node) SUPPLE_RT;

}  // namespace supple::engine::detail
