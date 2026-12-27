// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include <vector>

#include "supple/model/ids.h"
#include "supple/model/project_file.h"
#include "supple/model/session.h"

namespace supple::engine::detail {

// A build before 2.33 played the controllers that lie in a MIDI item and no others: a piece that
// was cut off did not know what its source had moved before the cut, and left a pedal down behind
// it. The items for which that is something else by now, in order.
struct OtherEdges {
    std::vector<model::Id> begin;  // with controllers that its track did not have there
    std::vector<model::Id> end;    // letting go of some that stayed as they were
    bool operator==(const OtherEdges&) const = default;
};
OtherEdges otherEdges(const model::Session& s);

// Names them for the heads of a file that such a build wrote, those of a branch only where main has
// others.
void warnItemEdges(const model::OpenedProject& opened, std::vector<schema::Warning>& warnings);

}  // namespace supple::engine::detail
