// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The rack space's shapes, shared by its hit tests and its painting: where a
// module's knobs, jacks and sockets are, and how a cable hangs.
#pragma once

#include <algorithm>
#include <cmath>
#include <numbers>

#include "rack/rack_scene.h"
#include "rack/rack_space.h"

namespace supple::gui::rack_space_detail {

namespace sd = script::detail;
using rack::PanelItem;
using Kind = PanelItem::Kind;

constexpr float kPi = std::numbers::pi_v<float>;
constexpr float kArc0 = 0.75f * kPi;    // a knob's travel: from bottom left...
constexpr float kArcSpan = 1.5f * kPi;  // ...270 degrees clockwise
constexpr float kJackR = static_cast<float>(rack::kJackSize) / 2;
constexpr float kLabel = 8.5f;    // labels under knobs and jacks
constexpr float kSocketR = 5.5f;  // a plug-in parameter's socket on a plugin module's edge
constexpr float kTitleFont = 11.0f;
constexpr int kManyCables = 8;  // past this, cables not in focus fade

constexpr double D(float x) { return static_cast<double>(x); }

inline float dist(ui::Point a, ui::Point b) { return std::hypot(a.x - b.x, a.y - b.y); }

inline bool isJack(Kind k) { return k == Kind::Input || k == Kind::Output; }
inline bool isParam(Kind k) { return !isJack(k) && k != Kind::Display; }

inline ui::Point centreOf(const RackScene::Module& m, const PanelItem& item) {
    const bool centred = item.kind == Kind::Knob || isJack(item.kind);
    return {static_cast<float>(m.x + (centred ? item.x : item.x + item.w / 2)),
            static_cast<float>(m.y + (centred ? item.y : item.y + item.h / 2))};
}

inline ui::Rect rectOf(const RackScene::Module& m, const PanelItem& item) {
    if (item.kind == Kind::Knob) {
        const float r = static_cast<float>(item.w) / 2;
        const ui::Point c = centreOf(m, item);
        return {c.x - r, c.y - r, 2 * r, 2 * r};
    }
    if (isJack(item.kind)) {
        const ui::Point c = centreOf(m, item);
        return {c.x - kJackR, c.y - kJackR, 2 * kJackR, 2 * kJackR};
    }
    return {static_cast<float>(m.x + item.x), static_cast<float>(m.y + item.y),
            static_cast<float>(item.w), static_cast<float>(item.h)};
}

// A cable's curve: hanging between its ends, deeper the longer it is.
struct Curve {
    ui::Point p0, c0, c1, p1;
};
inline Curve curveOf(ui::Point a, ui::Point b) {
    const float d = dist(a, b);
    const float sag = std::min(160.0f, 0.22f * d + 14.0f) / 0.75f;
    return {a,
            {a.x + (b.x - a.x) / 3, a.y + (b.y - a.y) / 3 + sag},
            {a.x + 2 * (b.x - a.x) / 3, a.y + 2 * (b.y - a.y) / 3 + sag},
            b};
}
inline ui::Point at(const Curve& k, float t) {
    const float u = 1 - t;
    const float a = u * u * u, b = 3 * u * u * t, c = 3 * u * t * t, d = t * t * t;
    return {a * k.p0.x + b * k.c0.x + c * k.c1.x + d * k.p1.x,
            a * k.p0.y + b * k.c0.y + c * k.c1.y + d * k.p1.y};
}

}  // namespace supple::gui::rack_space_detail
