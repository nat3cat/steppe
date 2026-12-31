// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Which takes go on from one place of their audio to another: items and clips that loop, clips that
// repeat, and items that meet. Where the audio is resampled for them they get seams there
// (playrate/seams.h), and also where a file comes to its end and an item of another one follows.
// Where it is stretched, and a pass of it lasts whole frames, all that go round play one loop of
// it; else one stretcher goes round for all of them.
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

// An edit may have moved the markers of one take a little on the last digit, which must not make
// something else of the same.
double rounded(double seconds);
// Where the item of a warped take lies on the project's frames, counted from the one
// its first marker is on.
struct WarpedSpan {
    std::int64_t first, end;
};
// (`loop`: what an item that loops goes round, which may begin in a later pass.)
WarpedSpan warpedSpan(const model::ItemSpan& item, const model::Take& take, double rate,
                      double loop = 0);
// `take`, which has no markers, with those that say the same: they begin where the `seconds` of its
// audio do, `from` of which lie before its item.
model::Take marked(const model::Take& take, double seconds, double from);

class SplicedTakes {
  public:
    SplicedTakes(const model::Session& session, const model::TakeOwners& owners, double rate);

    // Whether the take plays its file resampled, and not stretched.
    bool resampled(model::Id take) const;
    // Whether it goes through a stretcher as it is, without markers.
    bool stretched(model::Id take) const;
    // Whether the take plays its file frame for frame and something follows on it directly, but its
    // item, or a pass or period of its clip, lasts one frame more than its file does. By less than
    // a frame, that is: the item's length is rounded. That frame isn't silent (Meeting::fills).
    bool fillsLast(model::Id take) const;
    // Of an item: the takes that are played up to its start and from its end on, if they are of the
    // same audio at the same speed, or one of the two is resampled and its file ends there or
    // begins.
    struct Joins {
        std::optional<model::Id> before, after;
    };
    Joins joins(model::Id take) const;
    // Those of them that a resampled take is heard to go on from and to: what fades isn't.
    Joins goesOver(model::Id take) const;
    // The same in words, if one of them is of other audio.
    std::string heardOfFiles(model::Id take) const;
    // `takes` with all in the rows of items that they are in, and what is heard at the ends of
    // their files.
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
        bool fadesIn = false, fadesOut = false;
        double gainDb = 0;  // that is in the print
        // Whether its audio is made for all that it goes on from and to, however often it goes
        // round.
        bool unrolled = false;
        bool lacks = false;  // fillsLast()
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
    // Whether the audio of a take begins with the `length` frames that it plays from `first` on,
    // and whether it ends with them, to a frame. (`take` begins with them if it is warped.)
    static std::pair<bool, bool> playsEnds(const model::Session& session, const model::Take& take,
                                           bool loop, std::int64_t first, std::int64_t length,
                                           double rate);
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

    // Items that meet of which one is stretched and comes to the end of its file there or begins
    // with it, as the other does with its own: also in the last or the first pass of a loop. A
    // stretcher then has to hear them both (joinStretched).
    //
    // What went through one stretcher is in phase, and stays so if all of it is joined as one: so
    // these are all the items that meet there and play files of one recording before it, or behind
    // it. One of those that doesn't go on into another there, or doesn't come from one, begins or
    // ends beside them.
    struct StretchedMeeting {
        struct Side {
            // All that plays this audio at its place there: the item, and what else is left of it
            // if it was split or cut.
            struct Part {
                model::Id take;                      // the item's
                std::optional<std::size_t> print;    // Printed::at: that is a print of this
                std::int64_t begin = 0, length = 0;  // frames, from where the two meet
            };
            std::vector<Part> parts;             // the one that meets the other is first
            const model::Take* plays = nullptr;  // of that
            // How that is prepared: from end to end at one speed, as a pass that goes round, or
            // from the first marker of `map` on, with all its passes.
            enum class As { File, Pass, Map } as = As::File;
            model::Take map{};
            double loop = 0;         // the seconds of a pass of that; 0: it has none
            bool stretched = false;  // it goes through a stretcher
            std::int64_t join = 0;   // the frame of its audio where they meet
            std::int64_t lasts = 0;  // how many its file, or that pass, has; 0: not told
        };
        struct Lane {
            std::optional<Side> before, after;
            // Of the side that turns to the other: what is stretched together has one number.
            std::size_t turns = 0;
        };
        std::vector<Lane> lanes;  // the first has both
        // Whether they go on from the audio behind the join, backwards, or from what is before it.
        bool back = true;
        std::set<model::Id> takes;  // all that decide what of it is joined with what
    };
    const std::vector<StretchedMeeting>& stretchedMeetings() const { return stretchedMeetings_; }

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
        double gainDb = 0;                // the item's and the take's, and what is in a print
        std::optional<double> round;      // PrintedAudio's
        std::optional<std::size_t> before, after;   // those it meets of the same audio
        std::optional<std::size_t> previous, next;  // of other audio, if there are none of that
        bool plain = false;    // plays its file frame for frame: not for itself
        bool touches = false;  // something lies directly against it, which a converter reads into
        bool lacks = false;    // and has one frame less than its item, whose length is rounded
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
    // By what lies in an item, that is. The first is as if nothing was behind it.
    Played playedAlone(const Laid& laid, const Piece& whole, double step) const;
    Played played(const Laid& laid, const Piece& whole, double step) const;
    // What is played as frames of its file: all of that, and how many of them last one of the song.
    struct File {
        Piece whole;
        double step = 1;
    };
    std::optional<File> fileOf(const Laid& laid) const;  // none: it goes through a stretcher
    std::optional<std::pair<double, double>> spanIn(const Laid& laid, const File& file) const;
    // Whether each of a clip's periods is all of the audio, as a pass of the item that loops it.
    static bool playsAll(const model::Session& session, const model::Clip& clip,
                         const model::Take& take);
    // The same of one period of a clip.
    static Played playedOnce(const model::Session& session, const model::Clip& clip,
                             const model::Take& take, const Piece& whole, double step, double rate);

    // What lies in the item, its own take first; whether anything beside it matters or not.
    std::vector<Laid> lay(const model::Item& item) const;
    bool lacks(const Laid& laid) const;
    // Which last frames of a clip its file is short of, as fillsLast() has it.
    struct Short {
        bool period = false, pass = false;  // of its loop
    };
    static Short shortOf(const model::Session& session, const model::Clip& clip,
                         const model::Take& take, double rate);
    void layPrinted(const model::Item& item, const Laid& own, std::vector<Laid>& to) const;
    const model::Take& takeOf(const Laid& laid) const;
    const Laid* laidOf(model::Id take) const;
    // Finds what the ends of files meet. A resampler hears silence behind them otherwise, and the
    // last frame, which may lie half way behind the last one of the file, is low or silent.
    void meetFiles();
    void meetStretched();
    class StretchedMeetings;                           // finds them
    bool playsOn(const Laid& a, const Laid& b) const;  // the same audio at one speed, or could
    // Whether `laid` is resampled, and its first or last frames hear what is beside its file.
    bool hearsBefore(const Laid& laid) const;
    bool hearsBehind(const Laid& laid) const;
    // Whether it plays at its own start, or up to its end.
    bool playsFirst(const Laid& laid) const;
    bool playsLast(const Laid& laid) const;
    // Those it meets, or is heard to go on from and to.
    using Beside = std::pair<const Laid*, const Laid*>;
    Beside beside(const Laid& laid) const;
    Beside goesOver(const Laid& laid) const;
    // Those of them that it hears itself, and not only they it.
    Beside heardBy(const Laid& laid) const;
    static Joins takesOf(const Beside& beside);
    Meetings of(const Laid& laid, std::int64_t frames, double step) const;
    std::string namesOf(const Laid& laid) const;
    // The same, if other audio is heard there: they say all that decides how.
    std::string heardOfFiles(const Laid& laid) const;
    std::string heardOfStretched(model::Id take) const;  // of stretchedMeetings()
    static std::string nameOf(const StretchedMeeting::Side& side, const model::Session& session);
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
    std::map<model::Id, std::size_t> fills_;   // the takes of items that fillsLast()
    std::map<std::size_t, double> rounds_;     // of laid_
    std::vector<StretchedMeeting> stretchedMeetings_;
    std::map<model::Id, double> clipRounds_;  // of the takes of clips
    std::set<model::Id> loops_;
};

}  // namespace supple::engine::detail
