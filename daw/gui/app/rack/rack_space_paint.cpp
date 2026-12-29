// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// How the rack space looks: the modules with their controls, displays and
// labels, the cables over them, and what an empty rack says.
#include <nanovg.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "rack/rack_labels.h"
#include "rack/rack_space.h"
#include "rack/rack_space_internal.h"
#include "supple/ui/design.h"

namespace supple::gui {

using namespace rack_space_detail;

namespace {

NVGcolor nvg(ui::Color c) { return nvgRGBAf(c.r, c.g, c.b, c.a); }

// A label in its box: shrunk to fit, down to three quarters of its size,
// before the canvas cuts it with an ellipsis.
void fitText(ui::Canvas& c, const ui::Rect& box, std::string_view s, ui::Font font, float size,
             ui::Color col, int align) {
    const float w = c.textWidth(s, font, size);
    if (w > box.w && w > 0) {
        // Widths are measured in whole pixels: step down until it does fit.
        const float floor = size * 0.75f;
        size = std::max(floor, size * box.w / w);
        while (size > floor && c.textWidth(s, font, size) > box.w)
            size = std::max(floor, size - 0.25f);
    }
    c.text(box, s, font, size, col, align);
}

// A name inside its control's box (a toggle's): as fitText, then on two
// lines when the box is tall enough, else cut with an ellipsis.
void fitLines(ui::Canvas& c, const ui::Rect& box, const std::string& s, ui::Font font, float size,
              ui::Color col) {
    if (c.textWidth(s, font, size) <= box.w || c.textWidth(s, font, racks::kLabelMin) <= box.w)
        return fitText(c, box, s, font, size, col, ui::kCenter | ui::kMiddle);
    for (float z = size; z >= racks::kLabelMin - 0.01f; z -= 0.25f) {
        const float line = z * 1.15f;
        if (2 * line > box.h + 2) continue;
        const auto lines = c.wrap(s, font, z, box.w);
        if (lines.size() != 2) continue;
        const float y = box.y + box.h / 2 - line;
        for (std::size_t k = 0; k < 2; ++k)
            c.text({box.x - 1, y + line * static_cast<float>(k), box.w + 2, line}, lines[k], font,
                   z, col, ui::kCenter | ui::kMiddle);
        return;
    }
    c.text(box, s, font, racks::kLabelMin, col, ui::kCenter | ui::kMiddle);
}

}  // namespace

double RackSpace::outputLevel(const RackScene::Module& src, int out) const {
    if (!src.type || out < 0) return 0;
    const auto i = static_cast<std::size_t>(out);
    double peak = 0, value = 0;
    if (src.live && i < src.telemetry.peaks.size()) {
        peak = D(src.telemetry.peaks[i]);
        value = src.telemetry.outputs[i];
    } else if (src.measured && i < src.levels.size()) {
        // Only a peak: a gate that rose in the block is on.
        peak = value = D(src.levels[i]);
    } else {
        return 0;
    }
    const auto& port = src.type->output(out);
    switch (port.signal) {
        case Signal::Gate:
            return value >= 0.5 ? 1.0 : 0.15 * std::min(1.0, peak);
        case Signal::Pitch:
            return 0.55;  // a pitch is there or not, never loud
        case Signal::Audio:
            return std::min(1.0, std::sqrt(peak));
        default:
            return std::min(1.0, std::fabs(value) * 0.8 + 0.2 * peak);
    }
}

// How lit a jack is, 0..1: an output's own level; an input's, its cables'.
double RackSpace::jackLevel(const RackScene::Module& m, const PanelItem& item) const {
    if (!m.type) return 0;
    if (item.kind == Kind::Output) return outputLevel(m, item.index);
    double level = 0;
    const model::CableEnd end = endOf(m, item);
    for (const auto& c : scene_.cables)
        if (c.to == end)
            if (const auto* src = scene_.module(c.from.object); src && src->type)
                level = std::max(level, outputLevel(*src, src->type->output(c.from.key)));
    return level;
}

void RackSpace::paintJack(ui::Canvas& c, const RackScene::Module& m, const PanelItem& item,
                          bool hot) const {
    const ui::Theme& t = c.theme();
    const ui::Color face = t.color("module"), quiet = t.color("ink-quiet");
    const ui::Point centre = centreOf(m, item);
    const bool output = item.kind == Kind::Output;
    const auto& port = output ? m.type->output(item.index) : m.type->input(item.index);
    // A disabled plug-in's jacks carry nothing: their rings go faint.
    const ui::Color sig =
        t.color(m.mark == FxAttention::Mark::Disabled ? "ink-faint" : signalToken(port.signal));
    const double level = jackLevel(m, item);
    if (level > 0.02)
        c.fillCircle(centre, kJackR + 3.5f, sig.withAlpha(static_cast<float>(0.32 * level)));
    // Outputs get a solid collar, inputs an open ring. This remains legible
    // even when a patch uses a custom cable colour.
    const bool paper = t.design() == ui::Design::Linen;
    c.fillCircle(centre, kJackR + 0.75f, t.color("rail"));
    c.fillCircle(centre, kJackR, output ? sig : face);
    if (!output) c.strokeCircle(centre, kJackR - 1, sig, 1.8f);
    c.fillCircle(centre, kJackR - 3, paper ? t.color("module-well") : t.color("module-title"));
    c.fillCircle(centre, kJackR - 4.3f, t.color("jack-hole"));
    if (t.design() == ui::Design::Slate)
        c.strokeArc(centre, kJackR - 3.3f, 0.3f, kPi - 0.3f, t.color("white").withAlpha(0.26f),
                    0.85f);
    if (t.design() == ui::Design::Ochre) {
        c.strokeArc(centre, kJackR - 3.4f, 0.18f, kPi - 0.18f, t.color("cap"), 1.25f);
        c.strokeArc(centre, kJackR - 3.4f, kPi + 0.18f, 2 * kPi - 0.18f, t.color("rail"), 1.25f);
    }
    if (level > 0.02)
        c.fillCircle(centre, kJackR - 7.5f, sig.withAlpha(static_cast<float>(0.9 * level)));
    // While a cable is drawn, the jacks it may end on answer.
    if (const auto* cable = inHand<DrawCable>(); cable && output != cable->fromOutput)
        c.strokeCircle(centre, kJackR + 2.5f, sig.withAlpha(0.75f), 1.5f);
    if (hot) c.strokeCircle(centre, kJackR + 1.5f, t.color("focus"), 1.5f);
    if (m.live && output && static_cast<std::size_t>(item.index) < m.telemetry.channels.size() &&
        m.telemetry.channels[static_cast<std::size_t>(item.index)] > 1)
        if (words())
            c.text({centre.x + kJackR - 2, centre.y - kJackR - 3, 10, 8},
                   std::to_string(m.telemetry.channels[static_cast<std::size_t>(item.index)]),
                   ui::Font::MonoBold, 7.5f, quiet, ui::kLeft | ui::kMiddle);
}

void RackSpace::paintKnob(ui::Canvas& c, const RackScene::Module& m, const PanelItem& item,
                          const sd::ParamModel& p, double v, bool lit) const {
    const ui::Theme& t = c.theme();
    const ui::Color face = t.color("module"), ink = t.color("ink"), quiet = t.color("ink-quiet");
    const ui::Color accent = t.color("accent");
    const ui::Point centre = centreOf(m, item);
    const float pos = static_cast<float>(rack::knobPosition(p, v));
    const float r = static_cast<float>(item.w) / 2;
    const float a = kArc0 + pos * kArcSpan;
    const float o = kArc0 + static_cast<float>(paramOrigin(p)) * kArcSpan;
    const float track = std::max(1.5f, r * 0.11f);
    c.strokeArc(centre, r - track / 2, kArc0, kArc0 + kArcSpan,
                t.color("rule").toward(t.color("ink"), 0.12f), track);
    if (std::fabs(a - o) > 0.01f)
        c.strokeArc(centre, r - track / 2, std::min(a, o), std::max(a, o), accent, track);
    // Steps of a choice or a short integer range, as dots.
    const int steps = p.kind == sd::ParamModel::Kind::Choice ? static_cast<int>(p.choices.size())
                      : p.kind == sd::ParamModel::Kind::Integer
                          ? static_cast<int>(p.max - p.min) + 1
                          : 0;
    if (steps >= 2 && steps <= 16)
        for (int s = 0; s < steps; ++s) {
            const float as = kArc0 + kArcSpan * static_cast<float>(s) / (steps - 1);
            c.fillCircle(
                {centre.x + std::cos(as) * (r + 2.5f), centre.y + std::sin(as) * (r + 2.5f)}, 0.9f,
                quiet);
        }
    const float cap = std::max(1.f, r - track - 2.4f);
    const bool paper = t.design() == ui::Design::Linen;
    ui::drawDialCap(c, centre, cap, lit);
    if (t.design() == ui::Design::Ochre && r >= 12 && (steps < 2 || steps > 16)) {
        for (int tick = 0; tick <= 8; ++tick) {
            const float angle = kArc0 + kArcSpan * static_cast<float>(tick) / 8;
            auto at = [&](float d) {
                return ui::Point{centre.x + d * std::cos(angle), centre.y + d * std::sin(angle)};
            };
            c.line(at(r + 0.8f), at(r + (tick % 4 == 0 ? 3.3f : 2.2f)),
                   tick % 4 == 0 ? ink : quiet);
        }
    }
    const ui::Point direction{std::cos(a), std::sin(a)};
    const auto pointer = paper ? face : t.design() == ui::Design::Ion ? accent : ink;
    if (t.design() == ui::Design::Ion)
        c.fillCircle({centre.x + direction.x * (cap - 2.5f), centre.y + direction.y * (cap - 2.5f)},
                     std::min(2.2f, cap / 3), pointer);
    else
        c.line({centre.x + direction.x * cap * 0.24f, centre.y + direction.y * cap * 0.24f},
               {centre.x + direction.x * (cap - 0.7f), centre.y + direction.y * (cap - 0.7f)},
               pointer, std::max(1.6f, r * 0.11f));
    paintModulation(c, m, item, p, v);
}

// Modulation: the range the cables' amounts span, faint, and the
// value they make now, bright.
void RackSpace::paintModulation(ui::Canvas& c, const RackScene::Module& m, const PanelItem& item,
                                const sd::ParamModel& p, double v) const {
    const ui::Point centre = centreOf(m, item);
    const float r = static_cast<float>(item.w) / 2;
    const float a = kArc0 + static_cast<float>(rack::knobPosition(p, v)) * kArcSpan;
    const auto cables = scene_.cablesAt(endOf(m, item), false);
    if (cables.empty()) return;
    const ui::Color mod = c.theme().color("signal-cv");
    double span = 0;
    for (const auto* k : cables) span += k->amount;
    double reach = v + span;
    if (p.unit == sd::ParamModel::Unit::Hertz) reach = v * std::pow(2.0, span);
    const float ar = kArc0 + static_cast<float>(rack::knobPosition(p, reach)) * kArcSpan;
    const float ring = r + 4.5f;
    if (std::fabs(ar - a) > 0.01f)
        c.strokeArc(centre, ring, std::min(a, ar), std::max(a, ar), mod.withAlpha(0.35f), 2);
    if (m.live && static_cast<std::size_t>(item.index) < m.telemetry.params.size()) {
        const double now = m.telemetry.params[static_cast<std::size_t>(item.index)];
        const float an = kArc0 + static_cast<float>(rack::knobPosition(p, now)) * kArcSpan;
        if (std::fabs(an - a) > 0.01f)
            c.strokeArc(centre, ring, std::min(a, an), std::max(a, an), mod, 2);
        c.fillCircle({centre.x + std::cos(an) * ring, centre.y + std::sin(an) * ring}, 2.2f, mod);
    }
}

void RackSpace::paintItem(ui::Canvas& c, const RackScene::Module& m, const PanelItem& item,
                          std::size_t index, bool hot) const {
    const ui::Theme& t = c.theme();
    const ui::Color face = t.color("module"), ink = t.color("ink"), quiet = t.color("ink-quiet");
    const ui::Color well = t.color("module-well");
    const ui::Point centre = centreOf(m, item);
    const bool dragging = turning(m, index);
    if (isJack(item.kind)) return paintJack(c, m, item, hot);
    if (item.kind == Kind::Display) {
        // A module that draws paints its own display (under the controls).
        if (!(m.type && m.type->code() && m.type->code()->draw()))
            c.fillRound(rectOf(m, item), 2, well);
        return;
    }
    if (item.index < 0 || static_cast<std::size_t>(item.index) >= m.type->params().size()) return;
    const sd::ParamModel& p = m.type->params()[static_cast<std::size_t>(item.index)];
    const double v = dragging ? m.value(item.index) : m.shown(item.index);  // the hand wins
    const float pos = static_cast<float>(rack::knobPosition(p, v));
    const ui::Color accent = t.color("accent");
    const bool showValue = hot || dragging;
    switch (item.kind) {
        case Kind::Knob:
            paintKnob(c, m, item, p, v, showValue);
            break;
        case Kind::Toggle: {
            const ui::Rect r = rectOf(m, item);
            const bool on = v >= 0.5;
            const auto foreground =
                ui::drawKey(c, r,
                            {.hot = hot,
                             .down = dragging,
                             .active = on ? std::optional(accent) : std::nullopt});
            if (words()) fitLines(c, r.inset(2), p.name, ui::Font::UiBold, kLabel, foreground);
            break;
        }
        case Kind::Choice: {
            const ui::Rect r = rectOf(m, item);
            ui::drawField(c, r, dragging, hot, true);
            if (words())
                fitText(c, {r.x + 4, r.y, r.w - 14, r.h}, paramText(p, v), ui::Font::Ui, 9.5f, ink,
                        ui::kLeft | ui::kMiddle);
            const float cx = r.right() - 7, cy = r.y + r.h / 2;
            c.fillPath({{cx - 3, cy - 1.5f}, {cx + 3, cy - 1.5f}, {cx, cy + 2}}, quiet);
            break;
        }
        case Kind::Slider: {
            const ui::Rect r = rectOf(m, item);
            const bool across = r.w >= r.h;
            c.fillRound(r, 2, well);
            if (across) {
                c.fillRound({r.x, r.y, r.w * pos, r.h}, 2, accent.withAlpha(0.8f));
                c.fillRect({r.x + r.w * pos - 1, r.y - 1, 2, r.h + 2}, ink);
            } else {
                c.fillRound({r.x, r.bottom() - r.h * pos, r.w, r.h * pos}, 2,
                            accent.withAlpha(0.8f));
                c.fillRect({r.x - 1, r.bottom() - r.h * pos - 1, r.w + 2, 2}, ink);
            }
            if (showValue && words())
                c.text(r, paramText(p, v), ui::Font::Mono, kLabel, ink, ui::kCenter | ui::kMiddle);
            break;
        }
        case Kind::Readout: {
            const ui::Rect r = rectOf(m, item);
            c.fillRound(r, 2, well);
            if (words())
                fitText(c, {r.x + 4, r.y, r.w / 2, r.h}, p.name, ui::Font::Ui, kLabel, quiet,
                        ui::kLeft | ui::kMiddle);
            if (words()) {
                std::string right;
                ui::Color col = ink;
                if (m.align && item.index >= 0 && item.index < rack::host::kAlignLanes) {
                    const auto u = static_cast<std::size_t>(item.index);
                    if (!scene_.latencyKnown) {
                        right = "?";
                        col = quiet;
                    } else if (!m.alignInfo.connected[u]) {
                        right = "\u2014";
                        col = t.color("ink-faint");
                    } else if (!m.alignInfo.forwardConnected[u]) {
                        right = "loop";
                        col = t.color("ink-faint");
                    } else if (m.bypass) {
                        right = "0 smp";
                        col = t.color("ink-faint");
                    } else {
                        const std::int64_t d = m.alignInfo.applied[u];
                        right = d > 0 ? "+" + std::to_string(d) + " smp" : "0 smp";
                        col = d > 0 ? ink : quiet;
                    }
                } else {
                    const double shown =
                        m.live && static_cast<std::size_t>(item.index) < m.telemetry.params.size()
                            ? m.telemetry.params[static_cast<std::size_t>(item.index)]
                            : v;
                    right = paramText(p, shown);
                }
                c.text({r.x + r.w / 2, r.y, r.w / 2 - 4, r.h}, right, ui::Font::Mono, kLabel, col,
                       ui::kRight | ui::kMiddle);
            }
            break;
        }
        default:
            break;
    }
    // A knob a MIDI controller turns: a small mark, in the knob's gap or at
    // the control's corner.
    if (m.learned.contains(p.key)) {
        const ui::Point at =
            item.kind == Kind::Knob
                ? ui::Point{centre.x, centre.y + static_cast<float>(item.w) / 2 - 1}
                : ui::Point{rectOf(m, item).right() - 1, rectOf(m, item).y + 1};
        c.fillCircle(at, 2.4f, face);
        c.fillCircle(at, 1.6f, accent);
    }
}

// The knobs' and jacks' labels, each in its own room (rack_labels.h); a
// knob under the pointer or in the hand shows its value there instead.
void RackSpace::paintLabels(ui::Canvas& c, const RackScene::Module& m,
                            std::optional<std::size_t> hotItem) const {
    const ui::Theme& t = c.theme();
    const ui::Color ink = t.color("ink"), quiet = t.color("ink-quiet");
    const auto labels = racks::faceLabels(*m.type, m.face, [&](std::string_view s, float size) {
        return c.textWidth(s, ui::Font::Ui, size);
    });
    const auto x0 = static_cast<float>(m.x), y0 = static_cast<float>(m.y);
    for (const auto& l : labels) {
        const PanelItem& item = m.face.items[l.item];
        const bool dragging = turning(m, l.item);
        if (item.kind == Kind::Knob && (hotItem == l.item || dragging) && item.index >= 0 &&
            static_cast<std::size_t>(item.index) < m.type->params().size()) {
            const auto i = static_cast<std::size_t>(item.index);
            const sd::ParamModel& p = m.type->params()[i];
            const double v = dragging ? m.value(item.index) : m.shown(item.index);
            const std::string text = paramText(p, v);
            // Over the neighbours' labels when it needs the room, on the face's colour.
            const float w =
                std::max(l.cell.w, std::min(64.0f, c.textWidth(text, ui::Font::Mono, kLabel) + 6));
            const float cx = x0 + static_cast<float>(item.x);
            const ui::Rect box{cx - w / 2, y0 + l.cell.y, w, l.cell.h};
            if (w > l.cell.w) c.fillRound(box, 2, t.color("module"));
            fitText(c, box, text, ui::Font::Mono, kLabel, ink, ui::kCenter | ui::kMiddle);
            continue;
        }
        const ui::Color col = item.kind == Kind::Output ? ink : quiet;
        float y = y0 + l.box.y;
        for (std::size_t k = 0; k < l.lines.size(); ++k) {
            const float h = k == 0 ? l.cell.h : racks::kLabelLine2;
            c.text({x0 + l.box.x - 1, y, l.box.w + 2, h}, l.lines[k], ui::Font::Ui, l.size, col,
                   ui::kCenter | ui::kMiddle);
            y += h;
        }
    }
}

void RackSpace::paintModule(ui::Canvas& c, const RackScene::Module& m, bool selected,
                            bool hot) const {
    const ui::Theme& t = c.theme();
    NVGcontext* vg = c.vg();
    const ui::Rect r = m.rect();
    const bool paper = t.design() == ui::Design::Linen;
    const bool ion = t.design() == ui::Design::Ion;
    const float radius = t.radius("s");
    if (paper) {
        c.fillRound({r.x + 2.5f, r.y + 3, r.w, r.h}, radius, t.color("ink").withAlpha(0.17f));
    } else {
        nvgBeginPath(vg);
        nvgRect(vg, r.x - 12, r.y - 8, r.w + 24, r.h + 24);
        nvgFillPaint(vg,
                     nvgBoxGradient(vg, r.x, r.y + 4, r.w, r.h, radius + 2, 12,
                                    nvg(t.color("shadow").withAlpha(0.66f)), nvgRGBAf(0, 0, 0, 0)));
        nvgFill(vg);
    }
    // The first port identifies the signal on the title rail, even when a
    // module is turned down or disconnected. The port rings retain each type.
    const auto category = [&] {
        if (!m.type) return t.color("meter-clip");
        if (m.rests() || m.mark == FxAttention::Mark::Disabled) return t.color("ink-faint");
        if (!m.type->outputs().empty()) return t.color(signalToken(m.type->output(0).signal));
        if (!m.type->inputs().empty()) return t.color(signalToken(m.type->input(0).signal));
        return t.color("accent");
    }();
    const auto face = t.color("module");
    const auto plate = t.color("module-title")
                           .toward(category, paper ? 0.09f
                                             : ion ? 0.24f
                                                   : 0.13f);
    c.fillRound(r, radius, face);
    const float head = m.plugin ? 58.0f : static_cast<float>(rack::kTitleHeight);
    c.save();
    c.clip({r.x, r.y, r.w, head});
    if (t.design() == ui::Design::Ochre) {
        c.gradient({r.x, r.y, r.w, head + radius}, radius, plate.toward(t.color("cap"), 0.10f),
                   plate.toward(t.color("rail"), 0.32f));
        c.fillRect({r.x + radius, r.y + 1, r.w - 2 * radius, 1}, t.color("cap").withAlpha(0.37f));
    } else
        c.fillRound(r, radius, plate);
    c.restore();
    c.fillRect({r.x + 1, r.y + head - 1, r.w - 2, 1}, t.color("rule"));
    if (!m.plugin) {
        if (paper)
            c.fillRect({r.x + 1, r.y + 1, r.w - 2, 2}, category);
        else
            c.fillRound({r.x + 3.5f, r.y + head / 2 - 4.5f, 2.5f, 9}, 1.25f, category);
    }
    // A failed effect passes dry audio, so its jacks keep their signal colour.
    const bool marked = m.mark != FxAttention::Mark::None;
    if (marked)
        c.fillRect({r.x, r.y + radius, 2.0f, r.h - 2 * radius},
                   t.color(m.mark == FxAttention::Mark::Failed ? "meter-clip" : "meter-hot"));
    const ui::Color ink =
        t.color(m.rests() || m.mark == FxAttention::Mark::Disabled ? "ink-faint" : "ink");
    if (m.plugin) {
        // A plug-in shows its name, and opens on a click.
        if (words())
            fitText(c, {r.x + 10, r.y + 10, r.w - 20, 22}, m.title, ui::Font::UiBold, 13.5f, ink,
                    ui::kCenter | ui::kMiddle);
        if (words())
            c.text({r.x + 10, r.y + 32, r.w - 20, 14}, m.subtitle.empty() ? "Plug-in" : m.subtitle,
                   ui::Font::Ui, 9.5f,
                   t.color(m.mark == FxAttention::Mark::Failed ? "meter-clip" : "ink-quiet"),
                   ui::kCenter | ui::kMiddle);
        if (words() && !m.bypass) {
            if (m.ownLatency > 0)
                c.text({r.x + 10, r.y + 45, r.w - 20, 11},
                       formatLatency(m.ownLatency, scene_.sampleRate, false), ui::Font::Mono, 8.0f,
                       t.color("ink-quiet"), ui::kCenter | ui::kMiddle);
            else if (m.pdcIgnored && m.rawLatency > 0)
                c.text({r.x + 10, r.y + 45, r.w - 20, 11},
                       formatLatency(m.rawLatency, scene_.sampleRate, false) + " \u00b7 PDC off",
                       ui::Font::Mono, 7.5f, t.color("ink-faint"), ui::kCenter | ui::kMiddle);
        }
        // A cable over it: a drop picks one of its plug-in's parameters.
        if (const auto* cable = inHand<DrawCable>();
            cable && cable->fromOutput && pointer_ && r.contains(toSpace(*pointer_))) {
            c.strokeRound({r.x - 1.5f, r.y - 1.5f, r.w + 3, r.h + 3}, radius + 1.5f,
                          t.color("accent"), 1.5f);
            c.fillRect({r.x + 1, r.y + 31, r.w - 2, 16}, plate);
            c.text({r.x + 6, r.y + 32, r.w - 12, 14}, "Drop to modulate a parameter", ui::Font::Ui,
                   9.0f, t.color("accent"), ui::kCenter | ui::kMiddle);
        }
        // The editor's mark: a small window, top right.
        const ui::Rect w{r.right() - 19, r.y + 7, 11, 9};
        const ui::Color mark = hot ? t.color("accent") : t.color("ink-faint");
        c.strokeRound(w, 1.5f, mark, 1.2f);
        c.fillRect({w.x, w.y, w.w, 2.2f}, mark);
    } else {
        if (words()) {
            const bool showBadge = !m.bypass && m.ownLatency > 0;
            if (showBadge) {
                const std::string badge = formatLatency(m.ownLatency, scene_.sampleRate, false);
                const float badgeW = c.textWidth(badge, ui::Font::Mono, 8.0f) + 2;
                if (r.w >= badgeW + 52) {
                    fitText(c, {r.x + 9, r.y + 0.5f, r.w - badgeW - 18, head}, m.title,
                            ion ? ui::Font::MonoBold : ui::Font::UiBold, kTitleFont, ink,
                            ui::kLeft | ui::kMiddle);
                    c.text({r.right() - badgeW - 6, r.y + 0.5f, badgeW, head}, badge,
                           ui::Font::Mono, 8.0f, t.color("ink-quiet"), ui::kRight | ui::kMiddle);
                } else {
                    fitText(c, {r.x + 7, r.y + 0.5f, r.w - 14, head}, m.title,
                            ion ? ui::Font::MonoBold : ui::Font::UiBold, kTitleFont, ink,
                            ui::kCenter | ui::kMiddle);
                }
            } else {
                fitText(c, {r.x + 7, r.y + 0.5f, r.w - 14, head}, m.title,
                        ion ? ui::Font::MonoBold : ui::Font::UiBold, kTitleFont, ink,
                        ui::kCenter | ui::kMiddle);
            }
        }
    }
    // The module's own drawing, under its controls.
    if (m.type && m.type->code() && m.type->code()->draw()) {
        if (ModuleFace* drawn = faceOf(m)) {
            drawn->update(m);
            nvgSave(vg);
            nvgTranslate(vg, r.x, r.y);
            nvgIntersectScissor(vg, 0, 0, r.w, r.h);
            drawn->draw(vg, t, c.fonts(), m.w, m.h);
            nvgRestore(vg);
            if (drawn->stopped())
                c.text({r.x + 6, r.bottom() - 16, r.w - 12, 12}, "draw() ran too long",
                       ui::Font::Ui, 8.5f, t.color("meter-clip"), ui::kCenter | ui::kMiddle);
        }
    }
    if (!m.type) {  // an unknown type: kept, silent, said
        c.text({r.x + 8, r.y + head + 8, r.w - 16, 14}, m.subtitle, ui::Font::UiBold, 9.5f,
               t.color("meter-clip"), ui::kCenter | ui::kMiddle);
        c.text({r.x + 8, r.y + head + 24, r.w - 16, 24}, m.typeId, ui::Font::Mono, 7.5f,
               t.color("ink-quiet"), ui::kCenter | ui::kMiddle);
    } else {
        std::optional<std::size_t> hotItem;
        if (pointer_ && hot && !drag_) {
            const Hit h = hitAt(toSpace(*pointer_));
            if (h.kind == Hit::Kind::Control || h.kind == Hit::Kind::Jack ||
                h.kind == Hit::Kind::Ring)
                hotItem = h.item;
        }
        // Plates first, so a stack of outputs keeps every label; then the
        // controls; then the labels over them all.
        for (const auto& item : m.face.items)
            if (item.kind == Kind::Output) {
                const ui::Point centre = centreOf(m, item);
                c.fillRound({centre.x - 17, centre.y - kJackR - 4, 34, 2 * kJackR + 18}, 3, plate);
            }
        for (std::size_t k = 0; k < m.face.items.size(); ++k)
            paintItem(c, m, m.face.items[k], k, hotItem == k);
        if (words()) paintLabels(c, m, hotItem);
    }
    if (m.rests()) {
        c.save();
        c.clip({r.x, r.y + head, r.w, r.h - head});
        c.fillRound(r, radius, face.withAlpha(0.6f));
        c.restore();
        c.text({r.x + 6, r.y + head + 2, r.w - 12, 12}, m.offline ? "Offline" : "Bypassed",
               ui::Font::UiBold, 8.5f, t.color("ink-quiet"), ui::kCenter | ui::kMiddle);
    }
    c.strokeRound({r.x + 0.5f, r.y + 0.5f, r.w - 1, r.h - 1}, radius,
                  !m.type ? t.color("meter-clip").withAlpha(0.7f)
                  : hot   ? category
                          : t.color("key-edge"),
                  1);
    if (selected) {
        const float w = static_cast<float>(2.0 / view_.zoom);
        c.strokeRound({r.x - w, r.y - w, r.w + 2 * w, r.h + 2 * w}, radius + w, t.color("focus"),
                      w);
    }
    if (m.apart) {
        const ui::Rect tag = RackScene::apartTag(m);
        const ui::Color warm = t.color("meter-hot");
        c.fillRound(tag, tag.h / 2, t.color("module").withAlpha(0.92f));
        c.strokeRound({tag.x + 0.5f, tag.y + 0.5f, tag.w - 1, tag.h - 1}, tag.h / 2,
                      warm.withAlpha(0.7f), 1);
        c.fillCircle({tag.x + 8, tag.y + tag.h / 2}, 2.2f, warm);
        if (words())
            fitText(c, {tag.x + 13, tag.y, tag.w - 18, tag.h},
                    formatLatency(m.apart, scene_.sampleRate, false) + " apart", ui::Font::Ui, 9.0f,
                    ink, ui::kCenter | ui::kMiddle);
    }
    // An Out module's channel hangs under it, as a tag; nonzero arrival joins it.
    if (m.out) {
        const bool fed = !m.subtitle.empty();
        std::string tag = fed ? "→ " + m.subtitle : "→ no channel";
        const bool hasLag = scene_.latencyKnown && m.outputArrival > 0;
        if (hasLag) tag += " \u00b7 " + formatLatency(m.outputArrival, scene_.sampleRate, false);
        const float pad = hasLag ? 40.0f : 20.0f;
        if (words())
            c.text({r.x - pad, r.bottom() + 4, r.w + 2 * pad, 12}, tag, ui::Font::Ui, 9.5f,
                   fed ? t.color("ink-quiet") : t.color("ink-faint"), ui::kCenter | ui::kMiddle);
    } else if ((m.noteOut || m.modOut) && scene_.latencyKnown && m.outputArrival > 0) {
        if (words())
            c.text({r.x - 20, r.bottom() + 4, r.w + 40, 12},
                   formatLatency(m.outputArrival, scene_.sampleRate, false), ui::Font::Mono, 8.5f,
                   t.color("ink-quiet"), ui::kCenter | ui::kMiddle);
    }
}

ui::Color RackSpace::cableColor(const ui::Theme& t, const RackScene::Cable& k) const {
    if (!k.color.empty())
        if (auto col = t.trackColor(k.color)) return *col;
    return t.color(signalToken(k.signal));
}

// A plugin module's plug-in parameter sockets, over the cables into them:
// each shows its cables' amount as an arc around it (270 degrees at 100 %).
void RackSpace::paintSockets(ui::Canvas& c, const RackScene::Module& m) const {
    if (!m.fx) return;
    const ui::Theme& t = c.theme();
    std::optional<std::size_t> hot;
    if (const auto* amount = inHand<SetAmount>(); amount && amount->fraction) {
        if (const auto* k = scene_.cable(amount->cable); k && k->to.object == *m.fx)
            hot = static_cast<std::size_t>(std::ranges::find(m.mods, k->to.key) - m.mods.begin());
    } else if (!drag_ && pointer_)
        if (const Hit h = hitAt(toSpace(*pointer_));
            h.kind == Hit::Kind::Socket && &scene_.modules[h.module] == &m)
            hot = h.item;
    for (std::size_t i = 0; i < m.mods.size(); ++i) {
        const auto cables = scene_.cablesAt({*m.fx, m.mods[i]}, false);
        if (cables.empty()) continue;
        const ui::Point at = RackScene::modSocket(m, i);
        const ui::Color col = cableColor(t, *cables.back());
        double sum = 0;
        for (const auto* k : cables) sum += k->amount;
        c.fillCircle(at, kSocketR + 1.2f, t.color("rule"));
        c.fillCircle(at, kSocketR, t.color("module-title"));
        c.fillCircle(at, kSocketR - 2, t.color("jack-hole"));
        c.fillCircle(at, 2.2f, col);
        const float ring = kSocketR + 3.5f;
        if (hot == i) c.strokeCircle(at, ring, t.color("ink-faint").withAlpha(0.5f), 1.5f);
        const float a0 = -kPi / 2;
        const float a1 = a0 + static_cast<float>(std::clamp(sum, -1.0, 1.0)) * kArcSpan;
        if (std::fabs(a1 - a0) > 0.01f)
            c.strokeArc(at, ring, std::min(a0, a1), std::max(a0, a1), col, 2);
        c.fillCircle({at.x + std::cos(a1) * ring, at.y + std::sin(a1) * ring}, 2.0f, col);
        if (hot == i) c.strokeCircle(at, kSocketR + 1.2f, t.color("focus"), 1.5f);
    }
}

// Zoomed out: each module's name at a readable size, across its top when it
// fits, else down its length, on a plate.
void RackSpace::paintNames(ui::Canvas& c) const {
    const ui::Theme& t = c.theme();
    NVGcontext* vg = c.vg();
    const ui::Rect b = bounds();
    constexpr float kSize = 10.5f;
    for (const auto& m : scene_.modules) {
        const ui::Point a = toWindow({static_cast<float>(m.x), static_cast<float>(m.y)});
        const ui::Rect r{a.x, a.y, static_cast<float>(m.w * view_.zoom),
                         static_cast<float>(m.h * view_.zoom)};
        if (r.intersect(b).empty() || r.w < 10) continue;
        const bool selected = selection_.contains(m.id), hot = hot_ == m.id;
        const ui::Color ink = m.rests() ? t.color("ink-faint") : t.color("ink");
        const ui::Color plate = t.color("module-title").withAlpha(0.92f);
        const float w = c.textWidth(m.title, ui::Font::UiBold, kSize) + 8;
        if (w <= r.w + 6 || r.h < w + 8) {
            const float bw = std::min(w, r.w + 6);
            const ui::Rect box{r.x + r.w / 2 - bw / 2, r.y + 2, bw, 15};
            c.fillRound(box, 3, plate);
            if (selected || hot) c.strokeRound(box, 3, t.color("focus"));
            c.save();
            c.clip(box);
            fitText(c, box, m.title, ui::Font::UiBold, kSize, ink, ui::kCenter | ui::kMiddle);
            c.restore();
            continue;
        }
        // Narrow and tall: the name reads down the module, as on hardware.
        nvgSave(vg);
        nvgTranslate(vg, r.x + r.w / 2 + 7.5f, r.y + 3);
        nvgRotate(vg, kPi / 2);
        const ui::Rect box{0, 0, w, 15};
        c.fillRound(box, 3, plate);
        if (selected || hot) c.strokeRound(box, 3, t.color("focus"));
        c.text(box, m.title, ui::Font::UiBold, kSize, ink, ui::kCenter | ui::kMiddle);
        nvgRestore(vg);
    }
}

// The hovered plug-in parameter's name and amount, or latency detail.
void RackSpace::paintHover(ui::Canvas& c) const {
    const auto h = hoverNote();
    if (!h || h->text.empty()) return;
    const ui::Theme& t = c.theme();
    const ui::Rect b = bounds();
    const float w = c.textWidth(h->text, ui::Font::Ui, 10.5f) + 14;
    const ui::Point at = toWindow(h->at);
    const float x = std::clamp(at.x - w / 2, b.x + 4, std::max(b.x + 4, b.right() - w - 4));
    float top = at.y - static_cast<float>(D(kSocketR + 6) * view_.zoom) - 20;
    if (top < b.y + 4) top = std::min(b.bottom() - 22, at.y + 14);
    const ui::Rect box{x, top, w, 18};
    c.fillRound(box, 4, t.color("panel"));
    c.strokeRound(box, 4, t.color("rule"));
    c.text(box, h->text, ui::Font::Ui, 10.5f, t.color("ink"), ui::kCenter | ui::kMiddle);
}

namespace {

void cablePath(NVGcontext* vg, const Curve& k) {
    nvgBeginPath(vg);
    nvgMoveTo(vg, k.p0.x, k.p0.y);
    nvgBezierTo(vg, k.c0.x, k.c0.y, k.c1.x, k.c1.y, k.p1.x, k.p1.y);
    nvgLineCap(vg, NVG_ROUND);
}

void strokePath(NVGcontext* vg, float width, ui::Color col) {
    nvgStrokeWidth(vg, width);
    nvgStrokeColor(vg, nvg(col));
    nvgStroke(vg);
}

void drawCord(ui::Canvas& c, const Curve& k, ui::Color col, float width, float alpha) {
    const ui::Theme& t = c.theme();
    NVGcontext* vg = c.vg();
    cablePath(vg, k);
    strokePath(vg, width + 1.6f, col.toward({0, 0, 0, 1}, 0.55f).withAlpha(0.85f * alpha));
    strokePath(vg, width, col.withAlpha(alpha));
    if (t.design() == ui::Design::Slate || t.design() == ui::Design::Ochre)
        strokePath(vg, std::max(0.8f, width * 0.32f),
                   col.toward(t.color("white"), 0.4f).withAlpha(0.55f * alpha));
    else if (t.design() == ui::Design::Ion)
        strokePath(vg, width + 4, col.withAlpha(0.15f * alpha));
}

// A feedback cable: dashes over a dim cord.
void drawDashes(ui::Canvas& c, const Curve& k, ui::Color col, float width, float alpha) {
    constexpr int n = 40;
    NVGcontext* vg = c.vg();
    ui::Point prev = k.p0;
    for (int i = 1; i <= n; ++i) {
        const ui::Point q = at(k, static_cast<float>(i) / n);
        if (i % 2 == 1) {
            nvgBeginPath(vg);
            nvgMoveTo(vg, prev.x, prev.y);
            nvgLineTo(vg, q.x, q.y);
            nvgLineCap(vg, NVG_ROUND);
            strokePath(vg, width, col.withAlpha(alpha));
        }
        prev = q;
    }
}

// Around the cord of a cable that carries signal, as strong as `amount`.
void drawGlow(ui::Canvas& c, const Curve& k, ui::Color col, float width, float amount) {
    cablePath(c.vg(), k);
    strokePath(c.vg(), width + 3 + 6 * amount, col.withAlpha(0.16f * amount));
    strokePath(c.vg(), width + 1.6f + 2.4f * amount, col.withAlpha(0.3f * amount));
}

void drawPlug(ui::Canvas& c, ui::Point p, ui::Color col, float alpha, bool small) {
    const ui::Theme& t = c.theme();
    const float r = small ? 3.5f : kJackR - 3.0f;
    c.fillCircle(p, r + 1.2f, col.toward({0, 0, 0, 1}, 0.55f).withAlpha(alpha));
    c.fillCircle(p, r, col.withAlpha(alpha));
    c.fillCircle(p, r * 0.61f, col.toward(t.color("jack-hole"), 0.82f).withAlpha(alpha));
    if (small) return;
    if (t.design() == ui::Design::Ochre) {
        c.strokeCircle(p, r * 0.68f, t.color("cap").withAlpha(0.83f * alpha), 1.15f);
        c.strokeArc(p, r - 0.5f, 1.14f * kPi, 1.70f * kPi,
                    t.color("white").withAlpha(alpha * 0.70f), 0.95f);
    }
    c.fillCircle(p, r * 0.27f, col.withAlpha(alpha));
}

}  // namespace

// Whether the pointer or the selection is on the cable or at one of its ends.
bool RackSpace::cableInFocus(std::size_t cable) const {
    auto owner = [&](const model::CableEnd& end) {
        if (end.object.kind != model::Kind::Fx) return end.object;
        const auto* m = scene_.moduleOfFx(end.object);
        return m ? m->id : end.object;
    };
    const model::Id from = owner(scene_.cables[cable].from), to = owner(scene_.cables[cable].to);
    return hotCable_ == cable || (hot_ && (from == *hot_ || to == *hot_)) ||
           selection_.contains(from) || selection_.contains(to);
}

// How strongly a cable glows: its source output's level. A pitch is always
// there, so it glows faintly.
float RackSpace::cableGlow(const RackScene::Cable& k) const {
    const auto* src = scene_.module(k.from.object);
    const int out = src && src->type ? src->type->output(k.from.key) : -1;
    if (out < 0) return 0;
    const double level = outputLevel(*src, out);
    if (src->type->output(out).signal == Signal::Pitch) return level > 0 ? 0.35f : 0.0f;
    return static_cast<float>(level);
}

void RackSpace::paintCable(ui::Canvas& c, const RackScene::Cable& k, float alpha) const {
    const auto a = scene_.endPoint(k.from, true), b = scene_.endPoint(k.to, false);
    if (!a || !b) return;
    ui::Color col = cableColor(c.theme(), k);
    const auto* src = scene_.module(k.from.object);
    bool poly = false;
    if (src && src->live && src->type) {
        const int out = src->type->output(k.from.key);
        poly = out >= 0 && static_cast<std::size_t>(out) < src->telemetry.channels.size() &&
               src->telemetry.channels[static_cast<std::size_t>(out)] > 1;
    }
    const float width = poly ? 4.6f : 3.0f;
    const Curve curve = curveOf(*a, *b);
    if (const float g = cableGlow(k); g > 0.02f) {
        drawGlow(c, curve, col, width, g * alpha);
        col = col.toward({1, 1, 1, 1}, 0.3f * g);
    }
    drawCord(c, curve, col, width, k.feedback ? alpha * 0.35f : alpha);
    if (k.feedback) drawDashes(c, curve, col, width, alpha);
    drawPlug(c, *a, col, alpha, false);
    if (k.to.object.kind != model::Kind::Fx)  // else it ends in a socket
        drawPlug(c, *b, col, alpha, k.param);
}

// The cable in hand, from its end to the pointer.
void RackSpace::paintDrawnCable(ui::Canvas& c, const DrawCable& drawn) const {
    const auto start = scene_.endPoint(drawn.from, drawn.fromOutput);
    if (!start || !pointer_) return;
    const ui::Point end = toSpace(*pointer_);
    const ui::Color col =
        c.theme().color(signalToken(scene_.signalOf(drawn.from, drawn.fromOutput)));
    drawCord(c, drawn.fromOutput ? curveOf(*start, end) : curveOf(end, *start), col, 3.0f, 1.0f);
    drawPlug(c, *start, col, 1.0f, false);
    drawPlug(c, end, col, 1.0f, false);
}

// What the pointer or the selection is on keeps its cables bright and on top;
// the rest step back, far when many cross.
void RackSpace::paintCables(ui::Canvas& c) const {
    const bool many = static_cast<int>(scene_.cables.size()) >= kManyCables;
    const auto* drawn = inHand<DrawCable>();
    const bool anyFocus = hotCable_ || hot_ || !selection_.empty();
    auto paint = [&](bool focus) {
        const float alpha = drawn      ? (many ? 0.3f : 0.6f)
                            : focus    ? 1.0f
                            : anyFocus ? (many ? 0.12f : 0.45f)
                            : many     ? 0.7f
                                       : 1.0f;
        for (std::size_t i = 0; i < scene_.cables.size(); ++i) {
            if (drawn && drawn->replace == scene_.cables[i].id) continue;  // in the hand
            if (cableInFocus(i) == focus) paintCable(c, scene_.cables[i], alpha);
        }
    };
    paint(false);
    if (anyFocus) paint(true);
    if (drawn) paintDrawnCable(c, *drawn);
}

// Keep the grid in patch coordinates. At small zoom factors show just the
// coarser subdivisions so work is bounded by the visible pixel count.
static void patchGrid(ui::Canvas& c, ui::Rect b, double x, double y, double zoom) {
    const auto& t = c.theme();
    const bool paper = t.design() == ui::Design::Linen;
    double spacing = 24 * zoom;
    if (!(spacing > 0) || !std::isfinite(spacing)) return;
    while (spacing < 19) spacing *= 2;
    const float step = static_cast<float>(spacing);
    const float startX = b.x - static_cast<float>(std::fmod(x * zoom, spacing));
    const float startY = b.y - static_cast<float>(std::fmod(y * zoom, spacing));
    auto* vg = c.vg();
    nvgBeginPath(vg);
    const bool cross = t.design() == ui::Design::Ion;
    for (float sy = startY; sy < b.bottom(); sy += step) {
        for (float sx = startX; sx < b.right(); sx += step) {
            const float cx = std::floor(sx) + 0.5f, cy = std::floor(sy) + 0.5f;
            if (cross) {
                nvgRect(vg, cx - 2.5f, cy - 0.5f, 5, 1);
                nvgRect(vg, cx - 0.5f, cy - 2.5f, 1, 5);
            } else
                nvgRect(vg, cx - 0.9f, cy - 0.9f, 1.8f, 1.8f);
        }
    }
    nvgFillColor(vg, nvg(t.color("ink-faint").withAlpha(cross ? 0.18f : paper ? 0.34f : 0.25f)));
    nvgFill(vg);
}

void RackSpace::paint(ui::Canvas& c) {
    const ui::Theme& t = c.theme();
    const ui::Rect b = bounds();
    c.fillRect(b, t.color("ground"));
    c.save();
    c.clip(b);
    patchGrid(c, b, view_.x, view_.y, view_.zoom);
    NVGcontext* vg = c.vg();
    nvgSave(vg);
    nvgTranslate(vg, static_cast<float>(D(b.x) - view_.x * view_.zoom),
                 static_cast<float>(D(b.y) - view_.y * view_.zoom));
    nvgScale(vg, static_cast<float>(view_.zoom), static_cast<float>(view_.zoom));
    const ui::Rect seen = visibleSpace();
    const ui::Rect reach{seen.x - 40, seen.y - 40, seen.w + 80, seen.h + 80};
    auto paintSome = [&](bool selected) {
        for (const auto& m : scene_.modules) {
            if (selection_.contains(m.id) != selected) continue;
            if (reach.intersect(m.rect()).empty()) continue;
            paintModule(c, m, selected, hot_ == m.id);
        }
    };
    paintSome(false);
    paintSome(true);
    paintCables(c);
    for (const auto& m : scene_.modules)
        if (!m.mods.empty() && !reach.intersect(m.rect()).empty()) paintSockets(c, m);
    nvgRestore(vg);
    if (!words()) paintNames(c);
    paintHover(c);
    if (inHand<Marquee>() && drag_->moved) {
        const ui::Point from = toWindow(drag_->at), to = drag_->last;
        const ui::Rect r{std::min(from.x, to.x), std::min(from.y, to.y), std::fabs(to.x - from.x),
                         std::fabs(to.y - from.y)};
        c.fillRect(r, t.color("selection").withAlpha(0.35f));
        c.strokeRect(r, t.color("focus").withAlpha(0.8f));
    }
    if (dropAt_ && !dropName_.empty()) {
        const ui::Rect g{dropAt_->x, dropAt_->y, static_cast<float>(110 * view_.zoom),
                         static_cast<float>(rack::kTitleHeight * view_.zoom)};
        c.fillRound(g, 4, t.color("module-title").withAlpha(0.85f));
        c.strokeRound(g, 4, t.color("focus"));
        c.text(g.inset(4), dropName_, ui::Font::UiBold, 11, t.color("ink"),
               ui::kCenter | ui::kMiddle);
    }
    startLinks_[0] = startLinks_[1] = {};
    if (startHint_ && !drag_ && b.w >= 164) {
        const bool empty = scene_.modules.empty();
        const bool stack = b.w < 328;
        const float mid = b.x + b.w / 2;
        const float height = stack ? 80.f : 36.f;
        float y = b.y + (b.h - height) / 2;
        if (empty && !emptyText_.empty() && b.h > height + 172) {
            y += 66;
            // A pair of patched sockets in the blank workspace.
            const ui::Point a{mid - 33, y - 130}, z{mid + 33, y - 119};
            const ui::Color cord = t.color("accent");
            nvgBeginPath(vg);
            nvgMoveTo(vg, a.x, a.y);
            nvgBezierTo(vg, mid - 27, a.y + 46, mid + 24, z.y + 23, z.x, z.y);
            nvgStrokeWidth(vg, 3);
            nvgStrokeColor(vg, nvg(cord));
            nvgStroke(vg);
            for (ui::Point p : {a, z}) {
                c.fillCircle(p, 11, t.color("raised"));
                c.strokeCircle(p, 10, cord, 1.5f);
                c.fillCircle(p, 5, cord);
            }
            c.text({b.x, y - 85, b.w, 35}, "Build a rack", ui::titleFace(t.design()),
                   t.type("display"), t.color("ink"), ui::kCenter | ui::kMiddle);
            c.text({b.x + 10, y - 47, b.w - 20, 20}, emptyText_, ui::Font::Ui, t.type("small"),
                   t.color("ink-quiet"), ui::kCenter | ui::kMiddle);
        } else {
            for (const auto& m : scene_.modules) {
                const ui::Rect r = m.rect();
                if (!seen.intersect(r).empty()) y = std::max(y, toWindow({r.x, r.bottom()}).y + 34);
            }
        }
        if (y + height <= b.bottom() - 8) {
            auto key = [&](int index, ui::Icon icon, const char* label) {
                const float x = mid + (stack ? -76 : index == 0 ? -157 : 5);
                const ui::Rect r{x, y + (stack && index == 1 ? 44.f : 0.f), 152, 36};
                startLinks_[index] = r;
                ui::KeyState state;
                state.hot = startHot_ == index;
                if (index == 1) state.active = t.color("accent");
                const auto ink = ui::drawKey(c, r, state);
                const float left = r.x + (r.w - c.textWidth(label, ui::Font::UiBold, 12) - 22) / 2;
                ui::drawIcon(c, icon, {left, r.y, 16, r.h}, ink);
                c.text({left + 22, r.y, r.right() - left - 22, r.h}, label, ui::Font::UiBold, 12,
                       ink);
            };
            key(0, ui::Icon::Plus, "Add a module");
            key(1, ui::Icon::Rack, "Start from patch");
        }
    }
    c.restore();
}

}  // namespace supple::gui
