// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Whether a take is sound where it plays, before the effects of its track: audio, or MIDI with an
// instrument of its own.
#pragma once
#include <cstdint>
#include <string>

#include "supple/model/session.h"

namespace supple::model {
enum class Sounds : std::uint8_t { No, Yes, Unknown };

struct TakeSound {
    Sounds how = Sounds::No;
    std::string plugin;  // the one that decides it, if it is unknown
};
// From the project alone. It has to open the same on every computer, so the plug-ins installed here
// aren't asked: of one from elsewhere, a script or the script player it isn't known whether it
// plays the take's notes.
TakeSound takeSound(const Session& s, const Take& take);
}  // namespace supple::model
