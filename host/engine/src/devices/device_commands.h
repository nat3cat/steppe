// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include "supple/engine/app.h"

namespace supple::engine {
// What engine.start and engine.status answer.
schema::Schema<EngineStatus> engineStatusSchema();
}  // namespace supple::engine
