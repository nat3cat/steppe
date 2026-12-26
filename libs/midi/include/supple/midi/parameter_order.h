// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include <vector>

#include "supple/midi/midi.h"

namespace supple::midi {

// For controllers in the order they were played, before Sequence::canonicalize, which puts those of
// one tick in the order of their numbers. A registered parameter (a bend range, an MPE zone) is
// played as its number, CC 101 and 100, and then its value, CC 6, often all at one tick, and in
// that order the value would be another parameter's. So what has to come after goes a tick later.
void spreadParameters(std::vector<Control>& controls);

}  // namespace supple::midi
