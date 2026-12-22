// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include <array>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

#include "supple/json/value.h"
#include "supple/model/session.h"

// Edits that can close a modulation cycle: a rack that would hear what it
// modulates. Such an edit is refused at the argument that closes the cycle,
// never mended by dropping a route, which would change what sounds.
namespace supple::engine::detail {
enum class CycleBy {
    Wrapper,  // addChecked refuses and declares it
    Own,      // the modulation commands refuse and declare it themselves
    Nested,   // declared here, refused by a command this one runs (module.add in rack.patch)
};
// One row per command and argument, under the kind of edge it makes or
// redirects. A row with a field applies when the edit gives that argument; one
// without applies whatever it gives.
struct CycleRow {
    model::CycleEdgeKind edge;
    std::string_view command;
    std::string_view field;
    std::string_view path;  // where the refusal points
    std::string_view message;
    std::string_view hint;
    CycleBy by = CycleBy::Wrapper;
};
// Every edit that can close one; a test holds each kind of edge to its rows
// and these rows to the table in session-model.md. Not here: a new track has
// no edge into it, project.template.load replaces the project, a copy mirrors
// its source's edges and drops the routes that would close a cycle, and undo
// restores a state that held.
extern const std::array<CycleRow, 29> kCycleRows;

struct CycleRefusal {
    std::string message, hint;
};
// What the registry declares for a command that has rows.
std::optional<CycleRefusal> closesCycle(std::string_view command);

// Refuses an edit whose result has a cycle, at the argument that made it.
Status refuseCycle(std::string_view command, const std::function<const json::Value&()>& fields,
                   const model::Session& before, const model::Session& after);
}  // namespace supple::engine::detail
