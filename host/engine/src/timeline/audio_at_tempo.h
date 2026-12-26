// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What a command that changes the tempo does with audio placed in beats.
#pragma once

#include <cstdint>

#include "supple/cmd/bus.h"
#include "supple/model/session.h"
#include "supple/schema/schema.h"

namespace supple::engine {

enum class AudioAtTempo : std::uint8_t { Keep, Stretch };

schema::Schema<AudioAtTempo> audioAtTempoSchema();
// After the edit in the app's transaction changed the tempo map of `before`: stretches the audio
// (model::followTempo), or warns (tempo.audio) of what no longer lasts as long as its item. Warp
// peers that it leaves apart are none any more, with a warning too.
void followNewTempo(cmd::Context& ctx, const model::Session& before, AudioAtTempo audio);

}  // namespace supple::engine
