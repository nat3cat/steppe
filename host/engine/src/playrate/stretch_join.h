// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Where an item that is stretched meets one of another file. A stretcher hears 60 ms to either
// side, and each of the two only silence there: what is held over the join would break off and
// begin again, with a click. Around the join both files are stretched as one, without the rest of
// them.
//
// Files that were recorded together go through one stretcher and stay in phase. Where the files of
// one recording meet those of another they are the channels of one join, and turn by one angle.
#pragma once

#include <cmath>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <vector>

#include "playrate/seams.h"
#include "playrate/stretch.h"
#include "supple/base/result.h"

namespace supple::engine::detail {

// What is heard on one side of a join in one of its lanes.
struct JoinSide {
    // What it plays at the project's rate, counted from the join: the last frame before it is -1,
    // and the first after it 0. It is asked for more than its item plays.
    FrameInput heard;
    // Of one that is stretched, the file it plays, and where in it the join is, in its frames.
    // Nothing: the other one hears what it plays.
    std::optional<FrameInput> file;
    double at = 0;
};
// How all the lanes are read on one side.
struct JoinRead {
    double speed = 1, pitch = 0;
    // Where that is, in frames of the project's rate from the join, at an output frame from there.
    // Nothing: at that speed all along.
    std::function<double(double)> map = {};
    std::int64_t room = 0;  // so many of its frames may sound otherwise
};
struct JoinLane {
    // One of them may have nothing there: it begins or ends with the others.
    std::optional<JoinSide> first, second;
    // Those of the side that turns which went through one stretcher turn alike.
    std::size_t turns = 0;
    // Whether it tells how loud the second begins. Only one of those that play one file does.
    bool tells = true;
    // Whether it only hears the others: it takes their phase, and has no say in it.
    bool follows = false;
};
struct Join {
    std::vector<JoinLane> lanes;
    JoinRead first, second;
    // Whether both go on from the audio of the second, backwards, or from that of the first. The
    // other is one that is stretched, and turns.
    bool back = true;
};
struct Joined {
    struct Lane {
        std::optional<Seam> end, start;  // of the first, and of the second
    };
    std::vector<Lane> lanes;  // none: nothing sounds otherwise
};
// No frame further than this from the join is read of what is heard, or sounds otherwise.
inline std::int64_t joinReach(double rate) {
    return static_cast<std::int64_t>(std::ceil(rate / 2));
}
// Nothing if there is no room for it, or if a hit begins with the second: alone it is as sharp as
// it was, and it covers what breaks off.
Result<Joined> joinStretched(const Join& join, double rate);

// A take that is warped without keeping its pitch is read as a tape, which hears silence behind its
// file too. This is what it plays by the join if it hears the other one there. `map`: where in its
// file it is at an output frame, in frames of the project's rate, both from the join. Both sides
// are there, and that one's file; `first`: it is that one.
Result<Seam> joinTape(const JoinLane& lane, bool first, const std::function<double(double)>& map,
                      double rate);

}  // namespace supple::engine::detail
