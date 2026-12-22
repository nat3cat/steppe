// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/views/envelope_edit.h"

#include <algorithm>
#include <cmath>

namespace supple::views {
namespace {

bool near(double a, double b) { return std::abs(a - b) <= 1e-9 * std::max(1.0, std::abs(a)); }

using Points = std::span<const model::EnvPoint>;

// Keep exactly the tolerance of samePoint, including at large beat numbers.
Points atTime(Points points, double pos) {
    const auto first = std::partition_point(points.begin(), points.end(), [&](const auto& p) {
        return p.pos < pos && !near(p.pos, pos);
    });
    const auto last =
        std::find_if_not(first, points.end(), [&](const auto& p) { return near(p.pos, pos); });
    return {first, last};
}

// Selections can be in click order, overlap or name points that went away.
// Mark each matching point once and let the caller keep the envelope's order.
std::vector<bool> selectionMask(Points points, Points selected) {
    std::vector<bool> mask(points.size());
    const bool sorted = std::ranges::is_sorted(points, {}, &model::EnvPoint::pos);
    for (const auto& s : selected)
        for (const auto& p : sorted ? atTime(points, s.pos) : points)
            if (samePoint(p, s)) mask[static_cast<std::size_t>(&p - points.data())] = true;
    return mask;
}

const char* shapeName(model::PointShape shape) {
    switch (shape) {
        case model::PointShape::Linear:
            return "linear";
        case model::PointShape::Square:
            return "square";
        case model::PointShape::Slow:
            return "slow";
        case model::PointShape::FastStart:
            return "fast_start";
        case model::PointShape::FastEnd:
            return "fast_end";
        case model::PointShape::Bezier:
            return "bezier";
    }
    return "linear";
}

void sortByTime(std::vector<model::EnvPoint>& points) {
    std::stable_sort(
        points.begin(), points.end(),
        [](const model::EnvPoint& a, const model::EnvPoint& b) { return a.pos < b.pos; });
}

}  // namespace

bool samePoint(const model::EnvPoint& a, const model::EnvPoint& b) {
    return near(a.pos, b.pos) && near(a.value, b.value);
}

bool containsPoint(Points points, const model::EnvPoint& point) {
    return std::ranges::any_of(atTime(points, point.pos),
                               [&](const auto& p) { return samePoint(p, point); });
}

void togglePoint(std::vector<model::EnvPoint>& selected, const model::EnvPoint& point) {
    if (std::erase_if(selected, [&](const auto& p) { return samePoint(p, point); }) == 0)
        insertPoint(selected, point);
}

std::size_t insertPoint(std::vector<model::EnvPoint>& points, const model::EnvPoint& point) {
    const auto at = std::ranges::upper_bound(points, point.pos, {}, &model::EnvPoint::pos);
    return static_cast<std::size_t>(points.insert(at, point) - points.begin());
}

json::Value pointsJson(Points points, const char* unit) {
    json::Value out = json::Value::array();
    for (const model::EnvPoint& pt : points) {
        auto p = json::Value::object(
            {{unit, pt.pos}, {"value", pt.value}, {"shape", shapeName(pt.shape)}});
        if (pt.tension != 0) p["tension"] = pt.tension;
        out.push_back(std::move(p));
    }
    return out;
}

std::vector<std::size_t> selectedIndices(const std::vector<model::EnvPoint>& points,
                                         const std::vector<model::EnvPoint>& selected) {
    std::vector<std::size_t> out;
    const auto mask = selectionMask(points, selected);
    for (std::size_t i = 0; i < points.size(); ++i)
        if (mask[i]) out.push_back(i);
    return out;
}

std::string envUnit(const model::Envelope& env, const EnvScale& scale) {
    switch (scale.kind) {
        case EnvScale::Kind::Volume:
            return "volume";
        case EnvScale::Kind::Percent:
        case EnvScale::Kind::Pan:
            return "pan";
        case EnvScale::Kind::Boost:
        case EnvScale::Kind::Mute:
            return "mute";
        case EnvScale::Kind::Playrate:
            return "playrate";
        case EnvScale::Kind::Plugin:
            break;
    }
    return "param:" + env.target.param;
}

EnvClip copyPoints(const std::vector<model::EnvPoint>& points,
                   const std::vector<model::EnvPoint>& selected, const EnvScale& scale,
                   std::string unit) {
    EnvClip clip;
    clip.unit = std::move(unit);
    for (std::size_t i : selectedIndices(points, selected)) {
        clip.points.push_back(points[i]);
        clip.norms.push_back(scale.toNorm(points[i].value));
    }
    if (!clip.points.empty()) {
        const double first = clip.points.front().pos;
        for (model::EnvPoint& p : clip.points) p.pos -= first;
    }
    return clip;
}

EnvEdit deletePoints(const std::vector<model::EnvPoint>& points,
                     const std::vector<model::EnvPoint>& selected) {
    EnvEdit out;
    const auto mask = selectionMask(points, selected);
    for (std::size_t i = 0; i < points.size(); ++i)
        if (!mask[i]) out.points.push_back(points[i]);
    return out;
}

EnvEdit movePoints(const std::vector<model::EnvPoint>& points,
                   const std::vector<model::EnvPoint>& selected, double beats, double norm,
                   const EnvScale& scale, double from, double to) {
    EnvEdit out;
    const auto picked = selectedIndices(points, selected);
    // The whole group stops where its first or last point does.
    for (std::size_t i : picked) beats = std::min(beats, to - points[i].pos);
    for (std::size_t i : picked) beats = std::max(beats, from - points[i].pos);
    out.points = points;
    for (std::size_t i : picked) {
        model::EnvPoint& p = out.points[i];
        p.pos += beats;
        if (norm != 0) p.value = scale.fromNorm(std::clamp(scale.toNorm(p.value) + norm, 0.0, 1.0));
        out.selected.push_back(p);
    }
    sortByTime(out.points);
    return out;
}

EnvEdit shapePoints(const std::vector<model::EnvPoint>& points,
                    const std::vector<model::EnvPoint>& selected, model::PointShape shape) {
    EnvEdit out;
    out.points = points;
    for (std::size_t i : selectedIndices(points, selected)) {
        out.points[i].shape = shape;
        if (shape != model::PointShape::Bezier) out.points[i].tension = 0;
        out.selected.push_back(out.points[i]);
    }
    return out;
}

EnvEdit pastePoints(const std::vector<model::EnvPoint>& points, const EnvClip& clip, double atBeat,
                    const EnvScale& scale, const std::string& unit) {
    EnvEdit out;
    if (clip.empty()) {
        out.points = points;
        return out;
    }
    atBeat = std::max(0.0, atBeat);
    const double end = atBeat + clip.points.back().pos;
    for (const model::EnvPoint& p : points)
        if (p.pos < atBeat - 1e-9 || p.pos > end + 1e-9) out.points.push_back(p);
    for (std::size_t i = 0; i < clip.points.size(); ++i) {
        model::EnvPoint p = clip.points[i];
        p.pos += atBeat;
        if (unit != clip.unit) p.value = scale.fromNorm(clip.norms[i]);
        out.points.push_back(p);
        out.selected.push_back(p);
    }
    sortByTime(out.points);
    return out;
}

EnvPointDrag EnvPointDrag::grab(std::vector<model::EnvPoint> points,
                                std::vector<model::EnvPoint> held, std::size_t index) {
    EnvPointDrag drag;
    const auto picked = selectedIndices(points, held);
    drag.now = movePoints(points, held, 0, 0, {});
    drag.base = std::move(points);
    drag.held = std::move(held);
    drag.index = index;
    drag.rank = static_cast<std::size_t>(std::ranges::lower_bound(picked, index) - picked.begin());
    return drag;
}

EnvPointDrag EnvPointDrag::add(std::vector<model::EnvPoint> points, const model::EnvPoint& point) {
    const std::size_t index = insertPoint(points, point);
    EnvPointDrag drag = grab(std::move(points), {point}, index);
    drag.added = true;
    return drag;
}

void EnvPointDrag::move(double beats, double norm, const EnvScale& scale, double end, bool alone) {
    double from = 0, to = end;
    if (alone) {
        if (index > 0) from = base[index - 1].pos;
        if (index + 1 < base.size()) to = std::min(to, base[index + 1].pos);
    }
    now = movePoints(base, held, beats, norm, scale, from, to);
}

std::vector<ui::MenuItem> envPointMenu(EnvPointMenu m) {
    return {{.label = "Insert point", .run = std::move(m.insert)},
            ui::MenuItem::divider(),
            {.label = "Select all points", .run = std::move(m.selectAll), .enabled = m.anyPoints},
            {.label = "Copy points",
             .shortcut = std::move(m.copyKeys),
             .run = std::move(m.copy),
             .enabled = m.anySelected},
            {.label = "Cut points",
             .shortcut = std::move(m.cutKeys),
             .run = std::move(m.cut),
             .enabled = m.anySelected},
            {.label = "Paste points",
             .shortcut = std::move(m.pasteKeys),
             .run = std::move(m.paste),
             .enabled = m.canPaste},
            {.label = "Delete points",
             .shortcut = std::move(m.removeKeys),
             .run = std::move(m.remove),
             .enabled = m.anySelected},
            {.label = "Point shape\u2026", .run = std::move(m.shape), .enabled = m.anySelected}};
}

std::vector<ui::MenuItem> pointShapeMenu(Points selected,
                                         std::function<void(model::PointShape)> pick) {
    using enum model::PointShape;
    std::vector<ui::MenuItem> items;
    for (auto [label, shape] : {std::pair{"Linear", Linear},
                                {"Square", Square},
                                {"Slow start/end", Slow},
                                {"Fast start", FastStart},
                                {"Fast end", FastEnd},
                                {"Bezier", Bezier}})
        items.push_back(
            {.label = label,
             .run = [pick, shape] { pick(shape); },
             .checked = !selected.empty() &&
                        std::ranges::all_of(selected, [&](auto& p) { return p.shape == shape; })});
    return items;
}

}  // namespace supple::views
