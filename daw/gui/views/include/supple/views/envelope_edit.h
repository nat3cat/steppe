// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Edits of an envelope's selected points (docs/specs/gui-arrange.md#automation-lanes): the
// selection is the points themselves (position and value), so it survives the
// envelope being rewritten and drops points another edit removed. Each
// function returns the envelope's new points and the new selection, which the
// view commits as one env.points.set. The timeline's lanes and the MIDI
// editor's clip-time lanes edit through here.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <functional>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "supple/json/json.h"
#include "supple/model/objects.h"
#include "supple/ui/geometry.h"
#include "supple/ui/popup.h"
#include "supple/views/envelope_lane.h"

namespace supple::views {

struct EnvEdit {
    std::vector<model::EnvPoint> points;    // the envelope's points after the edit
    std::vector<model::EnvPoint> selected;  // the selection after it
};

// The same point (a selection entry still names it).
bool samePoint(const model::EnvPoint& a, const model::EnvPoint& b);
// The points are in envelope time order. A step can have several at one time.
bool containsPoint(std::span<const model::EnvPoint> points, const model::EnvPoint& point);
// `point` joins the selection, or leaves it; the selection stays in time order.
void togglePoint(std::vector<model::EnvPoint>& selected, const model::EnvPoint& point);
// `point` in its place in time, after the points already at it; its index.
std::size_t insertPoint(std::vector<model::EnvPoint>& points, const model::EnvPoint& point);
// The point nearest to `at` on screen, if a press there takes one. `place`
// says where a point is drawn.
template <class Place>
std::optional<std::size_t> pointAt(std::span<const model::EnvPoint> points, ui::Point at,
                                   const Place& place) {
    std::optional<std::size_t> nearest;
    float reach = 7;
    for (std::size_t i = 0; i < points.size(); ++i) {
        const ui::Point p = place(points[i]);
        const float d = std::max(std::abs(p.x - at.x), std::abs(p.y - at.y));
        if (d < reach) {
            reach = d;
            nearest = i;
        }
    }
    return nearest;
}
// The `points` argument of env.points.set, each at its `unit` ("beat", or
// "seconds" on an audio clip).
json::Value pointsJson(std::span<const model::EnvPoint> points, const char* unit = "beat");
// Indices of `points` that `selected` names.
std::vector<std::size_t> selectedIndices(const std::vector<model::EnvPoint>& points,
                                         const std::vector<model::EnvPoint>& selected);

// Points copied from an envelope: positions from the first one, values in
// the source's units and on its lane (0..1), for pasting into another kind.
struct EnvClip {
    std::vector<model::EnvPoint> points;
    std::vector<double> norms;
    std::string unit;  // which envelopes take the values as they are (envUnit)
    bool empty() const { return points.empty(); }
};
// The kind of value an envelope holds: volume, pan, mute, playrate or a plug-in
// parameter's key. Points paste between envelopes of one unit unchanged.
std::string envUnit(const model::Envelope& env, const EnvScale& scale);
EnvClip copyPoints(const std::vector<model::EnvPoint>& points,
                   const std::vector<model::EnvPoint>& selected, const EnvScale& scale,
                   std::string unit);

// The selected points removed.
EnvEdit deletePoints(const std::vector<model::EnvPoint>& points,
                     const std::vector<model::EnvPoint>& selected);
// The selected points moved by `beats` (all of them stay inside `from`..`to`)
// and `norm` (on the lane, each clamped to it), kept in time order.
EnvEdit movePoints(const std::vector<model::EnvPoint>& points,
                   const std::vector<model::EnvPoint>& selected, double beats, double norm,
                   const EnvScale& scale, double from = 0,
                   double to = std::numeric_limits<double>::infinity());
// The selected points given `shape` (the segment each one starts).
EnvEdit shapePoints(const std::vector<model::EnvPoint>& points,
                    const std::vector<model::EnvPoint>& selected, model::PointShape shape);
// The clip's points at `atBeat`, replacing the points over its span; they
// become the selection. Values convert through the lane when the units differ.
EnvEdit pastePoints(const std::vector<model::EnvPoint>& points, const EnvClip& clip, double atBeat,
                    const EnvScale& scale, const std::string& unit);

// One envelope's points in hand.
struct EnvPointDrag {
    std::vector<model::EnvPoint> base;  // at the press, an added point among them
    std::vector<model::EnvPoint> held;  // the ones that move
    std::size_t index = 0;              // the pressed one, in `base` and
    std::size_t rank = 0;               // among the held ones
    bool added = false;                 // the press put it there
    EnvEdit now;                        // where they are

    // `held` holds points[index].
    static EnvPointDrag grab(std::vector<model::EnvPoint> points, std::vector<model::EnvPoint> held,
                             std::size_t index = 0);
    static EnvPointDrag add(std::vector<model::EnvPoint> points, const model::EnvPoint& point);
    const model::EnvPoint& pressed() const { return base[index]; }
    const model::EnvPoint& current() const { return now.selected[rank]; }  // it, where it is
    // Moved from the press. A point in hand alone stops at the points beside
    // it; several keep their distances and may pass others.
    void move(double beats, double norm, const EnvScale& scale, double end, bool alone);
};

// The entries a lane's menu offers for its points, and the shapes under
// "Point shape…" (`selected`: what they would change).
struct EnvPointMenu {
    bool anyPoints = false, anySelected = false, canPaste = false;
    std::function<void()> insert, selectAll, copy, cut, paste, remove, shape;
    std::string copyKeys, cutKeys, pasteKeys, removeKeys;
};
std::vector<ui::MenuItem> envPointMenu(EnvPointMenu menu);
std::vector<ui::MenuItem> pointShapeMenu(std::span<const model::EnvPoint> selected,
                                         std::function<void(model::PointShape)> pick);

}  // namespace supple::views
