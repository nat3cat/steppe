// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What the warnings of a command that opened, recovered or saved a project say
// in the window. An agent reads a warning's code, its path and the command that
// helps; a person reads one sentence for each thing that changed.
#pragma once

#include <string>
#include <vector>

#include "supple/json/value.h"

namespace supple::gui {

// The sentences of `result`'s "warnings", in their order. Everything the file
// holds that this version does not know is one sentence, which says so and
// counts it.
std::vector<std::string> warningSentences(const json::Value& result);

// The same, each on a line of its own after a text; empty without warnings.
std::string warningLines(const json::Value& result);

// How many of the warnings have this code.
int warningsOf(const json::Value& result, const std::string& code);

}  // namespace supple::gui
