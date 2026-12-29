// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "rack/rack_space.h"

#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_keycode.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>

#include "rack/rack_space_internal.h"
#include "supple/ui/root.h"

namespace supple::gui {

using namespace rack_space_detail;

RackSpace::RackSpace(Host& host) : Node("rack.space", ui::Role::Custom), host_(host) {
    interactive = true;
    focusable = true;
    clipsChildren = true;
    layout.width = ui::SizeRule::fraction();
    layout.height = ui::SizeRule::fraction();
}

void RackSpace::setScene(RackScene scene) {
    keepDrag(scene);
    // Telemetry carries over until the next read.
    for (auto& m : scene.modules)
        if (const auto* before = scene_.module(m.id)) {
            m.telemetry = before->telemetry;
            m.played = before->played;
            m.live = before->live;
            m.levels = before->levels;
            m.measured = before->measured;
        }
    const bool otherRack = !(scene.rack == scene_.rack);
    scene_ = std::move(scene);
    std::erase_if(selection_, [&](model::Id id) { return !scene_.module(id); });
    if (otherRack) {
        selection_.clear();
        hot_.reset();
    }
    if (hot_ && !scene_.module(*hot_)) hot_.reset();
    hotCable_.reset();
    std::erase_if(faces_, [&](const auto& f) { return !scene_.module(f.first); });
    invalidate();
}

void RackSpace::rename(const views::Selection::Renamed& now) {
    const auto renamed = [&](const std::set<model::Id>& ids) {
        std::set<model::Id> out;
        for (const model::Id id : ids)
            if (const auto to = now(id)) out.insert(*to);
        return out;
    };
    drag_.reset();
    hot_.reset();
    displayHot_.reset();
    wheelModule_.reset();
    selection_ = renamed(selection_);
    revealOnLayout_ = renamed(revealOnLayout_);
    // What it draws is of the old ids, but the place it is seen at stays with the rack.
    RackScene kept;
    if (const auto rack = now(scene_.rack)) kept.rack = *rack;
    scene_ = std::move(kept);
    faces_.clear();
}

void RackSpace::arrange(const ui::Canvas& canvas, const ui::Rect& b) {
    Node::arrange(canvas, b);
    if (frameOnLayout_ && !b.empty()) {
        frameOnLayout_ = false;
        frameAll();
    }
    if (!revealOnLayout_.empty() && !b.empty()) reveal(std::exchange(revealOnLayout_, {}));
}

void RackSpace::setView(View v) {
    v.zoom = std::clamp(v.zoom, kMinZoom, kMaxZoom);
    if (!std::isfinite(v.x) || !std::isfinite(v.y)) v.x = v.y = 0;
    v.x = std::clamp(v.x, -model::kMaxRackCoordinate, model::kMaxRackCoordinate);
    v.y = std::clamp(v.y, -model::kMaxRackCoordinate, model::kMaxRackCoordinate);
    if (v == view_) return;
    view_ = v;
    invalidate();
    host_.viewChanged(view_);
    if (!inHand<MoveModules>() && !inHand<Marquee>() && !inHand<DrawCable>()) return;
    // The pointer is over another place now: for what is in hand that is a move.
    drag_->moved = true;
    moveDrag(drag_->last, drag_->mods);
}

void RackSpace::zoomAt(ui::Point p, double factor) {
    const ui::Point before = toSpace(p);
    View v = view_;
    v.zoom = std::clamp(view_.zoom * factor, kMinZoom, kMaxZoom);
    // Keep the space point under the pointer where it is.
    v.x = D(before.x) - D(p.x - bounds().x) / v.zoom;
    v.y = D(before.y) - D(p.y - bounds().y) / v.zoom;
    setView(v);
}

ui::Point RackSpace::middle() const {
    return {bounds().x + bounds().w / 2, bounds().y + bounds().h / 2};
}

ui::Point RackSpace::pointerOrMiddle() const {
    return pointer_ && bounds().contains(*pointer_) ? *pointer_ : middle();
}

std::optional<ui::Rect> RackSpace::boundsOf(const std::set<model::Id>& ids) const {
    std::optional<ui::Rect> out;
    for (const auto& m : scene_.modules)
        if (ids.contains(m.id)) out = out ? out->unite(m.rect()) : m.rect();
    return out;
}

double RackSpace::zoomToFit(const ui::Rect& r) const {
    constexpr double kPad = 48;
    return std::min((D(bounds().w) - 2 * kPad) / std::max(1.0, D(r.w)),
                    (D(bounds().h) - 2 * kPad) / std::max(1.0, D(r.h)));
}

void RackSpace::centreOn(const ui::Rect& r, double zoom) {
    zoom = std::clamp(zoom, kMinZoom, kMaxZoom);
    setView({D(r.x) + D(r.w) / 2 - D(bounds().w) / 2 / zoom,
             D(r.y) + D(r.h) / 2 - D(bounds().h) / 2 / zoom, zoom});
}

void RackSpace::frameAll() {
    const ui::Rect r = scene_.bounds();
    if (r.empty() || bounds().empty())
        setView({-40, -40, 1});
    else
        centreOn(r, std::min(zoomToFit(r), 1.0));
}

void RackSpace::frame(const std::set<model::Id>& ids) {
    if (const auto r = boundsOf(ids); r && !bounds().empty())
        centreOn(*r, std::min(zoomToFit(*r), 1.5));
}

void RackSpace::reveal(const std::set<model::Id>& ids) {
    const auto r = boundsOf(ids);
    if (!r || bounds().empty()) return;
    const ui::Rect seen = visibleSpace();
    if (seen.contains({r->x, r->y}) && seen.contains({r->right(), r->bottom()})) return;
    centreOn(*r, std::min(zoomToFit(*r), view_.zoom));
}

ui::Point RackSpace::pastePoint() const {
    if (pointer_ && bounds().contains(*pointer_)) return toSpace(*pointer_);
    const ui::Rect v = visibleSpace();
    return {v.x + v.w / 2 - 60, v.y + v.h / 2 - 60};
}

ui::Point RackSpace::toSpace(ui::Point w) const {
    return {static_cast<float>(view_.x + D(w.x - bounds().x) / view_.zoom),
            static_cast<float>(view_.y + D(w.y - bounds().y) / view_.zoom)};
}

ui::Point RackSpace::toWindow(ui::Point s) const {
    return {static_cast<float>(D(bounds().x) + (D(s.x) - view_.x) * view_.zoom),
            static_cast<float>(D(bounds().y) + (D(s.y) - view_.y) * view_.zoom)};
}

ui::Rect RackSpace::visibleSpace() const {
    const ui::Point a = toSpace({bounds().x, bounds().y});
    return {a.x, a.y, static_cast<float>(D(bounds().w) / view_.zoom),
            static_cast<float>(D(bounds().h) / view_.zoom)};
}

void RackSpace::select(std::set<model::Id> ids) {
    std::erase_if(ids, [&](model::Id id) { return !scene_.module(id); });
    if (ids == selection_) return;
    selection_ = std::move(ids);
    invalidate();
    host_.selectionChanged();
}

void RackSpace::setEmptyText(std::string text) {
    if (text == emptyText_) return;
    emptyText_ = std::move(text);
    invalidate();
}

void RackSpace::setStartHint(bool on) {
    if (on == startHint_) return;
    startHint_ = on;
    if (!on) {
        startLinks_[0] = startLinks_[1] = {};
        startHot_.reset();
    }
    invalidate();
}

std::optional<int> RackSpace::startLinkAt(ui::Point window) const {
    if (!startHint_) return std::nullopt;
    for (int i = 0; i < 2; ++i)
        if (startLinks_[i].w > 0 && startLinks_[i].inset(-3).contains(window)) return i;
    return std::nullopt;
}

std::optional<ui::Point> RackSpace::startLinkAt(bool patch) const {
    const ui::Rect& r = startLinks_[patch ? 1 : 0];
    if (!startHint_ || r.w <= 0) return std::nullopt;
    return ui::Point{r.x + r.w / 2, r.y + r.h / 2};
}

void RackSpace::dragTypeOver(const std::string& name, std::optional<ui::Point> window) {
    dropName_ = name;
    dropAt_ = window;
    invalidate();
}

// --- geometry ------------------------------------------------------------------------

model::CableEnd RackSpace::endOf(const RackScene::Module& m, const PanelItem& item) const {
    model::CableEnd end;
    end.object = m.id;
    if (!m.type) return end;
    if (item.kind == Kind::Input)
        end.key = m.type->input(item.index).key;
    else if (item.kind == Kind::Output)
        end.key = m.type->output(item.index).key;
    else if (item.index >= 0 && static_cast<std::size_t>(item.index) < m.type->params().size())
        end.key = m.type->params()[static_cast<std::size_t>(item.index)].key;
    return end;
}

std::vector<model::Id> RackSpace::cableSources(const ui::Rect& seen) const {
    std::vector<model::Id> out;
    for (const auto& k : scene_.cables) {
        const auto* src = scene_.module(k.from.object);
        if (!src || std::find(out.begin(), out.end(), src->id) != out.end()) continue;
        const auto a = scene_.endPoint(k.from, true), b = scene_.endPoint(k.to, false);
        if (!a || !b) continue;
        // The curve lies inside its points' hull.
        const Curve c = curveOf(*a, *b);
        const float x0 = std::min({c.p0.x, c.c0.x, c.c1.x, c.p1.x});
        const float y0 = std::min({c.p0.y, c.c0.y, c.c1.y, c.p1.y});
        const float x1 = std::max({c.p0.x, c.c0.x, c.c1.x, c.p1.x});
        const float y1 = std::max({c.p0.y, c.c0.y, c.c1.y, c.p1.y});
        if (!seen.intersect({x0 - 4, y0 - 4, x1 - x0 + 8, y1 - y0 + 8}).empty())
            out.push_back(src->id);
    }
    return out;
}

RackSpace::Hit RackSpace::hitAt(ui::Point p) const {
    // Topmost first: the reverse of the paint order (selected modules last).
    std::vector<std::size_t> order;
    for (std::size_t i = 0; i < scene_.modules.size(); ++i)
        if (!selection_.contains(scene_.modules[i].id)) order.push_back(i);
    for (std::size_t i = 0; i < scene_.modules.size(); ++i)
        if (selection_.contains(scene_.modules[i].id)) order.push_back(i);
    for (auto it = order.rbegin(); it != order.rend(); ++it) {
        const RackScene::Module& m = scene_.modules[*it];
        const ui::Rect r = m.rect();
        if (m.apart && RackScene::apartTag(m).contains(p)) return {Hit::Kind::Apart, *it, 0, {}};
        if (!ui::Rect{r.x - 8, r.y - 8, r.w + 16, r.h + 16}.contains(p)) continue;
        // A plug-in parameter's socket sets its last cable's amount.
        if (m.fx)
            for (std::size_t i = 0; i < m.mods.size(); ++i)
                if (dist(p, RackScene::modSocket(m, i)) <= kSocketR + 2.5f) {
                    const auto cables = scene_.cablesAt({*m.fx, m.mods[i]}, false);
                    if (!cables.empty()) return {Hit::Kind::Socket, *it, i, cables.back()->id};
                }
        // A display hears the pointer where no control is, when the module
        // has pointer(); otherwise it is the module's body.
        const bool hears = m.type && m.type->code() && m.type->code()->pointer();
        std::optional<std::size_t> display;
        for (std::size_t k = 0; k < m.face.items.size(); ++k) {
            const PanelItem& item = m.face.items[k];
            const ui::Point c = centreOf(m, item);
            if (item.kind == Kind::Display) {
                if (hears && !display && rectOf(m, item).contains(p)) display = k;
            } else if (item.kind == Kind::Knob) {
                const float rad = static_cast<float>(item.w) / 2;
                const float d = dist(p, c);
                if (d <= rad + 1) return {Hit::Kind::Control, *it, k, {}};
                // The ring of a modulated knob sets the last cable's amount.
                if (d <= rad + 7) {
                    const auto cables = scene_.cablesAt(endOf(m, item), false);
                    if (!cables.empty()) return {Hit::Kind::Ring, *it, k, cables.back()->id};
                }
            } else if (isJack(item.kind)) {
                if (dist(p, c) <= kJackR + 2) return {Hit::Kind::Jack, *it, k, {}};
            } else if (rectOf(m, item).contains(p)) {
                return {Hit::Kind::Control, *it, k, {}};
            }
        }
        if (display) return {Hit::Kind::Display, *it, *display, {}};
        if (r.contains(p)) return {Hit::Kind::Body, *it, 0, {}};
    }
    return {};
}

std::optional<std::size_t> RackSpace::cableNear(ui::Point p) const {
    const float reach = static_cast<float>(5 / view_.zoom);
    std::optional<std::size_t> best;
    float bestD = reach;
    for (std::size_t i = 0; i < scene_.cables.size(); ++i) {
        const auto& c = scene_.cables[i];
        const auto a = scene_.endPoint(c.from, true), b = scene_.endPoint(c.to, false);
        if (!a || !b) continue;
        const Curve k = curveOf(*a, *b);
        ui::Point prev = k.p0;
        for (int s = 1; s <= 24; ++s) {
            const ui::Point q = at(k, static_cast<float>(s) / 24);
            // Distance to the segment prev..q.
            const float dx = q.x - prev.x, dy = q.y - prev.y;
            const float len2 = dx * dx + dy * dy;
            float t = len2 > 0 ? ((p.x - prev.x) * dx + (p.y - prev.y) * dy) / len2 : 0;
            t = std::clamp(t, 0.0f, 1.0f);
            const float d = dist(p, {prev.x + t * dx, prev.y + t * dy});
            if (d < bestD) {
                bestD = d;
                best = i;
            }
            prev = q;
        }
    }
    return best;
}

std::optional<ui::Point> RackSpace::jackAt(model::Id module, const std::string& key,
                                           bool output) const {
    const auto* m = scene_.module(module);
    if (!m || !m->type) return std::nullopt;
    const int port = output ? m->type->output(key) : m->type->input(key);
    for (const auto& item : m->face.items)
        if (item.index == port && item.kind == (output ? Kind::Output : Kind::Input))
            return toWindow(centreOf(*m, item));
    return std::nullopt;
}

std::optional<ui::Point> RackSpace::controlAt(model::Id module, const std::string& key) const {
    const auto* m = scene_.module(module);
    if (!m || !m->type) return std::nullopt;
    const int param = m->type->param(key);
    for (const auto& item : m->face.items)
        if (item.index == param && isParam(item.kind)) return toWindow(centreOf(*m, item));
    return std::nullopt;
}

std::optional<ui::Point> RackSpace::bodyAt(model::Id module) const {
    const auto* m = scene_.module(module);
    if (!m) return std::nullopt;
    // The title strip (a plugin module's name plate): never a control.
    return toWindow({static_cast<float>(m->x + m->w / 2), static_cast<float>(m->y + 6)});
}

std::optional<ui::Point> RackSpace::apartAt(model::Id module) const {
    const auto* m = scene_.module(module);
    if (!m || !m->apart) return std::nullopt;
    const ui::Rect tag = RackScene::apartTag(*m);
    return toWindow({tag.x + tag.w / 2, tag.y + tag.h / 2});
}

std::optional<ui::Point> RackSpace::socketAt(model::Id module, const std::string& key) const {
    const auto* m = scene_.module(module);
    if (!m) return std::nullopt;
    const auto it = std::find(m->mods.begin(), m->mods.end(), key);
    if (it == m->mods.end()) return std::nullopt;
    return toWindow(RackScene::modSocket(*m, static_cast<std::size_t>(it - m->mods.begin())));
}

std::optional<ui::Point> RackSpace::cableAt(model::Id cable) const {
    for (std::size_t i = 0; i < scene_.cables.size(); ++i) {
        const auto& k = scene_.cables[i];
        if (k.id != cable) continue;
        const auto a = scene_.endPoint(k.from, true), b = scene_.endPoint(k.to, false);
        if (!a || !b) return std::nullopt;
        // From the middle outwards: the first point clear of every module.
        for (int s = 0; s <= 40; ++s) {
            const float t = 0.5f + (s % 2 ? 1.0f : -1.0f) * static_cast<float>((s + 1) / 2) / 90;
            const ui::Point q = at(curveOf(*a, *b), t);
            if (hitAt(q).kind == Hit::Kind::None && cableNear(q) == i &&
                bounds().contains(toWindow(q)))
                return toWindow(q);
        }
        return std::nullopt;
    }
    return std::nullopt;
}

std::optional<RackSpace::HoverNote> RackSpace::hoverNote() const {
    std::optional<model::Id> id;
    if (const auto* amount = inHand<SetAmount>(); amount && amount->fraction)
        id = amount->cable;
    else if (!drag_ && pointer_) {
        if (const Hit h = hitAt(toSpace(*pointer_)); h.kind == Hit::Kind::Socket)
            id = h.cable;
        else if (hotCable_ && *hotCable_ < scene_.cables.size() &&
                 scene_.cables[*hotCable_].to.object.kind == model::Kind::Fx)
            id = scene_.cables[*hotCable_].id;
    }
    if (const auto* k = id ? scene_.cable(*id) : nullptr)
        if (const auto end = scene_.endPoint(k->to, false)) {
            const RackScene::Module* m = scene_.moduleOfFx(k->to.object);
            char amount[32];
            std::snprintf(amount, sizeof amount, "%+.0f %%", k->amount * 100);
            return HoverNote{(m ? m->modName(k->to.key) : k->to.key) + " \u00b7 " + amount, *end};
        }
    if (drag_ || !pointer_ || !words()) return std::nullopt;
    const Hit h = hitAt(toSpace(*pointer_));
    if (h.kind == Hit::Kind::None || h.module >= scene_.modules.size()) return std::nullopt;
    const RackScene::Module& m = scene_.modules[h.module];
    const double sr = scene_.sampleRate;
    if (h.kind == Hit::Kind::Jack && m.type && h.item < m.face.items.size()) {
        const PanelItem& item = m.face.items[h.item];
        const ui::Point at = centreOf(m, item);
        if (item.kind == Kind::Output) {
            const auto& port = m.type->output(item.index);
            if (m.align && item.index >= 0 && item.index < rack::host::kAlignLanes) {
                const auto u = static_cast<std::size_t>(item.index);
                if (!scene_.latencyKnown)
                    return HoverNote{port.name + " \u00b7 latency unknown", at};
                if (!m.alignInfo.connected[u]) return std::nullopt;
                if (!m.alignInfo.forwardConnected[u])
                    return HoverNote{port.name + " \u00b7 feedback loop (0 smp added)", at};
                const std::int64_t applied = m.alignInfo.applied[u];
                const std::int64_t arrival = m.alignInfo.inputArrival[u] + applied;
                if (arrival > 0 || applied > 0) {
                    const std::string detail =
                        applied > 0 ? "+" + std::to_string(applied) + " smp \u00b7 aligned " +
                                          formatLatency(arrival, sr, true)
                                    : "slowest \u00b7 " + formatLatency(arrival, sr, true);
                    return HoverNote{port.name + " \u00b7 " + detail, at};
                }
                return std::nullopt;
            }
            const auto idx = static_cast<std::size_t>(item.index);
            const std::int64_t outLat = idx < m.outputLatencies.size() ? m.outputLatencies[idx] : 0;
            if (outLat > 0) {
                if (m.inputArrival > 0)
                    return HoverNote{port.name + " \u00b7 +" + std::to_string(outLat) +
                                         " smp \u00b7 total " +
                                         formatLatency(m.inputArrival + outLat, sr, true),
                                     at};
                return HoverNote{port.name + " \u00b7 " + formatLatency(outLat, sr, true), at};
            }
            if (m.ownLatency > 0) return HoverNote{port.name + " \u00b7 0 smp", at};
            return std::nullopt;
        }
        if (item.kind == Kind::Input) {
            const auto& port = m.type->input(item.index);
            if (m.modOut && item.index >= 0 && item.index < rack::host::kModOutInputs) {
                const auto u = static_cast<std::size_t>(item.index);
                if (scene_.latencyKnown && m.modOutConnected[u] && m.modOutInputs[u] > 0)
                    return HoverNote{
                        port.name + " \u00b7 arrival " + formatLatency(m.modOutInputs[u], sr, true),
                        at};
            } else if ((m.out || m.noteOut) && scene_.latencyKnown && m.outputArrival > 0) {
                return HoverNote{
                    port.name + " \u00b7 arrival " + formatLatency(m.outputArrival, sr, true), at};
            }
        }
        return std::nullopt;
    }
    if (h.kind == Hit::Kind::Control && m.align && h.item < m.face.items.size()) {
        const PanelItem& item = m.face.items[h.item];
        if (item.kind == Kind::Readout && item.index >= 0 && item.index < rack::host::kAlignLanes) {
            const auto u = static_cast<std::size_t>(item.index);
            const ui::Rect r = rectOf(m, item);
            const ui::Point at{r.x + r.w / 2, r.y};
            const std::string lane = "Lane " + std::to_string(item.index + 1);
            if (!scene_.latencyKnown) return HoverNote{lane + " \u00b7 latency unknown", at};
            if (!m.alignInfo.connected[u]) return HoverNote{lane + " \u00b7 unconnected", at};
            if (!m.alignInfo.forwardConnected[u])
                return HoverNote{lane + " \u00b7 feedback loop (0 smp added)", at};
            if (m.bypass) return HoverNote{lane + " \u00b7 bypassed (0 smp)", at};
            const std::int64_t inArr = m.alignInfo.inputArrival[u];
            const std::int64_t applied = m.alignInfo.applied[u];
            const std::int64_t total = inArr + applied;
            return HoverNote{lane + " \u00b7 in " + std::to_string(inArr) + " + " +
                                 std::to_string(applied) + " = " + formatLatency(total, sr, true),
                             at};
        }
        return std::nullopt;
    }
    if (h.kind == Hit::Kind::Apart) {
        const ui::Rect tag = RackScene::apartTag(m);
        return HoverNote{"Signals of one source arrive " + formatLatency(m.apart, sr, true) +
                             " apart \u00b7 click to align",
                         {tag.x + tag.w / 2, tag.y}};
    }
    if (h.kind == Hit::Kind::Body) {
        const ui::Point top{static_cast<float>(m.x + m.w / 2), static_cast<float>(m.y)};
        if (m.plugin && m.pdcIgnored && m.rawLatency > 0)
            return HoverNote{
                "PDC ignored \u00b7 " + formatLatency(m.rawLatency, sr, true) + " uncompensated",
                top};
        if (m.bypass && m.rawLatency > 0)
            return HoverNote{
                "Bypassed \u00b7 0 smp (normally " + formatLatency(m.rawLatency, sr, true) + ")",
                top};
        if (m.ownLatency > 0) {
            if (m.inputArrival > 0)
                return HoverNote{"Latency " + formatLatency(m.ownLatency, sr, true) +
                                     " \u00b7 in " + std::to_string(m.inputArrival) + " smp",
                                 top};
            return HoverNote{"Latency " + formatLatency(m.ownLatency, sr, true), top};
        }
        if (m.align && scene_.latencyKnown && m.alignInfo.target > 0 && !m.bypass)
            return HoverNote{"Align \u00b7 target " + formatLatency(m.alignInfo.target, sr, true),
                             top};
        if ((m.out || m.noteOut || m.modOut) && scene_.latencyKnown && m.outputArrival > 0)
            return HoverNote{"Arrival " + formatLatency(m.outputArrival, sr, true), top};
    }
    return std::nullopt;
}

std::string RackSpace::hoverText() const {
    const auto h = hoverNote();
    return h ? h->text : std::string{};
}

std::string RackSpace::valueText() const {
    std::string out = std::to_string(scene_.modules.size()) + " modules, " +
                      std::to_string(scene_.cables.size()) + " cables, " +
                      std::to_string(static_cast<int>(std::lround(view_.zoom * 100))) + " %";
    if (!selection_.empty()) out += ", " + std::to_string(selection_.size()) + " selected";
    return out;
}

// --- input ---------------------------------------------------------------------------

ModuleFace* RackSpace::faceOf(const RackScene::Module& m) const {
    if (!m.type) return nullptr;
    auto& face = faces_[m.id];
    if (!face || face->type() != m.type.get()) face = ModuleFace::make(m.type);
    return face.get();
}

std::string RackSpace::nextStep(const char* what, model::Id id) {
    return std::string("rack.") + what + ":" + id.str() + ":" + std::to_string(++steps_);
}

void RackSpace::tellDisplay(model::Id id, const DisplayEvent& event) {
    RackScene::Module* m = scene_.module(id);
    ModuleFace* face = m ? faceOf(*m) : nullptr;
    if (!face || !face->hearsPointer()) return;
    face->update(*m);  // the knobs as they are now
    const ui::Point sp = toSpace(event.at);
    ModuleFace::Pointer p;
    p.action = event.action;
    p.x = D(sp.x) - m->x;
    p.y = D(sp.y) - m->y;
    p.dx = D(event.moved.x) / view_.zoom;
    p.dy = D(event.moved.y) / view_.zoom;
    p.wheel = event.wheel;
    p.doubleClick = event.doubleClick;
    p.shift = event.mods & ui::kShift;
    p.ctrl = event.mods & ui::kCtrl;
    p.alt = event.mods & ui::kAlt;
    const std::vector<ModuleFace::Edit> edits = face->pointer(p);
    for (const auto& e : edits)
        if (e.param >= 0 && static_cast<std::size_t>(e.param) < m->values.size())
            m->values[static_cast<std::size_t>(e.param)] = e.value;
    invalidate();  // the display redraws after every call
    if (!edits.empty()) host_.setParams(id, edits, event.step);
}

void RackSpace::leaveDisplay() {
    if (const auto left = std::exchange(displayHot_, std::nullopt))
        tellDisplay(*left, {.action = script::PointerAction::Leave, .at = displayLast_});
}

bool RackSpace::edgeDrag() const {
    if (inHand<DrawCable>()) return true;
    return (inHand<MoveModules>() || inHand<Marquee>()) && drag_->moved;
}

void RackSpace::noteDragEdge() {
    if (!edgeDrag()) {
        edgeVx_ = edgeVy_ = 0;
        return;
    }
    const ui::Rect b = bounds();
    edgeVx_ = ui::edgeScrollSpeed(drag_->last.x, b.x, b.right());
    edgeVy_ = ui::edgeScrollSpeed(drag_->last.y, b.y, b.bottom());
    if (autoScrolling() && root()) root()->requestAnimationFrame();  // the window's tick steps it
}

bool RackSpace::autoScrolling() const { return (edgeVx_ != 0 || edgeVy_ != 0) && edgeDrag(); }

bool RackSpace::autoScroll(double seconds) {
    if (!autoScrolling()) {
        edgeVx_ = edgeVy_ = 0;
        return false;
    }
    const View before = view_;
    setView({view_.x + D(edgeVx_) * seconds / view_.zoom,
             view_.y + D(edgeVy_) * seconds / view_.zoom, view_.zoom});
    return view_ != before;  // else at the space's limit
}

ui::Cursor RackSpace::cursorAt(ui::Point) const {
    const bool moving = (inHand<MoveModules>() || inHand<Pan>()) && drag_->moved;
    return moving ? ui::Cursor::Move : ui::Cursor::Arrow;
}

bool RackSpace::onPointer(const ui::PointerEvent& e) {
    using T = ui::PointerEvent::Type;
    switch (e.type) {
        case T::Leave:
            startHot_.reset();
            leaveDisplay();
            pointer_.reset();
            hot_.reset();
            hotCable_.reset();
            invalidate();
            return true;
        case T::Wheel:
            wheel(e);
            return true;
        case T::Move:
        case T::Enter:
            pointer_ = e.pos;
            startHot_ = startLinkAt(e.pos);
            if (drag_)
                moveDrag(e.pos, e.mods);
            else
                hoverAt(e);
            invalidate();
            return true;
        case T::Down:
            press(e);
            invalidate();
            return true;
        case T::Up:
        case T::Cancel:
            if (drag_) drag_->last = e.pos;
            endDrag(e.type == T::Up);
            if (spaceHeld_ && !SDL_GetKeyboardState(nullptr)[SDL_SCANCODE_SPACE] &&
                SDL_GetKeyboardFocus())
                spaceHeld_ = false;
            return true;
    }
    return false;
}

void RackSpace::wheel(const ui::PointerEvent& e) {
    // Over a display that hears the pointer, the wheel is the module's (one
    // undo step a burst); Ctrl+wheel zooms the space even there.
    if (e.wheelY != 0 && !(e.mods & ui::kCtrl) && !drag_)
        if (const Hit h = hitAt(toSpace(e.pos)); h.kind == Hit::Kind::Display) {
            const model::Id id = scene_.modules[h.module].id;
            const auto now = std::chrono::steady_clock::now();
            if (wheelModule_ != id || now - wheelAt_ > std::chrono::milliseconds(400)) {
                wheelModule_ = id;
                wheelStep_ = nextStep("display", id);
            }
            wheelAt_ = now;
            tellDisplay(id, {.action = script::PointerAction::Wheel,
                             .at = e.pos,
                             .wheel = D(e.wheelY),
                             .mods = e.mods,
                             .step = wheelStep_});
            return;
        }
    // The wheel scrolls up and down (a sideways wheel across), Shift+wheel
    // across; Ctrl+wheel zooms at the pointer.
    if ((e.mods & ui::kCtrl) && !(e.mods & ui::kShift)) zoomAt(e.pos, std::pow(1.15, D(e.wheelY)));
    View v = view_;
    const double step = 40 / v.zoom;
    if (e.mods & ui::kShift) {
        v.x -= D(e.wheelY + e.wheelX) * step;
    } else {
        v.x += D(e.wheelX) * step;
        if (!(e.mods & ui::kCtrl)) v.y -= D(e.wheelY) * step;
    }
    setView(v);
}

void RackSpace::hoverAt(const ui::PointerEvent& e) {
    const Hit h = hitAt(toSpace(e.pos));
    const bool onModule = h.kind != Hit::Kind::None;
    hot_ = onModule ? std::optional(scene_.modules[h.module].id) : std::nullopt;
    hotCable_ = onModule ? std::nullopt : cableNear(toSpace(e.pos));
    // A display that hears the pointer hears it move over it, and leave.
    const auto over = h.kind == Hit::Kind::Display ? hot_ : std::nullopt;
    if (displayHot_ != over) leaveDisplay();
    if (!over) return;
    const ui::Point from = displayHot_ ? displayLast_ : e.pos;
    displayHot_ = over;
    displayLast_ = e.pos;
    tellDisplay(*over, {.action = script::PointerAction::Move,
                        .at = e.pos,
                        .moved = {e.pos.x - from.x, e.pos.y - from.y},
                        .mods = e.mods});
}

// --- a press and what it has in hand -------------------------------------------------

bool RackSpace::turning(const RackScene::Module& m, std::size_t item) const {
    const auto* turn = inHand<TurnControl>();
    return turn && turn->module == m.id && turn->item == item;
}

void RackSpace::hold(const ui::PointerEvent& e, decltype(Drag::what) what) {
    drag_ = Drag{e.pos, e.pos, toSpace(e.pos), e.mods, std::move(what)};
}

void RackSpace::press(const ui::PointerEvent& e) {
    if (e.button == 1 && !spaceHeld_)
        if (const auto link = startLinkAt(e.pos); link) return host_.start(*link == 1);
    if (root()) root()->focus(this);
    pointer_ = e.pos;
    endDrag(false);  // one whose release was lost: what was in hand goes back
    if (e.button == 2 || (e.button == 1 && spaceHeld_)) {
        spaceUsed_ = spaceHeld_;
        return hold(e, Pan{});
    }
    const Hit h = hitAt(toSpace(e.pos));
    if (e.button == 3)
        openMenuAt(h, e.pos);
    else if (e.button == 1)
        pressOn(h, e);
}

void RackSpace::openMenuAt(const Hit& h, ui::Point at) {
    const auto cable = h.kind == Hit::Kind::None ? cableNear(toSpace(at)) : std::nullopt;
    if (h.kind == Hit::Kind::Control) {
        const auto& m = scene_.modules[h.module];
        host_.paramMenu(m.id, m.face.items[h.item].index, at);
    } else if (h.kind == Hit::Kind::Socket && h.cable) {
        host_.cableMenu(*h.cable, at);
    } else if (h.kind == Hit::Kind::Apart) {
        host_.apartMenu(scene_.modules[h.module].id, at);
    } else if (cable) {
        host_.cableMenu(scene_.cables[*cable].id, at);
    } else if (h.kind != Hit::Kind::None) {
        const model::Id id = scene_.modules[h.module].id;
        if (!selection_.contains(id)) select({id});
        host_.moduleMenu(id, at);
    } else {
        host_.spaceMenu(at, toSpace(at));
    }
}

void RackSpace::pressOn(const Hit& h, const ui::PointerEvent& e) {
    const bool adds = e.mods & (ui::kCtrl | ui::kShift);
    if (h.kind == Hit::Kind::None) {
        if (e.clicks >= 2 && !adds) return host_.quickAdd(e.pos, toSpace(e.pos), {}, std::nullopt);
        if (!adds) select({});
        return hold(e, Marquee{selection_});
    }
    const RackScene::Module& m = scene_.modules[h.module];
    switch (h.kind) {
        case Hit::Kind::None:
            break;
        case Hit::Kind::Body: {
            auto next = selection_;
            if (adds && next.erase(m.id)) return select(std::move(next));  // toggled off: no drag
            if (!adds && !next.contains(m.id)) next.clear();
            next.insert(m.id);
            select(std::move(next));
            MoveModules move{m.id, {}};
            for (const auto& each : scene_.modules)
                if (selection_.contains(each.id))
                    move.origins[each.id] = {each.rect().x, each.rect().y};
            hold(e, std::move(move));
            break;
        }
        case Hit::Kind::Control:
            pressControl(h, e);
            break;
        case Hit::Kind::Apart:
            host_.apartMenu(m.id, e.pos);
            break;
        case Hit::Kind::Display:
            hold(e, PlayDisplay{m.id, nextStep("display", m.id)});
            displayHot_ = m.id;
            displayLast_ = e.pos;
            tellDisplay(m.id, {.action = script::PointerAction::Press,
                               .at = e.pos,
                               .doubleClick = e.clicks >= 2,
                               .mods = e.mods,
                               .step = inHand<PlayDisplay>()->step});
            break;
        case Hit::Kind::Socket:
        case Hit::Kind::Ring: {
            const auto* k = h.cable ? scene_.cable(*h.cable) : nullptr;
            if (!k) break;
            hold(e, SetAmount{{k->amount, k->amount, nextStep("amount", k->id)},
                              k->id,
                              h.kind == Hit::Kind::Socket});
            break;
        }
        case Hit::Kind::Jack: {
            const PanelItem& item = m.face.items[h.item];
            const model::CableEnd end = endOf(m, item);
            const auto cables = scene_.cablesAt(end, false);
            if (item.kind == Kind::Output)
                hold(e, DrawCable{end, true, {}});
            else if (cables.empty())  // drawn backwards, to an output
                hold(e, DrawCable{end, false, {}});
            else  // the input's last cable, picked up by its plug: it moves, or goes
                hold(e, DrawCable{cables.back()->from, true, cables.back()->id});
            break;
        }
    }
}

void RackSpace::pressControl(const Hit& h, const ui::PointerEvent& e) {
    auto& m = scene_.modules[h.module];
    const PanelItem& item = m.face.items[h.item];
    const auto* p = m.param(item.index);
    if (!p) return;
    const double v = m.shown(item.index);
    auto set = [&](double value) {
        if (static_cast<std::size_t>(item.index) < m.values.size())
            m.values[static_cast<std::size_t>(item.index)] = value;
        host_.setParams(m.id, {{item.index, value}}, {});
    };
    if (item.kind == Kind::Readout) return;
    if (item.kind == Kind::Toggle) return set(v >= 0.5 ? 0.0 : 1.0);
    if (e.clicks >= 2) return set(p->def);
    if (item.kind == Kind::Choice) return set(v + 1 > p->max ? p->min : v + 1);  // round
    const double position = rack::knobPosition(*p, v);
    if (static_cast<std::size_t>(item.index) < m.values.size())
        m.values[static_cast<std::size_t>(item.index)] = v;  // turned from where it is seen
    hold(e, TurnControl{{position, position, nextStep("param", m.id)}, m.id, h.item});
}

void RackSpace::moveDrag(ui::Point to, unsigned mods) {
    Drag& d = *drag_;
    const ui::Point from = std::exchange(d.last, to), sp = toSpace(to);
    if (std::hypot(to.x - d.start.x, to.y - d.start.y) >= 3) d.moved = true;
    if (inHand<Pan>()) {
        setView({D(d.at.x) - D(to.x - bounds().x) / view_.zoom,
                 D(d.at.y) - D(to.y - bounds().y) / view_.zoom, view_.zoom});
    } else if (const auto* marquee = inHand<Marquee>(); marquee && d.moved) {
        const ui::Rect r{std::min(d.at.x, sp.x), std::min(d.at.y, sp.y), std::fabs(sp.x - d.at.x),
                         std::fabs(sp.y - d.at.y)};
        std::set<model::Id> next = marquee->before;
        for (const auto& m : scene_.modules)
            if (!r.intersect(m.rect()).empty()) next.insert(m.id);
        select(std::move(next));
    } else if (const auto* move = inHand<MoveModules>(); move && d.moved) {
        for (const auto& [id, origin] : move->origins) {
            auto* m = scene_.module(id);
            m->x = std::round(D(origin.x) + D(sp.x - d.at.x));
            m->y = std::round(D(origin.y) + D(sp.y - d.at.y));
        }
    } else if (auto* turn = inHand<TurnControl>()) {
        turnControl(*turn, from, mods);
    } else if (auto* amount = inHand<SetAmount>()) {
        turnAmount(*amount, from, mods);
    } else if (const auto* display = inHand<PlayDisplay>()) {
        displayLast_ = to;
        tellDisplay(display->module, {.action = script::PointerAction::Drag,
                                      .at = to,
                                      .moved = {to.x - from.x, to.y - from.y},
                                      .mods = mods,
                                      .step = display->step});
    }
    noteDragEdge();
}

// Shift taken or let go part way: the turn carries on from where the pointer
// was then, ten times finer or coarser.
void RackSpace::rebase(Turn& turn, ui::Point from, unsigned mods) {
    if (!((mods ^ drag_->mods) & ui::kShift)) return;
    turn.held = turn.now;
    drag_->start = from;
    drag_->mods = mods;
}

void RackSpace::turnControl(TurnControl& turn, ui::Point from, unsigned mods) {
    auto* m = scene_.module(turn.module);
    if (!m || turn.item >= m->face.items.size()) return;
    const PanelItem& item = m->face.items[turn.item];
    const auto* p = m->param(item.index);
    if (!p) return;
    rebase(turn, from, mods);
    // Vertical travel, whatever the zoom: 160 points end to end.
    const bool across = item.kind == Kind::Slider && item.w >= item.h;
    const float travel = across ? drag_->last.x - drag_->start.x : drag_->start.y - drag_->last.y;
    turn.now = std::clamp(turn.held + D(travel) / (mods & ui::kShift ? 1600.0 : 160.0), 0.0, 1.0);
    const double value = rack::knobValue(*p, turn.now);
    const auto i = static_cast<std::size_t>(item.index);
    if (i >= m->values.size() || m->values[i] == value) return;
    m->values[i] = value;
    host_.setParams(m->id, {{item.index, value}}, turn.step);
}

void RackSpace::turnAmount(SetAmount& turn, ui::Point from, unsigned mods) {
    rebase(turn, from, mods);
    // A knob's in its unit, 40 points a unit; a plug-in parameter's a fraction
    // of its range, 160 points end to end.
    const double scale = (turn.fraction ? 160.0 : 40.0) * (mods & ui::kShift ? 10 : 1);
    turn.now = turn.held + D(drag_->start.y - drag_->last.y) / scale;
    if (turn.fraction) turn.now = std::clamp(turn.now, -1.0, 1.0);
    if (auto* k = scene_.cable(turn.cable)) k->amount = turn.now;
    host_.setAmount(turn.cable, turn.now, turn.step);
}

// A drag of what is still there carries on into a new scene: modules in hand
// stay where the pointer has them, a knob keeps the value it set. One whose
// module or cable went ends.
void RackSpace::keepDrag(RackScene& next) {
    if (auto* move = inHand<MoveModules>()) {
        std::erase_if(move->origins, [&](const auto& each) { return !next.module(each.first); });
        if (!next.module(move->pressed)) return drag_.reset();
        if (!drag_->moved) return;
        for (const auto& [id, origin] : move->origins) {
            next.module(id)->x = scene_.module(id)->x;
            next.module(id)->y = scene_.module(id)->y;
        }
    } else if (const auto* turn = inHand<TurnControl>()) {
        const auto* before = scene_.module(turn->module);
        auto* now = next.module(turn->module);
        if (!now) return drag_.reset();
        if (before && now->values.size() == before->values.size()) now->values = before->values;
    } else if (const auto* cable = inHand<DrawCable>()) {
        if (!next.module(cable->from.object) || (cable->replace && !next.cable(*cable->replace)))
            drag_.reset();
    } else if (const auto* amount = inHand<SetAmount>()) {
        if (!next.cable(amount->cable)) drag_.reset();
    } else if (const auto* display = inHand<PlayDisplay>()) {
        if (!next.module(display->module)) drag_.reset();
    }
}

void RackSpace::endDrag(bool commit) {
    if (!drag_) return;
    const Drag d = *std::exchange(drag_, std::nullopt);
    invalidate();
    if (const auto* move = std::get_if<MoveModules>(&d.what)) {
        if (!d.moved) {
            if (commit) clickModule(move->pressed, d.mods);
            return;
        }
        std::vector<Move> moves;
        for (const auto& [id, origin] : move->origins) {
            auto* m = scene_.module(id);
            if (!commit) {
                m->x = D(origin.x);
                m->y = D(origin.y);
            } else if (m->x != D(origin.x) || m->y != D(origin.y)) {
                moves.push_back({id, m->x, m->y});
            }
        }
        if (!moves.empty()) host_.moveModules(moves);
    } else if (const auto* display = std::get_if<PlayDisplay>(&d.what)) {
        tellDisplay(display->module, {.action = script::PointerAction::Release,
                                      .at = d.last,
                                      .mods = d.mods,
                                      .step = display->step});
    } else if (const auto* cable = std::get_if<DrawCable>(&d.what)) {
        if (commit && d.moved) dropCable(*cable, d.last);
    }
}

// A click on a plugin module opens its editor.
void RackSpace::clickModule(model::Id module, unsigned mods) {
    const auto* m = scene_.module(module);
    if (m && m->plugin && !(mods & (ui::kCtrl | ui::kShift))) host_.openModule(module);
}

void RackSpace::dropCable(const DrawCable& cable, ui::Point at) {
    const Hit h = hitAt(toSpace(at));
    const auto* m = h.kind == Hit::Kind::None ? nullptr : &scene_.modules[h.module];
    std::optional<model::CableEnd> target;
    switch (h.kind) {
        case Hit::Kind::None:
        case Hit::Kind::Apart:
            break;
        case Hit::Kind::Socket:  // another cable to the same parameter
            if (cable.fromOutput && m->fx) target = model::CableEnd{*m->fx, m->mods[h.item]};
            break;
        case Hit::Kind::Body:
        case Hit::Kind::Display:
            // On a plugin module's body: which of its plug-in's parameters.
            if (cable.fromOutput && m->plugin) {
                return host_.pickParam(cable.from, m->id, cable.replace, at);
            }
            break;
        case Hit::Kind::Jack:
        case Hit::Kind::Control:
        case Hit::Kind::Ring: {
            // An input or a parameter when the cable comes from an output; an
            // output when it was drawn backwards from an input.
            const PanelItem& item = m->face.items[h.item];
            const bool output = item.kind == Kind::Output;
            if (cable.fromOutput ? !output && item.kind != Kind::Toggle : output)
                target = endOf(*m, item);
            break;
        }
    }
    if (target && !target->key.empty()) {
        if (cable.fromOutput)
            host_.connect(cable.from, *target, cable.replace);
        else
            host_.connect(*target, cable.from, std::nullopt);
    } else if (cable.replace) {
        host_.disconnect(*cable.replace);  // pulled out and let go
    } else if (!m) {
        // A new cable let go on nothing: a module for it to plug into.
        host_.quickAdd(at, toSpace(at), {}, LooseEnd{cable.from, cable.fromOutput});
    }
}

bool RackSpace::onKey(const ui::KeyEvent& e) {
    if (e.key == SDLK_SPACE && !e.mods) {
        if (!spaceHeld_) {
            spaceHeld_ = true;
            spaceUsed_ = false;
        }
        return true;  // the transport hears it on release, if no drag used it
    }
    if (e.key == SDLK_ESCAPE && drag_) {
        endDrag(false);
        return true;
    }
    // Delete, Backspace and Alt+C (the arrange view's and MIDI editor's keys)
    // delete the selection. They stop here even with nothing selected, so the
    // window's unhandled keys never delete the arrange view's selection.
    if (((e.key == SDLK_DELETE || e.key == SDLK_BACKSPACE) && !e.mods) ||
        (e.key == SDLK_C && e.mods == ui::kAlt)) {
        if (!selection_.empty()) host_.deleteSelected();
        return true;
    }
    if (e.mods & ui::kCtrl) {
        if (e.key == SDLK_V) {
            host_.pasteAt(pastePoint());
            return true;
        }
        const bool some = !selection_.empty();
        if (some && e.key == SDLK_C) {
            host_.copySelected();
            return true;
        }
        if (some && e.key == SDLK_X) {
            host_.cutSelected();
            return true;
        }
        if (some && e.key == SDLK_D) {
            host_.duplicateSelected();
            return true;
        }
    }
    // Arrows nudge the selection: 10 units, Shift 1.
    if (!selection_.empty() && !(e.mods & ui::kCtrl)) {
        const double step = e.mods & ui::kShift ? 1 : 10;
        const double dx = e.key == SDLK_LEFT ? -step : e.key == SDLK_RIGHT ? step : 0;
        const double dy = e.key == SDLK_UP ? -step : e.key == SDLK_DOWN ? step : 0;
        if (dx != 0 || dy != 0) {
            nudge(dx, dy);
            return true;
        }
    }
    if (e.key == SDLK_HOME && (e.mods & ui::kShift) && !selection_.empty()) {
        frame(selection_);
        return true;
    }
    if (e.key == SDLK_A && (e.mods & ui::kCtrl)) {
        std::set<model::Id> all;
        for (const auto& m : scene_.modules) all.insert(m.id);
        select(std::move(all));
        return true;
    }
    if (e.key == SDLK_HOME) {
        frameAll();
        return true;
    }
    if (!(e.mods & ui::kCtrl)) return false;
    if (e.key == SDLK_0)
        zoomAt(middle(), 1.0 / view_.zoom);
    else if (e.key == SDLK_EQUALS || e.key == SDLK_PLUS || e.key == SDLK_KP_PLUS)
        zoomAt(pointer_.value_or(middle()), 1.25);
    else if (e.key == SDLK_MINUS || e.key == SDLK_KP_MINUS)
        zoomAt(pointer_.value_or(middle()), 0.8);
    else
        return false;
    return true;
}

void RackSpace::nudge(double dx, double dy) {
    std::vector<Move> moves;
    for (auto& m : scene_.modules)
        if (selection_.contains(m.id)) {
            m.x += dx;
            m.y += dy;
            moves.push_back({m.id, m.x, m.y});
        }
    invalidate();
    if (!moves.empty()) host_.moveModules(moves);
}

// Typing a letter or digit into the space adds a module there by name.
bool RackSpace::onText(std::string_view text) {
    if (text.empty() || drag_) return false;
    if (!std::isalnum(static_cast<unsigned char>(text.front()))) return false;
    const ui::Point at = pointerOrMiddle();
    host_.quickAdd(at, toSpace(at), std::string(text), std::nullopt);
    return true;
}

bool RackSpace::coalescesDrag() const { return drag_.has_value(); }

bool RackSpace::onKeyUp(const ui::KeyEvent& e) {
    if (e.key != SDLK_SPACE || !spaceHeld_) return false;
    spaceHeld_ = false;
    if (!spaceUsed_ && !inHand<Pan>()) host_.spaceTapped();
    return true;
}

}  // namespace supple::gui
