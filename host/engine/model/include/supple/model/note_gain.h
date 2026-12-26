// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What a gain does to notes. A take that has no instrument of its own is no
// signal yet where its gain applies, so its notes are struck softer or harder.
#pragma once

#include <algorithm>
#include <cmath>

#include "supple/model/objects.h"

namespace supple::model {

// The factor on the velocities of a MIDI take in an item or a clip of `ownerDb`. 0 is silence.
inline double noteGain(double ownerDb, const Take& take) {
    if (ownerDb <= kSilenceDb || take.gainDb <= kSilenceDb) return 0;
    return ownerDb == 0 && take.gainDb == 0 ? 1 : std::pow(10.0, (ownerDb + take.gainDb) / 20.0);
}

// The strength, 0 to 1, that a note of `velocity` is struck with under a gain that isn't silence.
// It stays a note however low the gain: velocity 0 would end one.
inline double noteStrength(int velocity, double gain) {
    if (gain == 1) return velocity / 127.0;
    return std::clamp(velocity * gain, 1.0, 127.0) / 127.0;
}

// Whether the fades of an item that plays `take` are heard. Notes for the track's instrument have
// none. An item that plays nothing keeps its own.
inline bool playsFades(const Take* take) {
    return !take || !take->source || take->source->kind != Kind::Midi || !take->chain.empty();
}

}  // namespace supple::model
