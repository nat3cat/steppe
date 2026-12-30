// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Resampled audio where what plays goes on from another place of it, or from another file: at the
// end of a loop or of a clip's period, and where two items meet. A resampler reads half its kernel
// to either side. There that is what comes next and what came before, and not what the file has
// there, or the silence around it.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "playrate/stretch.h"
#include "supple/audio/audio_file.h"
#include "supple/base/result.h"
#include "supple/base/rt.h"
#include "supple/dsp/dsp.h"
#include "supple/model/ids.h"

namespace supple::engine::detail {

// What is heard around such a place instead of the audio's own frames: the last ones before it,
// then the first ones after it.
struct Seam {
    audio::AudioData audio;
    std::int64_t before = 0, after = 0;
};

// Those of an item or a clip.
struct Seams {
    // With the item before it and the one after it; a clip's with its own period. Null: none.
    std::shared_ptr<const Seam> start, end;
    // What a clip has at the end of its first period instead, where that is so short that the
    // frames before its end are all of it: nothing was heard before those.
    std::shared_ptr<const Seam> first;
    // Of its loop. One that is all of a pass is played in the first and the last one as well.
    std::shared_ptr<const Seam> pass;
    // It is silent by its end. A last pass that ends there then goes on like the ones before it, as
    // that of a clip did which was left there.
    bool fadesOut = false;
};

// Where a frame is, and up to where the ones after it come after it there too.
struct Heard {
    const audio::AudioData* seam = nullptr;  // null: in the audio itself
    std::int64_t frame = 0, until = 0;
};
// The one frame that what is heard before `next` lacks at its end (Meeting::fills). Both count
// from there: the last frame of the first that it has is -2.
Result<Seam> fillLast(const FrameInput& heard, const FrameInput& next);

// Frame `k` of something `length` long, whose edges have the seams `start` and `end` (null: they
// have none), or nothing if it is not near them.
std::optional<Heard> heardAtEdge(const Seam* start, const Seam* end, std::int64_t length,
                                 std::int64_t k) SUPPLE_RT;
// Frame `n` of a pass of `length` frames, `k` where that is counted from. `first` and `last`: no
// pass comes before it, or after it.
std::optional<Heard> heardInPass(const Seams& seams, std::int64_t length, std::int64_t n,
                                 std::int64_t k, bool first, bool last) SUPPLE_RT;

// `count` frames of the resampled audio from `from` on. They begin and end at the frames `start`
// and `end` of the file, to where these are known better than the resampled ones tell.
struct Piece {
    std::int64_t from = 0, count = 0;
    double start = 0, end = 0;
    // A pass of a short loop comes closer to its end with each frame (driftOf), and so does a part
    // of one, which may begin somewhere in it: `lead` frames of the file ahead of its own.
    double lead = 0, drift = 0;
    // How many frames of its pass are before it. That one came closer to its end over all of it.
    std::int64_t in = 0;
    // 0: of the file that the seam is in. Else of Meeting::others[other - 1], though all that is
    // counted in frames of a file here is in those of the first one.
    std::size_t other = 0;
};
// By how much of the file's frames each of a loop's comes closer or further, if it is so short that
// a pass of it is made as a whole. Else none does but the last ones.
double driftOf(const Piece& loop, double step);
// The piece `n` places after the seam (0: the first after it, -1: the last before it), or nothing.
using Pieces = std::function<std::optional<Piece>(std::int64_t n)>;

// What is played one after the other around a seam, as far as any frame made for it hears. Pieces
// that go on from each other are one here, so that a split changes nothing.
struct Meeting {
    // What else is played there.
    struct Other {
        model::Id source{};
        double scale = 1;  // frames of it for one of the first
        // Instead: audio of which nobody knows here what it does. The first file's frame `holds` is
        // heard on, so that the last ones before it are neither lower nor silent.
        std::optional<std::int64_t> holds;
        bool operator==(const Other&) const = default;
    };
    std::vector<Piece> pieces;
    std::vector<Other> others;
    // The seam: after `end` frames of one of them, and before frame `start` of one.
    std::size_t last = 0, next = 0;
    std::int64_t end = 0, start = 0;

    bool parts = false;  // it says how one piece sounds, too
    // The first file plays as it is, but is a frame short of the piece before the seam, whose
    // length is rounded. Only that frame is made: it lies half way from the file's last one to the
    // next piece's first.
    bool fills = false;

    // Whether anything is heard otherwise there.
    explicit operator bool() const { return pieces.size() > (parts ? 0 : 1); }
    std::string name() const;  // the same for the same
};
// How many frames at the end of a piece of `count` may sound otherwise for what comes after it.
std::int64_t heardOtherwise(std::int64_t count, double step);
// How many at the end of the one before it, or at the start of the one after it, may as well.
std::int64_t heardBehind(std::int64_t count, double step);
// Whether what is played at `gainDb` may hear audio of another file that is played at `otherDb`.
// Gains are applied to what a resampler or a converter gives, so a quiet file that is played much
// louder than the one beside it would play that one's first or last frames louder than they are.
inline bool hearsAt(double gainDb, double otherDb) { return gainDb - otherDb < 6.1; }
// `step`: frames of the file for one of the resampled audio.
Meeting meetingOf(const Pieces& pieces, double step);
// The same meeting where the first file is resampled to `to` frames for one instead of `step`. It
// then has `frames`. Nothing if it plays its own frames there, which hear nothing.
Meeting resampledTo(const Meeting& meeting, double step, double to, std::int64_t frames);
// `file` is what `resampler` reads, and `others` the meeting's. Nothing is made of what these are
// heard to play, which has seams of its own.
Result<Seam> seamOf(const FrameInput& file, std::span<const FrameInput> others,
                    const dsp::WindowedResampler& resampler, const Meeting& meeting);

}  // namespace supple::engine::detail
