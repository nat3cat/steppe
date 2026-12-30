// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What goes through one stretcher, so that files keep the phase they were recorded in
// (docs/specs/playrate.md#stretched-together).
#pragma once

#include <map>
#include <optional>
#include <set>
#include <string_view>
#include <vector>

#include "supple/model/session.h"
#include "supple/model/take_owner.h"

namespace supple::model {

// One pass through a stretcher, as one of the takes that are heard through it sees it.
struct StretchedRun {
    using File = StretchedFile;
    struct Heard {
        Id take;
        std::size_t file = 0;  // of `files`
    };
    std::vector<Heard> takes;  // in id order, the one asked about among them
    std::vector<File> files;   // all that have a say, played by a take or not
    double from = 0;           // where it begins: seconds after the first stretch marker
    // It begins where the recording is read first, for all the takes. Otherwise each file goes
    // through whole, or each take from where its item begins (kRecordingUnknown).
    bool recording = false;
};

// Borrows a session. Its items may be fewer than it has takes for, but those of every
// take that is asked about, and of every take they are stretched with, must be there.
class StretchedTogether {
  public:
    explicit StretchedTogether(const Session& session);
    // How `take` is stretched. With its warp peers, and with whatever plays a file of its
    // recording in the same way: at one speed and pitch and, if it is warped, through a
    // map of the same shape. Every other file of the recording has its say as well, so
    // that a take sounds the same whether the others are played or not. A file that says
    // nothing of a recording is one by itself, and so the parts of a take that was cut are
    // stretched as one. A warped take of a clip goes with those that the clips of its scene
    // play alike, from the same place for the same time, whatever they are recordings of:
    // clips hold no warp peers. What a take was warped with has its say too, though its take
    // is gone. The take alone if nothing stretches it.
    StretchedRun of(Id take) const;
    // The takes of that run, in id order.
    std::vector<Id> with(Id take) const;
    // The files that a take of this one would be stretched with if it had no markers, itself among
    // them.
    std::vector<StretchedFile> recordedWith(Id media) const;
    // Every take that has a say in how `takes` sound, they included.
    std::set<Id> with(const std::set<Id>& takes) const;
    // The same for the files, with those the takes play.
    std::set<Id> files(const std::set<Id>& takes) const;

  private:
    struct Recording {
        std::vector<Id> takes;
        std::vector<Id> files;  // each content once, in id order
    };
    const Recording* recordingOf(const Take& take) const;
    bool alike(Id a, Id b) const;
    bool alikeInClips(Id a, Id b) const;
    void warped(Id take, StretchedRun& run) const;
    void warpedInScene(Id take, StretchedRun& run) const;
    void readFiles(Id asked, double loop, StretchedRun& run) const;

    const Session& session_;
    std::map<std::string_view, Recording> recordings_;
    std::map<Id, Recording> alone_;         // the files recorded alone that a warped take plays
    std::map<Id, Id> same_;                 // a file that is another's again, to the first
    std::map<Id, std::vector<Id>> scenes_;  // the warped takes that the clips of a scene play
    std::map<Id, Id> clipOf_;               // the clip of each warped take
    std::optional<TakeOwners> owners_;      // if there are any of these
};

// Lets each of `takes` that is warped keep what it is stretched with by now (Take::warpedWith), so
// that it sounds the same when the takes that play those files are gone or go another way. An
// edit that moved files against each other, or linked them otherwise, gives the session from
// `before` it: what the takes of that session told is told anew, and what was gone stays.
void keepWarpedWith(EditTxn& txn, const std::set<Id>& takes, const Session* before = nullptr);

}  // namespace supple::model
