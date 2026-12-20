// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/ui/controls.h"
#include "supple/ui/design.h"

#include <SDL3/SDL_keycode.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "supple/base/fader.h"
#include "supple/ui/root.h"

namespace supple::ui {
namespace {

constexpr double kTopDb = fader::kTopDb, kFloorDb = fader::kFloorDb;
constexpr float kMeterTop = 6.0f, kMeterFloor = -60.0f;

float toDb(float amplitude) { return amplitude > 1e-8f ? 20.0f * std::log10(amplitude) : -150.0f; }

// Modulation (ModulationView): the bar's thickness, how far beside it a press
// still grabs it, and the depth ranges of ADR-0096 per unit.
constexpr float kModBar = 3;
// A depth drag grabs the bar within kModZone units across it (centred on
// it), and a knob's ring between its face's edge + 1 and + 7, as the rack
// knob's ring does.
constexpr float kModZone = 8, kRingIn = 1, kRingOut = 8.5f;  // keep a four-unit grab margin
constexpr double kFaderDepthDb = 48, kPanDepth = 200;
constexpr double kFaderTravelDb = 72;  // a depth drag's dB per fader travel (-60..+12)

Rect grown(const Rect& r, float dx, float dy) {
    return {r.x - dx, r.y - dy, r.w + 2 * dx, r.h + 2 * dy};
}

// A modulation bar along `bar` (horizontal or vertical): `at` places an
// offset along it. The span faint, the live value bright from the base (an
// offset of 0) with a dot at its end.
void paintModBar(Canvas& c, const Theme& t, const Rect& bar, bool horizontal,
                 const ModulationView& m, const std::function<float(double)>& at) {
    const Color cv = t.color("signal-cv");
    auto segment = [&](float a, float b, Color col) {
        const float lo = std::min(a, b), len = std::max(1.0f, std::abs(b - a));
        if (horizontal)
            c.fillRect({lo, bar.y, len, bar.h}, col);
        else
            c.fillRect({bar.x, lo, bar.w, len}, col);
    };
    segment(at(m.low), at(m.high), cv.withAlpha(0.35f));
    if (!m.live) return;
    segment(at(0), at(*m.live), cv);
    const float end = at(*m.live);
    c.fillCircle(horizontal ? Point{end, bar.y + bar.h / 2} : Point{bar.x + bar.w / 2, end}, 2.2f,
                 cv);
}

float meterPos(float db) {
    return std::clamp((db - kMeterFloor) / (kMeterTop - kMeterFloor), 0.0f, 1.0f);
}

// The meter's colour at a level: green up to kMeterGreenDb, yellow at
// kMeterYellowDb, orange at kMeterOrangeDb and red from kMeterRedDb, just
// under 0 dB, upwards; blended between them.
constexpr float kMeterGreenDb = -18, kMeterYellowDb = -9, kMeterOrangeDb = -4, kMeterRedDb = -1;

Color blend(Color a, Color b, float t) {
    return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t, 1.0f};
}

Color levelColor(const Theme& t, float db) {
    const Color green = t.color("meter"), yellow = t.color("meter-hot"),
                red = t.color("meter-clip");
    const Color orange = blend(yellow, red, 0.5f);
    if (db <= kMeterGreenDb) return green;
    if (db <= kMeterYellowDb)
        return blend(green, yellow, (db - kMeterGreenDb) / (kMeterYellowDb - kMeterGreenDb));
    if (db <= kMeterOrangeDb)
        return blend(yellow, orange, (db - kMeterYellowDb) / (kMeterOrangeDb - kMeterYellowDb));
    if (db < kMeterRedDb)
        return blend(orange, red, (db - kMeterOrangeDb) / (kMeterRedDb - kMeterOrangeDb));
    return red;
}

}  // namespace

double faderPosition(double db) { return fader::position(db); }

double faderDb(double position) { return fader::db(position); }

ModulationView modulationSpan(std::span<const ModulationRoute> routes) {
    ModulationView v;
    for (const ModulationRoute& r : routes) {
        const double from = r.unipolar ? 0.0 : -r.depth, to = r.depth;
        v.low += std::min(from, to);
        v.high += std::max(from, to);
    }
    if (!routes.empty()) v.depth = routes.back().depth;
    return v;
}

// ----------------------------------------------------------------- Fader

Fader::Fader(std::string id, Orientation orientation)
    : Node(std::move(id), Role::Slider), orientation_(orientation) {
    focusable = true;
    interactive = true;
    if (orientation_ == Orientation::Vertical) {
        layout.width = SizeRule::fixed(28);
        layout.height = SizeRule::fraction();
    } else {
        layout.width = SizeRule::fraction();
        layout.height = SizeRule::fixed(18);
    }
}

std::string Fader::dbText(double db) {
    if (db <= kFaderSilenceDb + 1e-9) return "-inf";
    char buf[24];
    std::snprintf(buf, sizeof buf, "%+.1f", db);
    return buf;
}

void Fader::setValue(double db) {
    if (dragging_ || db == db_) return;
    db_ = db;
    invalidate();
}

std::string Fader::valueText() const { return dbText(db_) + " dB"; }

void Fader::setModulation(std::optional<ModulationView> m) {
    if (m == mod_) return;
    mod_ = std::move(m);
    if (!mod_) depthDrag_ = false;
    invalidate();
}

Rect Fader::depthZone() const {
    if (!mod_ || !onDepth) return {};
    const Rect bar = modulationBar();
    const float grow = (kModZone - kModBar) / 2;
    return orientation_ == Orientation::Vertical ? grown(bar, grow, 0) : grown(bar, 0, grow);
}

Node* Fader::hitTest(Point p) {
    if (visible && enabled && depthZone().contains(p)) return this;
    return Node::hitTest(p);
}

Rect Fader::modulationBar() const {
    if (!mod_) return {};
    const Rect tr = track();
    return orientation_ == Orientation::Vertical ? Rect{tr.right() + 3, tr.y, kModBar, tr.h}
                                                 : Rect{tr.x, tr.bottom() + 3, tr.w, kModBar};
}

Size Fader::measure(const Canvas&, Size available) {
    return orientation_ == Orientation::Vertical ? Size{28, available.h} : Size{available.w, 18};
}

Rect Fader::track() const {
    const Rect b = bounds();
    return orientation_ == Orientation::Vertical
               ? Rect{b.x + b.w / 2 - 2, b.y + 8, 4, std::max(0.0f, b.h - 16)}
               : Rect{b.x + 6, b.y + b.h / 2 - 2, std::max(0.0f, b.w - 12), 4};
}

void Fader::change(double db, Gesture g) {
    db = std::clamp(db, kFaderSilenceDb, kTopDb);
    if (db != db_ || g == Gesture::Begin || g == Gesture::End) {
        db_ = db;
        invalidate();
        auto callback = onChange;
        if (callback) callback(db_, g);
    }
}

void Fader::paint(Canvas& c) {
    const Theme& t = c.theme();
    const Rect tr = track();
    c.fillRound(tr, 2, t.color("rail"));
    const auto pos = static_cast<float>(faderPosition(db_));
    const float unity = static_cast<float>(faderPosition(0));
    if (orientation_ == Orientation::Vertical) {
        // Scale marks: +6, 0, -6, -12, -24, -48.
        for (double mark : {6.0, 0.0, -6.0, -12.0, -24.0, -48.0}) {
            const float y = tr.bottom() - static_cast<float>(faderPosition(mark)) * tr.h;
            c.fillRect({tr.x - 6, y, mark == 0 ? 16.0f : 4.0f, 1},
                       t.color(mark == 0 ? "ink-quiet" : "rule"));
        }
        const float y = tr.bottom() - pos * tr.h;
        c.fillRect({tr.x, y, tr.w, tr.bottom() - y}, t.color("accent").withAlpha(0.55f));
        const Rect cap{bounds().x + 2, y - 7, bounds().w - 4, 14};
        const bool paper = t.design() == Design::Linen;
        const bool ion = t.design() == Design::Ion;
        const auto trim = t.color(focused() || dragging_ ? "focus" : "cap");
        const float radius = paper ? 1.f : ion ? 5.f : 3.f;
        if (t.design() == Design::Ochre) {
            const auto face = trim.toward(t.color("white"), 0.23f);
            c.gradient(cap, 2, face, trim.toward(t.color("black"), 0.42f));
            c.strokeRound(cap, 2, t.color("rail"));
            c.fillRect({cap.x + 1, y - 3, cap.w - 2, 6}, face);
            c.fillRect({cap.x + 2, y - 6, cap.w - 4, 1}, t.color("white").withAlpha(0.44f));
            c.fillRect({cap.x + 2, y + 4, cap.w - 4, 1}, t.color("cap-ink").withAlpha(0.47f));
        } else if (ion || paper) {
            c.fillRound(cap, radius, ion ? t.color("key") : trim);
            if (ion) c.strokeRound(cap, radius, trim, 1.5f);
        } else {
            c.gradient(cap, radius, trim.toward(t.color("white"), 0.62f),
                       trim.toward(t.color("black"), 0.33f));
            c.strokeRound(cap, radius, t.color("rail"));
            for (float d : {-4, 4})
                c.fillRect({cap.x + 4, y + d, cap.w - 8, 1}, t.color("cap-ink").withAlpha(0.3f));
        }
        c.fillRect({cap.x + 2, std::round(y) - 1, cap.w - 4, 2},
                   t.color(ion ? "accent" : "cap-ink"));
        // Over the cap: the live value starts at the base, under the hand.
        if (mod_)
            paintModBar(c, t, modulationBar(), false, *mod_, [&](double offset) {
                const double db = std::clamp(db_ + offset, kFaderSilenceDb, kTopDb);
                return tr.bottom() - static_cast<float>(faderPosition(db)) * tr.h;
            });
        (void)unity;
    } else {
        const float x = tr.x + pos * tr.w;
        c.fillRect({tr.x + unity * tr.w, tr.y - 3, 1, tr.h + 6}, t.color("ink-quiet"));
        c.fillRect({tr.x, tr.y, x - tr.x, tr.h}, t.color("accent").withAlpha(0.55f));
        const Rect cap{x - 5, bounds().y + 2, 10, bounds().h - 4};
        drawThumb(c, cap, dragging_ || focused() || hovered());
        if (mod_)
            paintModBar(c, t, modulationBar(), true, *mod_, [&](double offset) {
                const double db = std::clamp(db_ + offset, kFaderSilenceDb, kTopDb);
                return tr.x + static_cast<float>(faderPosition(db)) * tr.w;
            });
    }
}

bool Fader::onPointer(const PointerEvent& e) {
    if (e.type == PointerEvent::Type::Down || e.type == PointerEvent::Type::Wheel)
        gestureMods_ = e.mods;
    using T = PointerEvent::Type;
    switch (e.type) {
        case T::Down: {
            if (e.button != 1) return false;
            if (Root* r = root()) r->focus(this);
            const Rect tr = track();
            const float at = static_cast<float>(faderPosition(db_));
            const Rect cap =
                orientation_ == Orientation::Vertical
                    ? Rect{bounds().x + 2, tr.bottom() - at * tr.h - 7, bounds().w - 4, 14}
                    : Rect{tr.x + at * tr.w - 5, bounds().y + 2, 10, bounds().h - 4};
            // A press in the bar's zone, clear of the cap: depth.
            if (depthZone().contains(e.pos) && !cap.contains(e.pos)) {
                depthDrag_ = true;
                press_ = e.pos;
                pressDepth_ = mod_->depth;
                if (Root* r = root()) r->capture(this);
                onDepth(pressDepth_, Gesture::Begin);
                return true;
            }
            if (e.clicks >= 2) {  // reset to unity
                change(0.0, Gesture::Set);
                return true;
            }
            dragging_ = true;
            press_ = e.pos;
            pressDb_ = db_;
            if (Root* r = root()) r->capture(this);
            change(db_, Gesture::Begin);
            return true;
        }
        case T::Move: {
            if (depthDrag_) {
                const Rect tr = track();
                const float delta = orientation_ == Orientation::Vertical
                                        ? (press_.y - e.pos.y) / std::max(1.0f, tr.h)
                                        : (e.pos.x - press_.x) / std::max(1.0f, tr.w);
                const double scale = (e.mods & kShift) ? 0.1 : 1.0;
                const double depth =
                    std::clamp(pressDepth_ + static_cast<double>(delta) * kFaderTravelDb * scale,
                               -kFaderDepthDb, kFaderDepthDb);
                if (mod_) mod_->depth = depth;
                if (onDepth) onDepth(depth, Gesture::Move);
                return true;
            }
            if (!dragging_) return false;
            // Relative drags: grabbing the cap never jumps; Shift is fine.
            const Rect tr = track();
            const float delta = orientation_ == Orientation::Vertical
                                    ? (press_.y - e.pos.y) / std::max(1.0f, tr.h)
                                    : (e.pos.x - press_.x) / std::max(1.0f, tr.w);
            const double scale = (e.mods & kShift) ? 0.1 : 1.0;
            const double pos =
                std::clamp(faderPosition(pressDb_) + static_cast<double>(delta) * scale, 0.0, 1.0);
            change(faderDb(pos), Gesture::Move);
            return true;
        }
        case T::Cancel:
        case T::Up:
            if (depthDrag_) {
                depthDrag_ = false;
                if (Root* r = root()) r->capture(nullptr);
                if (onDepth) onDepth(mod_ ? mod_->depth : pressDepth_, Gesture::End);
                return true;
            }
            if (!dragging_) return false;
            dragging_ = false;
            if (Root* r = root()) r->capture(nullptr);
            change(db_, Gesture::End);
            return true;
        case T::Wheel: {
            if (!wheel) return false;  // the wheel scrolls what holds it
            const double step = (e.mods & kShift) ? 0.1 : 0.5;
            const double base = db_ <= kFloorDb ? kFloorDb : db_;
            change(base + static_cast<double>(e.wheelY) * step, Gesture::Set);
            return true;
        }
        default:
            return false;
    }
}

bool Fader::onKey(const KeyEvent& e) {
    gestureMods_ = e.mods;
    const double step = (e.mods & kShift) ? 0.1 : 1.0;
    switch (e.key) {
        case SDLK_UP:
        case SDLK_RIGHT:
            change(std::max(db_, kFloorDb) + step, Gesture::Set);
            return true;
        case SDLK_DOWN:
        case SDLK_LEFT:
            change(db_ - step <= kFloorDb ? kFaderSilenceDb : db_ - step, Gesture::Set);
            return true;
        case SDLK_0:
        case SDLK_HOME:
            change(0.0, Gesture::Set);
            return true;
        default:
            return false;
    }
}

// ----------------------------------------------------------------- PanControl

PanControl::PanControl(std::string id) : Node(std::move(id), Role::Slider) {
    focusable = true;
    interactive = true;
    layout.width = SizeRule::fraction();
    layout.height = SizeRule::fixed(16);
}

void PanControl::setValue(double pan) {
    if ((dragging_ && part_ == 0) || pan == pan_) return;
    pan_ = pan;
    invalidate();
}

void PanControl::setSecond(double value) {
    if ((dragging_ && part_ == 1) || value == second_) return;
    second_ = value;
    invalidate();
}

void PanControl::setSplit(Split split) {
    if (split == split_) return;
    split_ = split;
    dragging_ = false;
    part_ = 0;
    invalidate();
}

namespace {
std::string position(double pan) {
    if (std::abs(pan) < 0.5) return "C";
    char buf[16];
    std::snprintf(buf, sizeof buf, "%.0f%s", std::abs(pan), pan < 0 ? "L" : "R");
    return buf;
}
}  // namespace

std::string PanControl::valueText() const {
    char buf[16];
    switch (split_) {
        case Split::Dual:
            return position(pan_) + " / " + position(second_);
        case Split::Width:
            std::snprintf(buf, sizeof buf, "%.0f%%", second_);
            return position(pan_) + ", width " + buf;
        case Split::None:
        default:
            return position(pan_);
    }
}

Size PanControl::measure(const Canvas&, Size available) { return {available.w, 16}; }

void PanControl::setModulation(int part, std::optional<ModulationView> m) {
    if (part < 0 || part > 1 || m == mod_[part]) return;
    mod_[part] = std::move(m);
    if (!mod_[part]) depthDrag_ = false;
    invalidate();
}

Rect PanControl::depthZone(int part) const {
    if (part < 0 || part > 1 || !mod_[part] || !onDepth) return {};
    const Rect bar = modulationBar(part);
    return grown(bar, 0, (kModZone - bar.h) / 2);
}

Node* PanControl::hitTest(Point p) {
    if (visible && enabled && (depthZone(0).contains(p) || depthZone(1).contains(p))) return this;
    return Node::hitTest(p);
}

Rect PanControl::modulationBar(int part) const {
    if (part < 0 || part > 1 || !mod_[part]) return {};
    const Rect tr = track(part);
    return {tr.x, tr.bottom() + 0.5f, tr.w, 2};  // the 3 units under the track
}

double PanControl::home(int part) const {
    if (split_ == Split::Dual) return part == 0 ? -100 : 100;
    return part == 0 ? 0 : 100;  // the pan centred; the width as recorded
}

Rect PanControl::track(int part) const {
    const Rect b = bounds();
    const Rect whole{b.x + 2, b.y + 3, b.w - 4, b.h - 6};
    if (split_ == Split::None) return whole;
    const float half = (whole.w - 2) / 2;
    return {part == 0 ? whole.x : whole.x + half + 2, whole.y, half, whole.h};
}

void PanControl::change(int part, double value, Gesture g) {
    value = std::clamp(std::round(value * 10) / 10, -100.0, 100.0);
    double& held = part == 0 ? pan_ : second_;
    if (value != held || g == Gesture::Begin || g == Gesture::End) {
        held = value;
        part_ = part;
        invalidate();
        auto callback = part == 0 ? onChange : onSecondChange;
        if (callback) callback(held, g);
    }
}

void PanControl::paint(Canvas& c) {
    const Theme& t = c.theme();
    for (int part = 0; part < (split_ == Split::None ? 1 : 2); ++part) {
        const Rect tr = track(part);
        const double value = part == 0 ? pan_ : second_;
        const float mid = tr.x + tr.w / 2, cy = tr.y + tr.h / 2;
        const float x = mid + static_cast<float>(value / 100.0) * (tr.w / 2);
        const bool width = split_ == Split::Width && part == 1;
        const bool active = (dragging_ || focused()) && (split_ == Split::None || part == part_);
        if (rotary && tr.w >= 18 && tr.h >= 16) {
            constexpr float centre = -1.57079633f, sweep = 2.32f;
            const float angle = centre + sweep * static_cast<float>(value / 100.);
            const auto marker = t.color(width ? "signal-cv" : "accent");
            const bool paper = t.design() == Design::Linen;
            const bool ion = t.design() == Design::Ion;
            const Point pivot{mid, cy};
            const float radius = std::min(15.f, std::min(tr.h, tr.w) * 0.5f - 1);
            c.strokeArc(pivot, radius, centre - sweep, centre + sweep, t.color("rail"), 2.f);
            if (std::abs(value) > 0.1)
                c.strokeArc(pivot, radius, std::min(angle, centre), std::max(angle, centre), marker,
                            2.25f);
            const float inner = radius - 3;
            drawDialCap(c, pivot, inner, active || hovered());
            if (t.design() == Design::Ochre && inner >= 8)
                for (int tick = -4; tick <= 4; ++tick) {
                    const float a = centre + static_cast<float>(tick) * sweep / 4;
                    const auto edge = [&](float d) {
                        return Point{mid + d * std::cos(a), cy + d * std::sin(a)};
                    };
                    c.line(edge(radius - 0.5f), edge(radius + 1.5f),
                           t.color(tick ? "ink-faint" : "cap"));
                }
            auto point = [&](float r) {
                return Point{mid + r * std::cos(angle), cy + r * std::sin(angle)};
            };
            if (ion)
                c.fillCircle(point(inner * 0.68f), 1.9f, marker);
            else
                c.line(point(inner * 0.18f), point(inner - 0.5f), t.color(paper ? "white" : "ink"),
                       1.7f);
            if (split_ == Split::None && tr.w >= 58) {
                for (int side : {-1, 1}) {
                    const bool lit = value * side > 0.5;
                    c.text({mid + static_cast<float>(side) * (tr.w / 4 + 9) - 6, cy - 7, 12, 14},
                           side < 0 ? "L" : "R", Font::Mono, t.type("micro"),
                           t.color(lit ? "accent" : "ink-faint"), kCenter | kMiddle);
                }
            }
        } else {
            c.fillRound({tr.x, cy - 2, tr.w, 4}, 2, t.color("rail"));
            c.fillRect({std::min(mid, x), cy - 2, std::abs(x - mid), 4},
                       t.color(width ? "ink-quiet" : "accent"));
            c.fillRect({std::round(mid), cy - 4, 1, 8}, t.color("ink-faint"));
            c.fillRound({x - 2, cy - 4, 4, 8}, t.design() == Design::Linen ? 0.f : 2.f,
                        t.color(active || hovered() ? "focus" : "cap"));
        }
        if (mod_[part])
            paintModBar(c, t, modulationBar(part), true, *mod_[part], [&](double offset) {
                const double v = std::clamp(value + offset, -100.0, 100.0);
                return mid + static_cast<float>(v / 100.0) * (tr.w / 2);
            });
    }
}

bool PanControl::onPointer(const PointerEvent& e) {
    if (e.type == PointerEvent::Type::Down || e.type == PointerEvent::Type::Wheel)
        gestureMods_ = e.mods;
    using T = PointerEvent::Type;
    // Split: the bar under the pointer (the right half is the second).
    const int under = split_ != Split::None && e.pos.x >= track(1).x - 1 ? 1 : 0;
    switch (e.type) {
        case T::Down: {
            if (e.button != 1) return false;
            if (Root* r = root()) r->focus(this);
            part_ = under;
            // A press in a bar's modulation zone: a depth drag.
            if (depthZone(under).contains(e.pos)) {
                depthDrag_ = true;
                press_ = e.pos;
                pressDepth_ = mod_[under]->depth;
                if (Root* r = root()) r->capture(this);
                onDepth(under, pressDepth_, Gesture::Begin);
                return true;
            }
            if (e.clicks >= 2) {
                change(under, home(under), Gesture::Set);
                return true;
            }
            dragging_ = true;
            press_ = e.pos;
            pressValue_ = under == 0 ? pan_ : second_;
            if (Root* r = root()) r->capture(this);
            change(under, pressValue_, Gesture::Begin);
            return true;
        }
        case T::Move: {
            if (depthDrag_) {
                const double scale = (e.mods & kShift) ? 0.1 : 1.0;
                const double depth = std::clamp(
                    pressDepth_ +
                        static_cast<double>((e.pos.x - press_.x) /
                                            std::max(rotary ? 96.f : 1.f, track(part_).w)) *
                            200 * scale,
                    -kPanDepth, kPanDepth);
                if (mod_[part_]) mod_[part_]->depth = depth;
                if (onDepth) onDepth(part_, depth, Gesture::Move);
                return true;
            }
            if (!dragging_) return false;
            const double scale = (e.mods & kShift) ? 0.1 : 1.0;
            change(
                part_,
                pressValue_ + static_cast<double>((e.pos.x - press_.x) /
                                                  std::max(rotary ? 96.f : 1.f, track(part_).w)) *
                                  200 * scale,
                Gesture::Move);
            return true;
        }
        case T::Cancel:
        case T::Up:
            if (depthDrag_) {
                depthDrag_ = false;
                if (Root* r = root()) r->capture(nullptr);
                if (onDepth)
                    onDepth(part_, mod_[part_] ? mod_[part_]->depth : pressDepth_, Gesture::End);
                return true;
            }
            if (!dragging_) return false;
            dragging_ = false;
            if (Root* r = root()) r->capture(nullptr);
            change(part_, part_ == 0 ? pan_ : second_, Gesture::End);
            return true;
        case T::Wheel: {
            if (!wheel) return false;  // the wheel scrolls what holds it
            part_ = under;
            const double value = under == 0 ? pan_ : second_;
            change(under, value + static_cast<double>(e.wheelY) * ((e.mods & kShift) ? 1 : 5),
                   Gesture::Set);
            return true;
        }
        default:
            return false;
    }
}

bool PanControl::onKey(const KeyEvent& e) {
    gestureMods_ = e.mods;
    const double step = (e.mods & kShift) ? 1 : 5;
    const double value = part_ == 0 ? pan_ : second_;
    switch (e.key) {
        case SDLK_LEFT:
            change(part_, value - step, Gesture::Set);
            return true;
        case SDLK_RIGHT:
            change(part_, value + step, Gesture::Set);
            return true;
        case SDLK_UP:
        case SDLK_DOWN:
            // Split: up and down choose the bar the arrows move.
            if (split_ == Split::None) return false;
            part_ = e.key == SDLK_DOWN ? 1 : 0;
            invalidate();
            return true;
        case SDLK_0:
        case SDLK_HOME:
            change(part_, home(part_), Gesture::Set);
            return true;
        default:
            return false;
    }
}

// ------------------------------------------------------------------------- Slider

Slider::Slider(std::string id) : Node(std::move(id), Role::Slider) {
    focusable = true;
    interactive = true;
    layout.width = SizeRule::fraction();
    layout.height = SizeRule::fixed(20);
}

void Slider::setValue(double value) {
    const double v = std::clamp(value, 0.0, 1.0);
    if (v == value_) return;
    value_ = v;
    invalidate();
}

Size Slider::measure(const Canvas&, Size available) { return {available.w, 20}; }

void Slider::setModulation(std::optional<ModulationView> m) {
    if (m == mod_) return;
    mod_ = std::move(m);
    if (!mod_) depthDrag_ = false;
    invalidate();
}

namespace {
Rect sliderBar(const Rect& b) {
    return {b.x + Slider::kInset, b.y + b.h / 2 + 3, std::max(1.0f, b.w - 2 * Slider::kInset),
            kModBar};
}
}  // namespace

bool Slider::onModulation(Point p) const {
    if (!mod_ || !onDepth) return false;
    const Rect b = bounds();
    const float hx = b.x + kInset + static_cast<float>(value_) * (b.w - 2 * kInset);
    const Rect cap{hx - 4, b.y + 2, 8, b.h - 4};
    return grown(sliderBar(b), 0, (kModZone - kModBar) / 2).contains(p) && !cap.contains(p);
}

Node* Slider::hitTest(Point p) {
    if (visible && enabled && onModulation(p)) return this;
    return Node::hitTest(p);
}

void Slider::paintModulationBar(Canvas& c) const {
    if (!mod_) return;
    const Rect b = bounds();
    paintModBar(c, c.theme(), sliderBar(b), true, *mod_, [&](double offset) {
        return b.x + kInset +
               static_cast<float>(std::clamp(value_ + offset, 0.0, 1.0)) * (b.w - 2 * kInset);
    });
}

Rect Slider::track() const {
    const Rect b = bounds();
    return {b.x + kInset, b.y, std::max(1.0f, b.w - 2 * kInset), b.h};
}

double Slider::dragDelta(Point from, Point to) const {
    return static_cast<double>(to.x - from.x) / static_cast<double>(std::max(1.0f, track().w));
}

void Slider::change(double value, Gesture g) {
    const double v = std::clamp(value, 0.0, 1.0);
    if (v != value_ || g == Gesture::Begin || g == Gesture::End) {
        value_ = v;
        invalidate();
        auto callback = onChange;
        if (callback) callback(value_, g);
    }
}

void Slider::paint(Canvas& c) {
    const Theme& t = c.theme();
    const Rect b = bounds();
    const float y = b.y + b.h / 2;
    const auto start = b.x + kInset;
    const auto width = std::max(0.f, b.w - 2 * kInset);
    const auto hx = start + static_cast<float>(value_) * width;
    c.fillRound({start, y - 1.5f, width, 3}, 1.5f, t.color("rail"));
    c.fillRound({start, y - 1.5f, hx - start, 3}, 1.5f, t.color(enabled ? "accent" : "ink-faint"));
    const float h = std::min(14.f, b.h - 3);
    drawThumb(c, {hx - 4, y - h / 2, 8, h}, dragging_ || hovered() || focused());
    paintModulationBar(c);  // over the cap, as a fader's
}

bool Slider::onPointer(const PointerEvent& e) {
    using T = PointerEvent::Type;
    switch (e.type) {
        case T::Down:
            if (e.button != 1) return false;
            if (Root* r = root()) r->focus(this);
            // A press on the bar (the knob's ring): depth.
            if (onModulation(e.pos)) {
                depthDrag_ = true;
                press_ = e.pos;
                pressDepth_ = mod_->depth;
                if (Root* r = root()) r->capture(this);
                onDepth(pressDepth_, Gesture::Begin);
                return true;
            }
            if (e.clicks >= 2) {  // reset to the caller's default
                change(defaultValue_, Gesture::Set);
                return true;
            }
            dragging_ = true;
            press_ = e.pos;
            pressValue_ = value_;
            if (Root* r = root()) r->capture(this);
            change(value_, Gesture::Begin);  // a press never jumps the value
            return true;
        case T::Move: {
            if (depthDrag_) {
                const double scale = (e.mods & kShift) ? 0.1 : 1.0;
                const double depth =
                    std::clamp(pressDepth_ + dragDelta(press_, e.pos) * scale, -1.0, 1.0);
                if (mod_) mod_->depth = depth;
                if (onDepth) onDepth(depth, Gesture::Move);
                return true;
            }
            if (!dragging_) return false;
            const double scale = (e.mods & kShift) ? 0.1 : 1.0;
            change(pressValue_ + dragDelta(press_, e.pos) * scale, Gesture::Move);
            return true;
        }
        case T::Cancel:
        case T::Up:
            if (depthDrag_) {
                depthDrag_ = false;
                if (Root* r = root()) r->capture(nullptr);
                if (onDepth) onDepth(mod_ ? mod_->depth : pressDepth_, Gesture::End);
                return true;
            }
            if (!dragging_) return false;
            dragging_ = false;
            if (Root* r = root()) r->capture(nullptr);
            change(value_, Gesture::End);
            return true;
        case T::Wheel:
            if (!wheel) return false;  // the wheel scrolls what holds it
            change(value_ + static_cast<double>(e.wheelY) * ((e.mods & kShift) ? 0.005 : 0.02),
                   Gesture::Set);
            return true;
        default:
            return false;
    }
}

bool Slider::onKey(const KeyEvent& e) {
    const double step = (e.mods & kShift) ? 0.001 : 0.01;
    switch (e.key) {
        case SDLK_RIGHT:
        case SDLK_UP:
            change(value_ + step, Gesture::Set);
            return true;
        case SDLK_LEFT:
        case SDLK_DOWN:
            change(value_ - step, Gesture::Set);
            return true;
        case SDLK_HOME:
            change(0.0, Gesture::Set);
            return true;
        case SDLK_END:
            change(1.0, Gesture::Set);
            return true;
        default:
            return false;
    }
}

std::string Slider::valueText() const {
    char buf[16];
    std::snprintf(buf, sizeof buf, "%.4f", value_);
    return buf;
}

// ----------------------------------------------------------------- Knob

Knob::Knob(std::string id) : Slider(std::move(id)) {
    layout.width = layout.height = SizeRule::fixed(24);
    setDefault(0.5);
    setValue(0.5);
}

void Knob::setValue(double value) {
    if (!dragging()) Slider::setValue(value);
}

Size Knob::measure(const Canvas&, Size) { return {24, 24}; }

double Knob::dragDelta(Point from, Point to) const {
    return static_cast<double>(from.y - to.y) / 150.0;
}

bool Knob::onPointer(const PointerEvent& e) {
    // A reset is an explicit Set even when effective readback already equals
    // the default (the requested setting may still be different).
    const bool resetUnchanged = e.type == PointerEvent::Type::Down && e.button == 1 &&
                                e.clicks >= 2 && value() == defaultValue();
    const bool handled = Slider::onPointer(e);
    if (resetUnchanged) {
        auto callback = onChange;
        if (callback) callback(defaultValue(), Gesture::Set);
    }
    return handled;
}

bool Knob::onModulation(Point p) const {
    if (!mod_ || !onDepth) return false;
    const Rect b = bounds();
    const float radius = std::max(1.0f, std::min(b.w, b.h) / 2 - 4.5f);
    const float dx = p.x - (b.x + b.w / 2), dy = p.y - (b.y + b.h / 2);
    const float d = std::sqrt(dx * dx + dy * dy);
    return d > radius + kRingIn && d <= radius + kRingOut;  // the ring around the face
}

void Knob::paint(Canvas& c) {
    const Theme& t = c.theme();
    const Rect b = bounds();
    const Point centre{b.x + b.w / 2, b.y + b.h / 2};
    const float radius = std::max(1.0f, std::min(b.w, b.h) / 2 - 4.5f);
    constexpr float pi = 3.14159265358979323846f;
    const float angle = -pi / 2 + static_cast<float>(value() - 0.5) * 1.5f * pi;
    c.strokeArc(centre, radius + 2, -1.25f * pi, 0.25f * pi, t.color("rail"), 2);
    if (!mod_ && value() > 0.001)
        c.strokeArc(centre, radius + 2, -1.25f * pi, angle,
                    t.color(enabled ? "accent" : "ink-faint"), 2);
    if (mod_) {  // the rack knob's ring, on the travel's arc
        const Color cv = t.color("signal-cv");
        auto at = [&](double offset) {
            return -pi / 2 +
                   static_cast<float>(std::clamp(value() + offset, 0.0, 1.0) - 0.5) * 1.5f * pi;
        };
        auto arc = [&](float from, float to, Color col) {
            if (std::abs(to - from) > 0.01f)
                c.strokeArc(centre, radius + 2, std::min(from, to), std::max(from, to), col, 2);
        };
        arc(at(mod_->low), at(mod_->high), cv.withAlpha(0.35f));
        if (mod_->live) {
            arc(at(0), at(*mod_->live), cv);
            const float end = at(*mod_->live);
            c.fillCircle(
                {centre.x + std::cos(end) * (radius + 2), centre.y + std::sin(end) * (radius + 2)},
                2.0f, cv);
        }
    }
    const bool active = dragging() || focused() || hovered();
    const auto surface = t.color(active ? "hover" : "key");
    c.fillCircle(centre, radius, surface);
    c.strokeCircle(centre, radius, t.color(active ? "focus" : "key-edge"));
    const Point direction{std::cos(angle), std::sin(angle)};
    auto at = [&](float fraction) {
        return Point{centre.x + direction.x * radius * fraction,
                     centre.y + direction.y * radius * fraction};
    };
    if (t.design() == Design::Ion)
        c.fillCircle(at(0.65f), std::clamp(radius * 0.18f, 1.1f, 3.f), t.color("accent"));
    else
        c.line(at(0.24f), at(0.95f), t.color("ink"), 2);
}

// ----------------------------------------------------------------- Meter

Meter::Meter(std::string id, bool vertical) : Node(std::move(id)), vertical_(vertical) {
    interactive = true;
    if (vertical_) {
        layout.width = SizeRule::fixed(12);
        layout.height = SizeRule::fraction();
    } else {
        layout.width = SizeRule::fraction();
        layout.height = SizeRule::fixed(8);
    }
}

void Meter::reset() {
    for (int ch = 0; ch < 2; ++ch) {
        peakDb_[ch] = rmsDb_[ch] = holdDb_[ch] = -150;
        clip_[ch] = false;
    }
    const bool had = maxDb_ > kNoPeak;
    maxDb_ = kNoPeak;
    invalidate();
    if (had && onPeak) onPeak();
}

void Meter::clearPeak() {
    clip_[0] = clip_[1] = false;
    holdDb_[0] = holdDb_[1] = -150;
    const bool had = maxDb_ > kNoPeak;
    maxDb_ = kNoPeak;
    invalidate();
    if (had && onPeak) onPeak();
}

float Meter::position(float db) { return meterPos(db); }

Color Meter::colorAt(const Theme& theme, float db) { return levelColor(theme, db); }

void Meter::push(const float peak[2], const float rms[2],
                 std::chrono::steady_clock::time_point now) {
    tick(now);
    bool moved = false, told = false;
    for (int ch = 0; ch < 2; ++ch) {
        const float p = toDb(peak[ch]), r = toDb(rms[ch]);
        if (p > peakDb_[ch]) {
            peakDb_[ch] = p;
            moved = true;
        }
        if (r > rmsDb_[ch]) {
            rmsDb_[ch] = r;
            moved = true;
        }
        if (p >= holdDb_[ch]) {
            holdDb_[ch] = p;
            holdAt_[ch] = now;
        }
        if (peak[ch] >= 1.0f) clip_[ch] = true;
        if (p > maxDb_) {
            // Told in tenths: a readout has nothing new to show for less.
            if (std::round(p * 10) != std::round(maxDb_ * 10)) told = true;
            maxDb_ = p;
        }
    }
    if (moved) invalidate();
    if (told && onPeak) onPeak();
}

void Meter::tick(std::chrono::steady_clock::time_point now) {
    if (last_.time_since_epoch().count() == 0) last_ = now;
    const float dt = std::chrono::duration<float>(now - last_).count();
    last_ = now;
    bool moving = false;
    for (int ch = 0; ch < 2; ++ch) {
        // Peaks fall at 26 dB/s, RMS at 20 dB/s; holds stay 1.5 s, then fall.
        // A meter already at the floor is at rest: nothing to draw and no
        // animation frame to ask for (an idle meter must not cost anything).
        auto fall = [&](float& value, float dbPerSecond) {
            if (value <= kMeterFloor) return;
            const float next = std::max(static_cast<float>(kMeterFloor), value - dbPerSecond * dt);
            if (next == value) return;
            value = next;
            moving = true;
        };
        fall(peakDb_[ch], 26.0f);
        fall(rmsDb_[ch], 20.0f);
        if (now - holdAt_[ch] > std::chrono::milliseconds(1500)) fall(holdDb_[ch], 40.0f);
    }
    if (moving) {
        invalidate();
        if (Root* r = root()) r->requestAnimationFrame();
    }
}

bool Meter::moving() const {
    for (int ch = 0; ch < 2; ++ch)
        if (peakDb_[ch] > kMeterFloor || rmsDb_[ch] > kMeterFloor || holdDb_[ch] > kMeterFloor)
            return true;
    return false;
}

namespace {
// A peak needle and an inner RMS arc share the same dBFS transfer, hold
// time and clip latch as the bar meters. There is no VU approximation or
// separate smoothing stage in the audio path.
void drawDial(Canvas& c, Rect box, int channel, float peak, float rms, float hold, bool clip) {
    const auto& t = c.theme();
    const auto ink = t.color("dial-print");
    const auto red = t.color("dial-hot");
    const auto paper = t.color("dial-paper");
    c.fillRound(box, 4, t.color("rail"));
    const auto b = box.inset(2);
    c.gradient(b, 2, paper.toward(ink, 0.17f), paper.toward(t.color("white"), 0.2f));
    c.strokeRound(b, 2, ink.withAlpha(0.75f));
    const Point hub{std::floor(b.x + b.w / 2), b.bottom() - 4};
    const float radius = std::min(b.h - 22, b.w * 0.355f);
    constexpr float centre = -1.57079633f, sweep = 1.05f;
    auto angle = [](float db) { return centre + sweep * (2 * meterPos(db) - 1); };
    auto at = [&](float db, float r) {
        return Point{hub.x + r * std::cos(angle(db)), hub.y + r * std::sin(angle(db))};
    };
    c.strokeArc(hub, radius, angle(kMeterFloor), angle(0), ink, 1);
    c.strokeArc(hub, radius, angle(0), angle(kMeterTop), red, 2.5f);
    for (int tick = -60; tick <= 6; tick += 3) {
        const float db = static_cast<float>(tick);
        const bool main = tick % 12 == 0;
        const auto pen = tick >= 0 ? red : ink;
        c.line(at(db, radius - 0.5f), at(db, radius + (main ? 4 : 2)), pen, main ? 1.1f : 0.65f);
        if (main && tick > -60 && (radius >= 33 || tick % 24 == 0)) {
            const auto p = at(db, radius + 10);
            c.text({p.x - 9, p.y - 5, 18, 10}, std::to_string(tick), Font::MonoBold, 8.5f, pen,
                   kCenter | kMiddle);
        }
    }
    if (rms > kMeterFloor)
        c.strokeArc(hub, radius - 3, angle(kMeterFloor), angle(rms), ink.withAlpha(0.53f), 2.f);
    if (hold > kMeterFloor) c.line(at(hold, radius - 4), at(hold, radius + 4), red, 1.5f);
    c.text({b.x + 3, b.bottom() - 16, 13, 15}, channel ? "R" : "L", Font::UiBold, 10, ink,
           kCenter | kMiddle);
    c.fillCircle({b.right() - 8, b.bottom() - 8}, 3, clip ? red : ink.withAlpha(0.24f));
    c.text({hub.x - 18, hub.y - 20, 36, 12}, "dBFS", Font::UiBold, 9, ink.withAlpha(0.79f),
           kCenter | kMiddle);
    const auto tip = at(peak, radius + 2);
    c.line({hub.x + 1, hub.y}, {tip.x + 1, tip.y + 1}, ink.withAlpha(0.24f), 1.3f);
    c.line(hub, tip, peak >= 0 ? red : ink, 1.35f);
    c.fillCircle(hub, 3.5f, ink);
    c.fillCircle(hub, 1.25f, paper);
}
}  // namespace

void Meter::paint(Canvas& c) {
    const Theme& t = c.theme();
    const Rect b = bounds();
    if (b.empty()) return;
    if (t.design() == Design::Ochre && !vertical_ && b.h >= 50 && b.w >= 186) {
        const float half = (b.w - 4) / 2;
        for (int ch = 0; ch < 2; ++ch)
            drawDial(c, {b.x + (ch ? half + 4 : 0), b.y, half, b.h}, ch, peakDb_[ch], rmsDb_[ch],
                     holdDb_[ch], clip_[ch]);
        return;
    }
    // A well, darker than any surface a meter stands on, so an idle meter
    // still shows where the level will be.
    c.fillRect(b, t.color("well"));
    const float gap = 1;
    for (int ch = 0; ch < 2; ++ch) {
        Rect lane =
            vertical_
                ? Rect{b.x + static_cast<float>(ch) * (b.w / 2), b.y + 4, b.w / 2 - gap, b.h - 4}
                : Rect{b.x + 4, b.y + static_cast<float>(ch) * (b.h / 2), b.w - 4, b.h / 2 - gap};
        // From `from` up to `to` along the lane, both as positions 0..1.
        auto span = [&](float from, float to, Color col) {
            if (to <= from) return;
            if (vertical_)
                c.fillRect({lane.x, lane.bottom() - to * lane.h, lane.w, (to - from) * lane.h},
                           col);
            else
                c.fillRect({lane.x + from * lane.w, lane.y, (to - from) * lane.w, lane.h}, col);
        };
        // A bar's colour belongs to the level, not to the bar: green low
        // down, through yellow and orange, to red from just under 0 dB up
        // (levelColor). The steady green and red parts are one rectangle
        // each; between them the colour changes in thin bands.
        // The peak is fainter than the RMS over it where both are green;
        // from yellow up it is at full strength, so a warm colour is never
        // a dim one.
        const float warm = meterPos(kMeterGreenDb), red = meterPos(kMeterRedDb);
        const float band = 2.0f / std::max(1.0f, vertical_ ? lane.h : lane.w);
        auto fill = [&](float db, float alpha) {
            const float p = meterPos(db);
            span(0, std::min(p, warm), levelColor(t, kMeterGreenDb).withAlpha(alpha));
            for (float at = warm; at < std::min(p, red); at += band) {
                const float to = std::min({at + band, p, red});
                const float mid = kMeterFloor + (at + to) / 2 * (kMeterTop - kMeterFloor);
                const float rise = std::clamp(
                    (mid - kMeterGreenDb) / (kMeterYellowDb - kMeterGreenDb), 0.0f, 1.0f);
                span(at, to, levelColor(t, mid).withAlpha(alpha + (1 - alpha) * rise));
            }
            span(red, p, levelColor(t, kMeterRedDb));
        };
        fill(peakDb_[ch], 0.55f);
        fill(rmsDb_[ch], 1.0f);
        if (t.design() == Design::Ion && (vertical_ ? lane.w : lane.h) >= 4) {
            // Separate the illuminated segments, including those at rest.
            const float length = vertical_ ? lane.h : lane.w;
            const float idle = meterPos(peakDb_[ch]) * length;
            for (float d = 0; d + 5 <= length; d += 5) {
                auto segment = vertical_ ? Rect{lane.x, lane.bottom() - d - 4, lane.w, 4}
                                         : Rect{lane.x + d, lane.y, 4, lane.h};
                if (d > idle) c.fillRect(segment, t.color("rule").withAlpha(0.52f));
                if (vertical_)
                    c.fillRect({segment.x, segment.y - 1, segment.w, 1}, t.color("well"));
                else
                    c.fillRect({segment.right(), segment.y, 1, segment.h}, t.color("well"));
            }
        }
        if (holdDb_[ch] > kMeterFloor) {
            const float p = meterPos(holdDb_[ch]);
            if (vertical_)
                c.fillRect({lane.x, lane.bottom() - p * lane.h, lane.w, 1.5f},
                           t.color(holdDb_[ch] > 0 ? "meter-clip" : "ink"));
            else
                c.fillRect({lane.x + p * lane.w, lane.y, 1.5f, lane.h},
                           t.color(holdDb_[ch] > 0 ? "meter-clip" : "ink"));
        }
        // Clip indicator at the top (or end).
        const Color clipCol = clip_[ch] ? t.color("meter-clip") : t.color("rule");
        if (vertical_)
            c.fillRect({lane.x, b.y, lane.w, 3}, clipCol);
        else
            c.fillRect({b.x, lane.y, 3, lane.h}, clipCol);
    }
    // The scale's levels, as lines across both lanes in the panel's colour,
    // which shows on the empty well and on a bar alike: a level is read
    // where the bar crosses its line.
    if (vertical_)
        for (float db : marks_)
            if (db != 0)
                c.fillRect({b.x, std::round(b.y + 4 + (1 - meterPos(db)) * (b.h - 4)), b.w, 1},
                           t.color("panel"));
    if (!vertical_ && b.w > 95) {
        for (int db = -54; db < 0; db += 6) {
            const float p = meterPos(static_cast<float>(db));
            c.fillRect({std::round(b.x + 4 + p * (b.w - 4)), b.y, 1, b.h},
                       t.color(db % 12 ? "lane" : "rule").withAlpha(0.78f));
        }
    }
    // 0 dB mark.
    const float z = meterPos(0);
    if (vertical_)
        c.fillRect({b.x, std::round(b.y + 4 + (1 - z) * (b.h - 4)), b.w, 1}, t.color("ink-faint"));
    else
        c.fillRect({b.x + 4 + z * (b.w - 4), b.y, 1, b.h}, t.color("ink-faint"));
}

void Meter::setMarks(std::vector<float> db) {
    marks_ = std::move(db);
    invalidate();
}

bool Meter::onPointer(const PointerEvent& e) {
    if (e.type == PointerEvent::Type::Down && e.button == 1) {
        clearPeak();
        return true;
    }
    return false;
}

// ----------------------------------------------------------------- Toggle

Toggle::Toggle(std::string id, std::string text, std::string onColor,
               std::function<void(bool)> toggle)
    : Node(std::move(id), Role::Button),
      onToggle(std::move(toggle)),
      text_(std::move(text)),
      onColor_(std::move(onColor)) {
    focusable = true;
    interactive = true;
    layout.width = SizeRule::fixed(22);
    layout.height = SizeRule::fixed(20);
}

void Toggle::setText(std::string text) {
    if (text == text_) return;
    text_ = std::move(text);
    invalidate();
}

void Toggle::setOn(bool on) {
    if (on == on_) return;
    on_ = on;
    invalidate();
}

Size Toggle::measure(const Canvas& canvas, Size) {
    return {canvas.textWidth(text_, Font::UiBold, canvas.theme().type(textSize)) + 10, 20};
}

Color drawStateCell(Canvas& c, const Rect& box, Color colour, bool on, bool hot, bool pressed,
                    bool focused) {
    // Keep the antialiased edge clear of the damage scissor.
    const auto b = box.inset(1);
    const Theme& t = c.theme();
    const bool ion = t.design() == Design::Ion;
    if (t.design() == Design::Ochre) {
        const auto ink = drawKey(
            c, b, {true, hot, pressed, focused, false, on ? std::optional{colour} : std::nullopt});
        return !on && hot ? colour : ink;
    }
    const float r = t.design() == Design::Linen ? 1.f : ion ? b.h / 2 : std::min(4.f, b.h * 0.2f);
    const Color face = t.color(pressed ? "selection" : hot ? "hover" : "key");
    c.fillRound(b, r, on ? colour : face);
    if (focused || (hot && !on) || t.design() == Design::Linen)
        c.strokeRound(b, r, focused ? t.color("focus") : hot ? colour : t.color("key-edge"));
    return on ? t.on(colour) : hot ? colour : t.color("ink-quiet");
}

void drawTrackGlyph(Canvas& c, const Rect& box, TrackGlyph glyph, Color ink) {
    // Drawn on whole pixels in a 10-unit square, centred in the box.
    const float x = std::round(box.x + (box.w - 10) / 2), y = std::round(box.y + (box.h - 10) / 2);
    const float mid = y + 5;
    const float join = x + 4.5f, end = glyph == TrackGlyph::Master ? x + 8 : x + 10;
    c.line({x, y + 1}, {join, mid}, ink, 1.2f);
    c.line({x, y + 9}, {join, mid}, ink, 1.2f);
    c.line({join, mid}, {end, mid}, ink, 1.2f);
    if (glyph == TrackGlyph::Master) c.fillRect({x + 8, y + 1, 2, 8}, ink);
}

void Toggle::paint(Canvas& c) {
    if (tab) {
        drawTab(c, bounds(), icon, text_, on_, hovered() || pressed_, focused());
        return;
    }
    const Theme& t = c.theme();
    const Rect b = bounds();
    if (cell) {
        const Color ink = quiet && !on_ && !hovered() && !pressed_ && !focused()
                              ? t.color(enabled ? "ink-quiet" : "ink-faint")
                              : drawStateCell(c, b, t.color(onColor_), on_, hovered() || pressed_,
                                              pressed_, focused());
        if (icon != Icon::None)
            drawIcon(c, icon, b, ink, std::min(18.f, b.h - 1));
        else
            c.text(b, text_, Font::UiBold, t.type(b.h >= 19 ? "small" : "caption"), ink,
                   kCenter | kMiddle);
        return;
    }
    KeyState state{enabled, hovered(), pressed_, focused()};
    if (on_) state.active = t.color(onColor_);
    Color ink = drawKey(c, b, state);
    if (enabled && !on_) ink = t.color(offInk);
    if (icon != Icon::None)
        drawIcon(c, icon, b, ink, std::min(16.f, b.h - 2));
    else
        c.text(b, text_, Font::UiBold, t.type(textSize), ink, kCenter | kMiddle);
}

bool Toggle::onPointer(const PointerEvent& e) {
    if (e.button != 1 && e.type != PointerEvent::Type::Move && e.type != PointerEvent::Type::Cancel)
        return false;
    switch (e.type) {
        case PointerEvent::Type::Down:
            pressed_ = true;
            invalidate();
            return true;
        case PointerEvent::Type::Cancel:
            pressed_ = false;
            invalidate();
            return true;
        case PointerEvent::Type::Up: {
            const bool fire = pressed_ && bounds().contains(e.pos);
            pressed_ = false;
            invalidate();
            if (fire) {
                on_ = !on_;
                auto callback = onToggle;
                if (callback) callback(on_);
            }
            return true;
        }
        default:
            return false;
    }
}

bool Toggle::onKey(const KeyEvent& e) {
    if (e.key == SDLK_RETURN || e.key == SDLK_KP_ENTER) {
        on_ = !on_;
        invalidate();
        auto callback = onToggle;
        if (callback) callback(on_);
        return true;
    }
    return false;
}

// ----------------------------------------------------------------- ArmButton

ArmButton::ArmButton(std::string id, std::function<void(bool)> toggle)
    : Toggle(std::move(id), "", "armed", std::move(toggle)) {
    layout.width = SizeRule::fixed(20);
    layout.height = SizeRule::fixed(20);
    hint.name = "Arm for recording";
}

void ArmButton::paint(Canvas& c) {
    const Theme& t = c.theme();
    const Rect b = bounds();
    const Color red = t.color("armed");
    const Color ink = drawStateCell(c, b, red, on(), hovered() || pressed(), pressed(), focused());
    // The disc says what the button is, since it has no letter: off, a ring
    // that keeps a little of the red; armed, a disc on the red cell.
    const Point centre{b.x + b.w / 2, b.y + b.h / 2};
    const float r = std::clamp(std::min(b.w, b.h) * 0.23f, 3.f, 5.f);
    if (on())
        c.fillCircle(centre, r, ink);
    else
        c.strokeCircle(centre, r, red.withAlpha(hovered() || pressed() ? 1.0f : 0.7f), 1.3f);
}

// ----------------------------------------------------------------- MonitorButton

MonitorButton::MonitorButton(std::string id, std::function<void()> click)
    : Node(std::move(id), Role::Button), onClick(std::move(click)) {
    focusable = true;
    interactive = true;
    layout.width = SizeRule::fixed(20);
    layout.height = SizeRule::fixed(20);
}

Hint MonitorButton::hintAt(Point) const { return {"Monitor the input: " + valueText(), {}}; }

void MonitorButton::setMode(Mode mode) {
    if (mode == mode_) return;
    mode_ = mode;
    invalidate();
}

void drawSnowflake(Canvas& c, Point centre, float radius, Color ink) {
    // Three strokes through the centre, each arm with a small V near its tip.
    for (int k = 0; k < 6; ++k) {
        const float a = static_cast<float>(k) * 3.14159265f / 3;
        const Point dir{std::cos(a), std::sin(a)};
        const Point tip{centre.x + dir.x * radius, centre.y + dir.y * radius};
        c.line(centre, tip, ink, 1.0f);
        const Point fork{centre.x + dir.x * radius * 0.62f, centre.y + dir.y * radius * 0.62f};
        for (float side : {-1.0f, 1.0f}) {
            const float b = a + side * 0.75f;
            c.line(fork,
                   {fork.x + std::cos(b) * radius * 0.32f, fork.y + std::sin(b) * radius * 0.32f},
                   ink, 1.0f);
        }
    }
}

void MonitorButton::paint(Canvas& c) {
    const Theme& t = c.theme();
    const Rect b = bounds();
    // Monitoring on is where a new channel starts, so it is no alarm: the
    // cell is never filled. Off, a faint outline of a speaker; on, the
    // speaker solid in full ink; auto, the speaker and the outline in green.
    const Color green = t.color("meter");
    Color cellInk = drawStateCell(c, b, green, false, hovered() || pressed_, pressed_, focused());
    if (mode_ == Mode::On && !(hovered() || pressed_)) cellInk = t.color("ink");
    if (mode_ == Mode::Auto) {
        c.strokeRound(b, t.radius("s"), green.withAlpha(0.8f));
        cellInk = green;
    }
    // The speaker in a square that fits the button, left of its centre so the
    // waves have room.
    const float s = std::min(b.w, b.h) - 4;
    const float x = b.x + (b.w - s) / 2, y = b.y + (b.h - s) / 2;
    const std::vector<Point> speaker = {
        {x + s * 0.08f, y + s * 0.36f}, {x + s * 0.28f, y + s * 0.36f},
        {x + s * 0.54f, y + s * 0.12f}, {x + s * 0.54f, y + s * 0.88f},
        {x + s * 0.28f, y + s * 0.64f}, {x + s * 0.08f, y + s * 0.64f}};
    const Color ink = cellInk;
    if (mode_ == Mode::Off) {
        c.strokePath(speaker, ink, 1.2f);
        return;
    }
    c.fillPath(speaker, ink);
    const Point centre{x + s * 0.54f, y + s * 0.5f};
    c.strokeArc(centre, s * 0.2f, -0.9f, 0.9f, ink, 1.4f);
    c.strokeArc(centre, s * 0.38f, -0.9f, 0.9f, ink, 1.4f);
}

bool MonitorButton::onPointer(const PointerEvent& e) {
    if (e.button != 1 && e.type != PointerEvent::Type::Move && e.type != PointerEvent::Type::Cancel)
        return false;
    switch (e.type) {
        case PointerEvent::Type::Down:
            pressed_ = true;
            invalidate();
            return true;
        case PointerEvent::Type::Cancel:
            pressed_ = false;
            invalidate();
            return true;
        case PointerEvent::Type::Up: {
            const bool fire = pressed_ && bounds().contains(e.pos);
            pressed_ = false;
            invalidate();
            auto callback = onClick;
            if (fire && callback) callback();
            return true;
        }
        default:
            return false;
    }
}

bool MonitorButton::onKey(const KeyEvent& e) {
    if (e.key != SDLK_RETURN && e.key != SDLK_KP_ENTER) return false;
    if (auto callback = onClick) callback();
    return true;
}

}  // namespace supple::ui
