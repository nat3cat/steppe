// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What is drawn on a take itself (its level, pan and mute) lies in its item or clip, and stays on
// its sound. The lanes of its effects lie in the song and stay there.
#pragma once

#include "supple/engine/app.h"

namespace supple::engine {

// After the start of the take's item, which was at `from` seconds of the song, went to `to` over
// sound that stays (model::rebaseAudioTake). A clip has no place there: how far is what counts.
// `always`: a step of an older build that is replayed did it too (model::lanesAsNow).
void shiftTakeCurves(EngineApp& app, model::Id take, double from, double to, bool always = false);
// After an edit of what the take plays when: another offset, speed or stretch map than it has in
// `before`. Points that then lie before the item's start are kept, for its return.
void carryTakeCurves(EngineApp& app, const model::Session& before, model::Id take);

}  // namespace supple::engine
