// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Which takes go on from one place of their audio to another: items and clips that loop, clips that
// repeat, and items that meet. Where the audio is resampled for them they get seams there
// (playrate/seams.h). Where it is stretched, and a pass of it lasts whole frames, all that go round
// play one loop of it; else one stretcher goes round for all of them.
#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>

#include "playrate/seams.h"
#include "supple/model/session.h"
#include "supple/model/take_owner.h"

namespace supple::engine::detail {

class SplicedTakes {
  public:
    SplicedTakes(const model::Session& session, const model::TakeOwners& owners, double rate);

    // Whether the take plays its file resampled, and not stretched.
    bool resampled(model::Id take) const;
    // Whether it goes through a stretcher as it is, without markers.
    bool stretched(model::Id take) const;
    // Of an item: the takes that are played up to its start and from its end on, if they are of the
    // same audio at the same speed.
    struct Joins {
        std::optional<model::Id> before, after;
    };
    Joins joins(model::Id take) const;
    // Those of them that a resampled take is heard to go on from and to: what fades isn't.
    Joins goesOver(model::Id take) const;
    // `takes` with all in the rows of items that they are in.
    std::set<model::Id> rowsOf(const std::set<model::Id>& takes) const;
    // What an item's take has of the ones it meets, in words that are the same for the same. Empty
    // if they don't matter.
    std::string heardOfOthers(model::Id take) const;
    // Of an item whose audio is stretched and goes round, by itself or from one item to the next,
    // or that plays the loop below: how far on from the audio's start it begins, in seconds of it,
    // all passes counted.
    std::optional<double> goesRound(model::Id take) const;
    // Whether it plays that one loop, frame for frame.
    bool loops(model::Id take) const { return loops_.contains(take); }
    // Whether a clip that repeats does. An item that loops and is laid for some of it then sounds
    // as it.
    static bool loops(const model::Session& session, const model::Clip& clip, double rate);
    // Whether a clip's period is all of its audio a whole number of times, by a loop that then goes
    // on into the next one.
    static bool goesOnByItsLoop(const model::Session& session, const model::Clip& clip,
                                double rate);
    // Whether a clip fades in or out, over a frame at least. No period is then heard to go on.
    static bool fadesAnywhere(const model::Clip& clip, double rate);
    // Of a clip that repeats and is resampled for it: how many frames before the end of its period
    // the next one is heard. None: there it only hears what the file has there, or a loop of it
    // that goes on.
    static std::optional<std::int64_t> hearsNextPeriod(const model::Session& session,
                                                       const model::Clip& clip, double rate);

    struct Meetings {
        Meeting start, end, first, pass;  // Seams'
    };
    // `frames` of the resampled audio are all of the file, `step` of the file's for one of them.
    Meetings of(model::Id take, std::int64_t frames, double step) const;

  private:
    // What an item or a clip plays, one piece after the other.
    struct Played {
        std::int64_t offset = 0, length = 0;  // frames of the audio
        double start = 0, lasts = 0;          // the same in frames of the file
        Piece loop{};                         // no frames: it doesn't
        double step = 1;
        bool goesOn = false;  // the next item begins at the very frame that comes after it

        std::int64_t pieces() const;
        Piece at(std::int64_t n) const;
        double begins() const;  // `start` as a place in the loop
    };
    // By an item's take, that is.
    Played played(model::Id take, const Piece& whole, double step) const;
    // The same of one period of a clip.
    static Played playedOnce(const model::Session& session, const model::Clip& clip,
                             const model::Take& take, const Piece& whole, double step, double rate);

    void findRounds();
    void findLoops();

    const model::Session& s_;
    const model::TakeOwners& owners_;
    double rate_;
    std::map<model::Id, Joins> joins_;
    std::map<model::Id, double> rounds_;
    std::set<model::Id> loops_;
};

}  // namespace supple::engine::detail
