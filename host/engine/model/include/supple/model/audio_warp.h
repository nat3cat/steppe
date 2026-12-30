// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#pragma once

#include "supple/model/session.h"

namespace supple::model {
// Marker coordinates are original source seconds and item-local seconds.
// Outside the authored map, extrapolate at the take's scalar speed.
// Source seconds an unwarped take plays per item second: its playrate, times
// the pitch ratio when pitch is not preserved (what playback does).
double audioSpeed(const Take& take);
Status validateWarpMap(const Take& take, std::string path = {});
// Whether a take of audio keeps its pitch at every speed, through a stretcher. Else it is played as
// a tape is, whose pitch follows its speed.
bool keepsPitch(const Take& take);
// Whether markers can say how a take is played. A tape's pitch is then its speed's alone.
bool warpable(const Take& take);
bool activeWarp(const Take& take);  // whether they do
// Whether two takes play at one speed and pitch, and both keep it or neither does. Speeds that came
// out of a calculation, as a new tempo's do, may differ by its rounding, which even a day of audio
// does not make a frame of.
bool sameSpeed(const Take& a, const Take& b);
// Whether the markers are the same, wherever the first is in the source and in the item.
bool sameShape(const std::vector<StretchMarker>& a, const std::vector<StretchMarker>& b);
// How far apart two warped files of one recording may be read and still go through one stretcher,
// in seconds: a slip that puts two microphones in phase.
inline constexpr double kMostSlip = .1;
// Whether audio that keeps its pitch at this speed, or is transposed by these
// semitones, needs a stretcher.
bool needsStretcher(double playrate, double pitch);
// Whether a take of audio keeps its pitch through one, for its markers, speed or pitch.
bool stretched(const Take& take);
// How long the audio is that `take` repeats, in source seconds, if its item
// loops; else 0.
double loopSeconds(const Session& session, const Item& item, const Take& take);
// Where in its source a take is at a time of its item. An item that loops goes
// round a source of `loopSeconds`: the map is then that of one pass, which begins
// at the first marker, repeated without a break. Its source time runs on past the
// end of the audio, one length a pass, as if the audio were laid end to end.
// Counting from the markers, and not from the start of the audio, gives takes
// that are warped together the same passes even if they start at different
// places in their files.
// Borrowed immutable take; validate once, then O(log markers) lookups.
class AudioWarpMap {
  public:
    explicit AudioWarpMap(const Take& take, double loopSeconds = 0);
    double sourceAt(double itemSeconds) const;
    double itemAt(double sourceSeconds) const;
    // How long a pass is in the item; 0 without a loop. A source time is heard
    // again every so many item seconds.
    double passSeconds() const { return pass_; }
    // The same place in the pass that the markers are written in.
    double inMarkedPass(double itemSeconds) const;

  private:
    const Take& take_;
    bool active_;
    double loop_ = 0, pass_ = 0;  // seconds of the source and of the item
};
double audioSourceAt(const Take& take, double itemSeconds, double loopSeconds = 0);
double audioItemAt(const Take& take, double sourceSeconds);
// Gives a take the outer markers its map is edited between: at the ends of its
// item, or at those of a pass if it loops, so that a pass stays as long as it
// is whatever moves inside it. The map stays the same.
void anchorWarp(Take& take, double itemSeconds, double loopSeconds = 0);
// Rebase a take at a split/trim while retaining its complete source mapping.
void rebaseAudioTake(Take& take, double itemSeconds, double loopSeconds = 0);
// Of a take that begins in a later pass of its loop, as the second part of one that was split may,
// makes that the first, which is all that is left of it once it doesn't loop.
void leaveLoop(Take& take, double loopSeconds);
void slipAudioTake(Take& take, double sourceDelta);
void rateAudioTake(Take& take, double rate);
// Whether two takes can be stretched as one: their items span the same time and
// they have the same map, from where each starts in its file, and both keep their
// pitch or neither does.
bool warpAlike(const Session& session, const Item& itemA, const Take& a, const Item& itemB,
               const Take& b);
// Whether the take has hits, and they were found in the audio it plays now. Hits set by hand
// before a recording had its hash say nothing about the audio, and stay.
bool hitsFit(const Take& take, const MediaSource& media);
Status validateAudioWarp(const Session& session, bool bundles = true);
// Whether the takes are peers of takes in the same places: of the same tracks, and
// each the same one of its item's. Pieces of one bundle, cut in time, are.
bool samePeerPlaces(const Session& session, const Take& a, const Take& b);
// Makes bundles of the copies of whole bundles that an edit left alike in `session`,
// what the transaction holds (EditTxn::commit).
void linkCopiedPeers(EditTxn& txn, const Session& session, const CopiedPeers& copied);
}  // namespace supple::model
