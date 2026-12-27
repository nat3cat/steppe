// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// An envelope's own points read as the curve they play, and cut without changing it: for a pass
// that writes into a curve and gives it back, and for automation that moves along the song.
#pragma once

#include <functional>
#include <optional>
#include <vector>

#include "supple/model/session.h"

namespace supple::model {

// Where a parameter moves evenly from one point to the next: its normalized range (ADR-0010).
// Empty where the value itself does.
struct EvenScale {
    std::function<double(double)> to, from;
};

// Between two points the value moves evenly in time, whatever the tempo does there. Refers to the
// points and the map it is given.
class EnvCurve {
  public:
    EnvCurve(const std::vector<EnvPoint>& points, const time::TimeMap& map, Timebase timebase,
             EvenScale scale = {})
        : points_(points), map_(map), timebase_(timebase), scale_(std::move(scale)) {}

    // The value from `pos` on, and the one the curve arrives there with: a step has two.
    double at(double pos, double fallback) const;
    double before(double pos, double fallback) const;
    // Points that play from `from` to `to` what the curve plays there: the first lies at `from`,
    // the last at `to`. A cut S-shape is within a thousandth of its segment's change, every other
    // shape exact. None without points.
    std::vector<EnvPoint> piece(double from, double to) const;

  private:
    double seconds(double pos) const;
    double position(double seconds) const;
    double along(const EnvPoint& a, const EnvPoint& b, double t) const;
    void crop(std::vector<EnvPoint>& out, const EnvPoint& a, const EnvPoint& b, double lo,
              double hi) const;

    const std::vector<EnvPoint>& points_;
    const time::TimeMap& map_;
    Timebase timebase_;
    EvenScale scale_;
};

// effectivePoints() for what reads points alone: a segment that an automation item cuts into is
// there as the piece of the whole one that plays.
std::vector<EnvPoint> playedPoints(const Session& s, Id envelope);

// Points that play from one beat to another what the envelope plays there with its automation
// items, counted in beats from the first. None where nothing is drawn.
std::vector<EnvPoint> playedPiece(const Session& s, Id envelope, double from, double to,
                                  const EvenScale& scale = {});

// The active envelope that plays in place of the value `target` has itself: with points of its own
// or in an automation item. None where nothing is drawn.
std::optional<Id> playingEnvelope(const Session& s, const EnvTarget& target);
// Whether an effect is bypassed wherever the song is: an envelope of its bypass may play it though
// it is switched off.
bool staysBypassed(const Session& s, Id fx);
// Whether the envelope is a level that nobody has drawn on: one point, and no automation items. Its
// control moves that point, so that a lane that is only shown leaves the control as it was.
bool levelEnvelope(const Session& s, Id envelope);
// Whether a plan can play the control's own value in place of its curve: the strips', the sends'
// and the VCAs' controls, the racks' knobs, and a plug-in's wet level and bypass. Not a mute, nor
// the playrate. (A plug-in's parameter keeps the value it was given last.)
bool holdsControl(const EnvTarget& target);
// The value that a strip's, a send's or a VCA's control, a plug-in's wet level or bypass, or the
// master's playrate, has itself, in its envelope's unit. A plug-in's parameter and a rack's knob
// are not a session's to know.
double mixerValue(const Session& s, const EnvTarget& target);

}  // namespace supple::model
