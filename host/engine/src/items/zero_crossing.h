// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Where item.split's zero_crossing snap cuts.
#pragma once

#include "supple/base/result.h"
#include "supple/model/session.h"

namespace supple::engine {
class EngineApp;

// The latest moment, at most 100 ms before `cursor` and inside `item`, at which
// the active take's audio is zero or changes sign, in song seconds; `cursor`
// itself when there is none. Of a stereo take the louder channel counts. Reads
// the samples prepared for playback and never decodes or stretches: while they
// are missing or older than `s` it is item.split_source_pending.
Result<double> priorZeroCrossing(EngineApp& app, const model::Session& s, const model::Item& item,
                                 double cursor);

}  // namespace supple::engine
