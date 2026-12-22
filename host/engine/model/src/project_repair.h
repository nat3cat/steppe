// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once
#include <vector>

#include "supple/model/session.h"
#include "supple/schema/schema.h"

namespace supple::model {
// Makes a decoded session fit to open, with a warning for each thing it drops or changes. A file
// that went through an older build kept the sections that build did not know but not their id
// counters, and may have lost what their objects point at: neither fails the open.
Status repairSession(Session& s, std::vector<schema::Warning>* warnings);
}  // namespace supple::model
