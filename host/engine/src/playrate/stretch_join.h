// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Where an item that is stretched meets one of another file. A stretcher hears 60 ms to either
// side, and each of the two only silence there: what is held over the join would break off and
// begin again, with a click. Around the join both files are stretched as one, without the rest of
// them.
#pragma once

#include <cstdint>
#include <optional>

#include "playrate/seams.h"
#include "playrate/stretch.h"
#include "supple/base/result.h"

namespace supple::engine::detail {

// One of the two.
struct JoinSide {
    // What it plays at the project's rate, counted from the join: the last frame before it is -1,
    // and the first after it 0. It is asked for more than its item plays.
    FrameInput heard;
    // Of one that is stretched, the file it plays from end to end, and at what speed and pitch.
    // Nothing: the other one hears what it plays.
    std::optional<FrameInput> file;
    double speed = 1, pitch = 0;
    std::int64_t room = 0;  // so many of its frames may sound otherwise
};
struct Joined {
    std::optional<Seam> end, start;  // of the first, and of the second
};
// Nothing if there is no room for it, or if a hit begins with the second: alone it is as sharp as
// it was, and it covers what breaks off.
Result<Joined> joinStretched(const JoinSide& first, const JoinSide& second, double rate);

}  // namespace supple::engine::detail
