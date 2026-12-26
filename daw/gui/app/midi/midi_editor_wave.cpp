// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// An audio clip in the roll: its waveform as the clip plays it, its hits and its stretch markers.
#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "midi/midi_editor.h"
#include "midi/midi_editor_internal.h"
#include "supple/peaks/peaks.h"
#include "supple/ui/gl.h"
#include "supple/ui/popup.h"
#include "supple/ui/root.h"
#include "supple/views/item_body.h"

namespace supple::gui {
namespace midi_editor_detail {

void Roll::paintAudio(ui::Canvas& c, const Geometry& g) {
    const ui::Theme& t = c.theme();
    const ui::Rect b = bounds();
    c.fillRect(b, t.color("panel"));
    // The snap grid faint, the ruler's labelled lines over it.
    for (const auto& [step, alpha] :
         {std::pair{s_.audioGrid(), 0.25f}, {timeStep(s_.pixelsPerBeat, 56), 0.6f}}) {
        const double first = std::floor(std::max(0.0, g.beatOf(b.x)) / step) * step;
        for (double at = first; g.xOf(at) <= b.right(); at += step)
            c.fillRect({g.xOf(at), b.y, 1, b.h}, t.color("rule").withAlpha(alpha));
    }
    paintBounds(c, g);
    // A marker's handle, over its line, which is drawn on the waveform.
    if (s_.wave)
        for (const RollModel::Wave::Mark& mark : s_.wave->marks)
            if (mark.place.marker) c.fillRect({g.xOf(mark.at) - 3, b.y + 1, 7, 5}, t.color("ink"));
    if (s_.warp) c.fillRect({g.xOf(s_.warp->at) - 4, b.y + 1, 9, 5}, t.color("focus"));
}

void Roll::paintGl(const ui::GlFrame& frame) {
    s_.waveColumns = 0;
    if (!s_.audio || !s_.wave || glFailed_ || !theme_) return;
    peaks::PeakService* service = editor_.peaks();
    if (!service) return;
    if (!strips_) {
        auto made = ui::StripRenderer::create();
        if (!made) {
            glFailed_ = true;
            return;
        }
        strips_.emplace(std::move(*made));
    }
    const auto pyramid = service->get(s_.wave->hash, s_.wave->path);
    s_.wavePending = !pyramid;
    const ui::Rect b = bounds();
    const Geometry g{s_, b};
    const float x0 = std::max(b.x, g.xOf(0)), x1 = std::min(b.right(), g.xOf(s_.itemLength));
    if (x1 <= x0 || b.h < 16) return;
    if (pyramid) {  // else the service's delivery repaints (peaksReady)
        const ui::Rect r{x0, b.y + 6, x1 - x0, b.h - 12};
        const ui::Color color = s_.color ? s_.color(*theme_) : theme_->color("accent");
        s_.waveColumns = views::drawAudioBody(
            *strips_, frame, r, *pyramid, s_.wave->take,
            views::clipWindow(
                s_.wave->window, [g](float x) { return g.beatOf(x); }, s_.pixelsPerBeat),
            s_.wave->gain, ui::packRgba(color.withAlpha(0.85f)));
    }
    const auto line = [&](double at, const ui::Color& ink, float width) {
        const float x = g.xOf(at) - (width - 1) / 2;
        if (x < b.x || x >= b.right()) return;
        strips_->beginRun();
        for (const float side : {x, x + width})
            strips_->pair(side, b.y + 6, b.bottom() - 6, ui::packRgba(ink));
        strips_->endRun();
    };
    const ui::Color ink = theme_->color("ink");
    for (const RollModel::Wave::Mark& mark : s_.wave->marks)
        line(mark.at, ink.withAlpha(mark.place.marker ? .8f : .4f), 1);
    if (s_.warp) line(s_.warp->at, theme_->color("focus"), 2);
    strips_->flush(frame);
}

const RollModel::Wave::Mark* Roll::markAt(ui::Point p) const {
    if (!s_.wave) return nullptr;
    const Geometry g{s_, bounds()};
    float nearest = 5;
    const RollModel::Wave::Mark* found = nullptr;
    // A marker is over the hit it came from, and later in the list.
    for (const RollModel::Wave::Mark& mark : s_.wave->marks)
        if (const float away = std::abs(g.xOf(mark.at) - p.x); away <= nearest) {
            nearest = away;
            found = &mark;
        }
    return found;
}

bool Roll::onWave(const ui::PointerEvent& e) {
    using T = ui::PointerEvent::Type;
    const double at = Geometry{s_, bounds()}.beatOf(e.pos.x);
    switch (e.type) {
        case T::Down:
            if (e.button == 3) {
                editor_.openWaveMenu(e.pos, at);
                return true;
            }
            s_.gestureVersion = editor_.beginGesture();  // which may load the clip anew
            if (const auto* mark = e.button == 1 ? markAt(e.pos) : nullptr) {
                s_.warp = {*mark, mark->at};
                press_.beat = at;
                if (root()) root()->capture(this);
                invalidate();
                return true;
            }
            return false;
        case T::Move: {
            if (!s_.warp) return false;
            const double to = s_.warp->mark.at + at - press_.beat;
            const auto [first, last] = s_.wave->passOf(s_.warp->mark.at, s_.itemLength);
            s_.warp->at = std::clamp((e.mods & ui::kAlt) ? to : s_.snapBeat(to), first, last);
            invalidate();
            return true;
        }
        case T::Up: {
            if (!s_.warp) return false;
            if (root()) root()->capture(nullptr);
            const RollState::Warp warp = *std::exchange(s_.warp, {});
            invalidate();
            if (warp.at != warp.mark.at) (void)editor_.moveWarp(warp.mark, warp.at);
            return true;
        }
        case T::Cancel:
            if (!s_.warp) return false;
            s_.warp.reset();
            invalidate();
            return true;
        default:
            return false;
    }
}

}  // namespace midi_editor_detail

Status MidiEditor::moveWarp(const RollModel::Wave::Mark& mark, double at) {
    const auto owner = midiOwner(app_.head(), state_.item);
    if (!owner || !owner->takeId || !state_.wave) return {};
    const model::ClipWindow& window = state_.wave->window;
    // On the edge of a pass it is still in the pass it was dragged in.
    const double from = window.contentAt(mark.at);
    const double to = window.looping && !window.begins ? from + at - mark.at : at;
    auto step = views::moveWarp(*owner->takeId, mark.place, to);
    return command(step.command, std::move(step.args), state_.gestureVersion, "Warp audio");
}

void MidiEditor::openWaveMenu(ui::Point at, double seconds) {
    const auto owner = midiOwner(app_.head(), state_.item);
    if (!owner || !owner->takeId || !state_.wave) return;
    std::vector<ui::MenuItem> items;
    items.push_back(
        {.label = "Add stretch marker here",
         .run =
             [this, take = *owner->takeId, to = state_.wave->window.contentAt(seconds)] {
                 (void)command("take.stretch.add",
                               json::Value::object({{"take", take.str()}, {"item_pos", to}}), {},
                               "Warp audio");
             },
         .enabled = seconds > 0 && seconds < state_.itemLength});
    if (audioEdits) {
        items.push_back(ui::MenuItem::divider());
        for (ui::MenuItem& each : audioEdits(owner->id)) items.push_back(std::move(each));
    }
    root_.openMenu("midi.wave.menu", std::move(items), ui::Rect{at.x, at.y, 0, 0});
}

}  // namespace supple::gui
