// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The states the engine commands' examples run in, by the name an example gives. A song starts as
// tr_1 "Bass"; the names say what is added.
#pragma once

#include <string_view>

#include "supple/engine/app.h"

namespace app_test {

// Puts `app`, still empty, in the state `fixture` names, with the commands a user would run.
void setupFixture(supple::engine::EngineApp& app, supple::cmd::Dispatcher& dispatcher,
                  std::string_view fixture);

}  // namespace app_test
