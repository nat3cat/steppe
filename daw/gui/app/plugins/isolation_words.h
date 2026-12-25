// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Where plug-ins run, in the words of the preference and of an effect's own choice.
#pragma once

#include <string>

#include "supple/model/session.h"

namespace supple::gui {

// `each`: said of many plug-ins and not of one.
inline std::string isolationWords(model::Isolation where, bool each = false) {
    switch (where) {
        case model::Isolation::SharedBridge:
            return "In a shared bridge process";
        case model::Isolation::Dedicated:
            return each ? "Each in its own process" : "In its own process";
        case model::Isolation::InProcess:
        case model::Isolation::Inherit:
            break;
    }
    return "In the app";
}

}  // namespace supple::gui
