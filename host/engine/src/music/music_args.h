// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The arguments of the six score commands, as their schemas describe them.
#pragma once
#include "music/music_request.h"

namespace supple::engine::music_code {
const char* commandName(Operation op);
// For CheckArgs, TraceArgs, PreviewArgs, WriteArgs, InstrumentArgs and
// AutomateArgs.
template <class A>
schema::Schema<A> argsSchema();
}  // namespace supple::engine::music_code
