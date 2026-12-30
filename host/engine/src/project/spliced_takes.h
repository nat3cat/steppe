// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Which takes go on from one place of their audio to another: items and clips that loop, clips that
// repeat, and items that meet. Where the audio is resampled for them they get seams there
// (playrate/seams.h). Where it is stretched, and a pass of it lasts whole frames, all that go round
// play one loop of it; else one stretcher goes round for all of them.
//
// An item that plays a print (model::MediaSource::prints) lies there for what was printed too: so
// the ones beside it go on into the same audio as before, whatever the print itself sounds like.
#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "playrate/seams.h"
#include "supple/model/session.h"
#include "supple/model/take_owner.h"

namespace supple::engine::detail {

// The frame of its audio, at the speed it is played at, with which a take begins in an item that
// starts at `startSec`. An item's start is moved to a frame of the song, and its audio with it: so
// the parts of an item that was split go on from each other to the frame, wherever it lies.
std::int64_t firstFrame(const model::Take& take, double startSec, double rate);
// The same where that frame is `late` frames behind the item's start.
std::int64_t firstFrameBehind(const model::Take& take, double late, double rate);

// What a loop of `loop` seconds that begins `from` seconds into its passes, all of them counted,
// needn't be stretched for: whole passes, in seconds of its audio. The later part of one that was
// split keeps the phase that its stretch had there, so the passes before it are stretched as well,
// though not heard. Only a damaged project says that they are hours, and the first pass does as
// well.
double secondsLeftOut(double from, double loop, double playrate, double rate);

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
    // A part of what a take plays a print of, where it lies in the take's item.
    struct Printed {
        model::Take take;                    // as it was printed, from there on
        std::int64_t begin = 0, length = 0;  // frames, from the item's start
        std::int64_t first = 0;              // of its audio
        bool loop = false;
        double startSec = 0;          // where it truly begins, in the song
        std::optional<double> round;  // goesRound()
        bool loops = false;           // loops()
        // Whether its audio is made for all that it goes on from and to, however often it goes
        // round.
        bool unrolled = false;
        std::size_t at = 0;  // for of()
    };
    std::vector<Printed> printedIn(model::Id take) const;
    // The same in words, with what meets it: how those beside the take go on there.
    std::string printedBeside(model::Id take) const;
    // What a file is a print of that has these takes, which their items play, as they sound from
    // `startSec` on. Without `faded` it has none of the items' fades.
    std::vector<model::PrintedAudio> printsOf(const std::vector<model::Id>& takes, double startSec,
                                              bool faded) const;
    // Of an item whose audio is stretched and goes round, by itself or from one item to the next,
    // or that plays the loop below: how far on from the audio's start it begins, in seconds of it,
    // all passes counted.
    std::optional<double> goesRound(model::Id take) const;
    // Whether it plays that one loop, frame for frame.
    bool loops(model::Id take) const { return loops_.contains(take); }
    // Whether a clip that repeats does. An item that loops and is laid for some of it then sounds
    // as it.
    static bool loops(const model::Session& session, const model::Clip& clip, double rate);
    // How many frames a pass of all of a take's audio lasts, stretched or not; 0 if they aren't
    // whole, or it has none.
    static std::int64_t passOf(const model::Session& session, const model::Take& take, double rate);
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
        bool fadesOut = false;
    };
    // `frames` of the resampled audio are all of the file, `step` of the file's for one of them.
    Meetings of(model::Id take, std::int64_t frames, double step) const;
    Meetings of(const Printed& part, std::int64_t frames, double step) const;

  private:
    // What lies in an item: its take, or a part of what that is a print of.
    struct Laid {
        model::Id take;                           // the item's
        std::shared_ptr<const model::Take> part;  // what was printed, from there on
        bool loop = false, fadesIn = false, fadesOut = false;
        std::int64_t begin = 0, end = 0;  // frames of the song
        std::int64_t first = 0;           // the frame of its audio at `begin`
        double late = 0;                  // how many frames `begin` is behind where it truly begins
        double seconds = 0;               // how long it truly lasts
        std::optional<double> round;      // PrintedAudio's
        std::optional<std::size_t> before, after;  // those it meets
    };
    // What an item or a clip plays, one piece after the other.
    struct Played {
        std::int64_t offset = 0, length = 0;  // frames of the audio
        double start = 0, lasts = 0;          // the same in frames of the file
        Piece loop{};                         // no frames: it doesn't
        double all = 0;                       // where the file ends
        double step = 1;
        double drift = 0;  // Piece's
        // The next item begins at the very frame that comes after it, or none does and its last
        // pass goes on like those before it.
        bool goesOn = false;
        bool fadesOut = false;

        std::int64_t pieces() const;
        Piece at(std::int64_t n) const;
        // What the first and the last pass of its loop hear where no item is: before it (n < 0), or
        // after it. Only those of a short one hear anything on both sides, for whole passes do;
        // else it is silent before the first one, and after one that comes to its end.
        std::optional<Piece> beyond(std::int64_t n) const;
        double begins() const;  // `start` as a place in the loop
    };
    // By what lies in an item, that is.
    Played played(const Laid& laid, const Piece& whole, double step) const;
    // Whether each of a clip's periods is all of the audio, as a pass of the item that loops it.
    static bool playsAll(const model::Session& session, const model::Clip& clip,
                         const model::Take& take);
    // The same of one period of a clip.
    static Played playedOnce(const model::Session& session, const model::Clip& clip,
                             const model::Take& take, const Piece& whole, double step, double rate);

    // What lies in the item, its own take first; whether anything beside it matters or not.
    std::vector<Laid> lay(const model::Item& item) const;
    void layPrinted(const model::Item& item, const Laid& own, std::vector<Laid>& to) const;
    const model::Take& takeOf(const Laid& laid) const;
    const Laid* laidOf(model::Id take) const;
    // Those it meets, or is heard to go on from and to.
    using Beside = std::pair<const Laid*, const Laid*>;
    Beside beside(const Laid& laid) const;
    Beside goesOver(const Laid& laid) const;
    static Joins takesOf(const Beside& beside);
    Meetings of(const Laid& laid, std::int64_t frames, double step) const;
    // Visits the parts of what a take plays a print of, by their place in laid_.
    template <class Visit>
    void eachPrinted(model::Id take, Visit&& visit) const;

    void findRounds();
    void findLoops();

    const model::Session& s_;
    const model::TakeOwners& owners_;
    double rate_;
    std::vector<Laid> laid_;
    std::map<model::Id, std::size_t> begins_;  // the first of a take in laid_, itself or a part
    std::map<std::size_t, double> rounds_;     // of laid_
    std::map<model::Id, double> clipRounds_;   // of the takes of clips
    std::set<model::Id> loops_;
};

}  // namespace supple::engine::detail
