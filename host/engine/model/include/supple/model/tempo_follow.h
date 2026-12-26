// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Audio that keeps its place in the beats when the tempo changes.
#pragma once

#include <optional>
#include <vector>

#include "supple/model/session.h"

namespace supple::model {

// The length of an audio clip in beats at the song's first tempo, if it is a whole number of
// them: such a clip is a loop in time, and any other plays at its own speed.
std::optional<double> clipWholeBeats(const Session& s, const Clip& clip);

struct TempoFollowed {
    // The items placed in beats and the clips of whole beats whose audio another tempo made
    // longer or shorter than they are.
    std::vector<Id> changed;
    // Of those: stretched evenly although the tempo changes inside them, since they loop or
    // don't keep their pitch, so that only their ends are in time.
    std::vector<Id> evenly;
    // Of those: they would have to play faster or slower than a take can, and are left alone.
    std::vector<Id> beyond;
};

// `t` changed the tempo map of `before`. Its items in beats have other lengths in seconds since.
// Stretches their audio takes and fades by as much, also where the tempo changes inside an item,
// so that each beat plays the audio it did. A clip of whole beats stays as many beats long. Items
// placed or measured in time are left alone; a lock keeps an item's beats, which this does too.
TempoFollowed followTempo(EditTxn& t, const Session& before);
// The items and clips it would stretch, untouched.
std::vector<Id> offTempo(const EditTxn& t, const Session& before);
// Warp peers that the tempo leaves apart, since some are placed in beats and some in time: each
// stays with those that are still where it is. Their items, in order.
std::vector<Id> partPeers(EditTxn& t);

}  // namespace supple::model
