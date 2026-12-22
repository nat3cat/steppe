// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "music/music_harmonics.h"
#include <SDL3/SDL_keycode.h>
#include <limits>
#include "supple/ui/canvas.h"

namespace supple::gui::music_ui {
namespace {
using ui::Font;
using ui::Point;
using ui::Rect;
constexpr int kCenter = ui::kCenter | ui::kMiddle;
constexpr int kRight = ui::kRight | ui::kMiddle;
std::string amount(double level) {
    return std::isfinite(level) ? number(level, 6) : "Out of range";
}
double scale(double peak) {
    if (peak == 0) return .25;
    if (!std::isfinite(peak)) return std::numeric_limits<double>::max();
    if (peak >= 1.e6) return peak;
    const auto step = std::pow(10., std::floor(std::log10(peak))) * .25;
    return step > 0 ? std::min(1.e6, std::ceil(1.25 * peak / step) * step) : peak;
}
}  // namespace

HarmonicDrawing::HarmonicDrawing() : Node("music.trace.harmonics", ui::Role::Custom) {
    focusable = interactive = true;
    visible = false;
}
void HarmonicDrawing::begin(const Stage& stage) {
    index_ = 0;
    hover_ = -1;
    backup_.clear();
    original_ = levels_ = stage.levels;
    const double peak = *std::max_element(original_.begin(), original_.end());
    ceiling_ = scale(peak);
    writable_ = stage.weightList && peak <= 1.e6;
    hint.name = writable_ ? "← →    Choose harmonic     ↑ ↓    Change level     Shift    Fine     "
                            "0    Mute     Backspace    Restore"
                          : "← →    Read each harmonic    ·    Use the code to change these levels";
    invalidate();
}
Value HarmonicDrawing::changes() const {
    auto levels = Value::array();
    for (std::size_t i = 0; i < levels_.size(); ++i)
        if (levels_[i] != original_[i])
            levels.push_back(
                Value::object({{"harmonic", static_cast<int>(i) + 1}, {"level", levels_[i]}}));
    return levels;
}

std::string HarmonicDrawing::advice() const {
    if (ceiling_ > 1.e6) return "These levels are too large to draw. Change them in the code.";
    if (!writable_)
        return "Calculated in the score    ·    Edit the code or open the exported instrument";
    return "Drag across the bars. Release to hear the note.    D   Original    Space   Drawing";
}
void HarmonicDrawing::reset() {
    if (drawing() || !changed()) return;
    levels_ = original_;
    invalidate();
    if (onFinish) onFinish();
}
Rect HarmonicDrawing::plot() const {
    const auto b = bounds();
    return {b.x + 49, b.y + 38, std::max(1.f, b.w - 61), std::max(1.f, b.h - 63)};
}
int HarmonicDrawing::which(float x) const {
    const auto r = plot();
    const int n = static_cast<int>(levels_.size());
    return std::clamp(static_cast<int>(std::clamp((x - r.x) / r.w, 0.f, 1.f) * n), 0, n - 1);
}
std::string HarmonicDrawing::valueText() const {
    if (levels_.empty()) return {};
    const int i = hover_ >= 0 && !drawing() ? hover_ : index_;
    auto label = std::string("Harmonic ") + std::to_string(i + 1);
    if (i == 0) label += "    Fundamental";
    if (i == 1) label += "    Octave";
    label += "    ·    " + amount(original_[i]);
    if (original_[i] != levels_[i]) label += " → " + amount(levels_[i]);
    return label;
}

// Keep a simple decimal in a hand-written table when possible. In
// particular, an up/down pair should leave the exact old bytes alone.
double HarmonicDrawing::writtenLevel(int index, double level) const {
    if (level == 0) return 0;
    if (std::abs(level - original_[index]) <= ceiling_ * 1.e-9) return original_[index];
    double rounded = 0;
    return parse(number(level, 9), rounded) ? std::min(ceiling_, rounded) : level;
}

void HarmonicDrawing::set(double level) {
    if (!writable_ || levels_[index_] == level) return;
    levels_[index_] = writtenLevel(index_, level);
    invalidate();
    if (onFinish) onFinish();
}

void HarmonicDrawing::draw(Point p, bool sweep) {
    const int next = which(p.x);
    const auto r = plot();
    const double v =
        std::clamp(static_cast<double>(r.bottom() - p.y) / static_cast<double>(r.h), 0., 1.);
    const auto level = std::round(v * 1000) * .001 * ceiling_;
    // Two pointer reports can be several bars apart on a fast stroke.
    if (sweep && index_ != next) {
        const int step = next > index_ ? 1 : -1;
        for (int i = index_ + step; i != next; i += step)
            levels_[i] =
                writtenLevel(i, std::lerp(levels_[index_], level,
                                          static_cast<double>(i - index_) / (next - index_)));
    }
    index_ = next;
    levels_[next] = writtenLevel(next, level);
    invalidate();
}
void HarmonicDrawing::finish(bool cancel) {
    if (!drawing()) return;
    if (cancel) levels_.swap(backup_);
    backup_.clear();
    hover_ = -1;
    invalidate();
    if (!cancel && onFinish) onFinish();
}
void HarmonicDrawing::onHover(bool entered) {
    if (!entered && hover_ >= 0) {
        hover_ = -1;
        invalidate();
    }
}
ui::Cursor HarmonicDrawing::cursorAt(Point p) const {
    return writable_ && plot().contains(p) ? ui::Cursor::ResizeVertical : ui::Cursor::Arrow;
}

bool HarmonicDrawing::onPointer(const ui::PointerEvent& e) {
    using Type = ui::PointerEvent::Type;
    if (!visible || levels_.empty()) return false;
    const auto r = plot();
    if (drawing()) {
        if (e.type == Type::Move) draw(e.pos, true);
        if (e.type == Type::Cancel) finish(true);
        if (e.type == Type::Up) {
            draw(e.pos, true);
            finish(false);
        }
        return true;
    }
    if (e.type == Type::Move) {
        int at = r.contains(e.pos) ? which(e.pos.x) : -1;
        if (at != hover_) {
            hover_ = at;
            invalidate();
        }
    }
    if (e.type != Type::Down || e.pos.x < r.x || e.pos.x >= r.right() || e.pos.y < r.y)
        return false;
    index_ = which(e.pos.x);
    hover_ = -1;
    invalidate();
    // The numbers along the bottom select a bar without changing its height.
    if (!writable_ || e.pos.y > r.bottom() + 3) return true;
    if (e.button == 3) set(original_[index_]);
    if (e.button == 1) {
        backup_ = levels_;
        if (onStart) onStart();
        draw(e.pos, false);
    }
    return true;
}
bool HarmonicDrawing::onKey(const ui::KeyEvent& e) {
    if (!visible || levels_.empty()) return false;
    if (drawing()) {
        if (e.key == SDLK_ESCAPE) finish(true);
        return true;
    }
    if (e.mods && e.mods != ui::kShift) return false;
    const int last = static_cast<int>(levels_.size()) - 1;
    hover_ = -1;
    switch (e.key) {
        case SDLK_HOME:
            index_ = 0;
            break;
        case SDLK_END:
            index_ = last;
            break;
        case SDLK_LEFT:
            index_ = std::max(0, index_ - 1);
            break;
        case SDLK_RIGHT:
            index_ = std::min(last, index_ + 1);
            break;
        case SDLK_UP:
        case SDLK_DOWN: {
            const double step = ceiling_ / (e.mods ? 500 : 50);
            set(std::clamp(levels_[index_] + (e.key == SDLK_UP ? step : -step), 0., ceiling_));
            break;
        }
        case SDLK_0:
            set(0);
            break;
        case SDLK_BACKSPACE:
            set(original_[index_]);
            break;
        default:
            return false;
    }
    invalidate();
    return true;
}

void HarmonicDrawing::paint(ui::Canvas& c) {
    const auto b = bounds(), r = plot();
    if (b.empty() || levels_.empty()) return;
    const auto& theme = c.theme();
    const auto well = theme.color("field"), ink = theme.color("ink"),
               quiet = theme.color("ink-quiet"), accent = theme.color("accent"),
               original = theme.color("track-blue");
    c.save();
    c.clip(b);
    c.fillRound(b, theme.radius("s"), well);
    c.fillRect({b.x + 1, b.y + 1, b.w - 2, 25}, theme.color("deck"));
    c.fillRect({b.x + 1, b.y + 26, b.w - 2, 1}, theme.color("rule"));
    c.text({b.x + 12, b.y + 2, b.w - 142, 26}, valueText(), Font::UiBold, 12, ink);
    if (changed()) {
        c.fillRect({r.right() - 122, b.y + 13, 12, 2}, ink);
        c.text({r.right() - 106, b.y + 2, 50, 26}, "Original", Font::Ui, 11, quiet);
        c.fillRound({r.right() - 56, b.y + 10, 8, 9}, 1, accent);
        c.text({r.right() - 44, b.y + 2, 44, 26}, "Trial", Font::Ui, 11, accent);
    } else {
        c.text({r.right() - 125, b.y + 2, 125, 26}, writable_ ? "Written levels" : "Read only",
               Font::Ui, 11, quiet, kRight);
    }

    const auto y = [this, r](double level) {
        return r.bottom() -
               r.h * (std::isfinite(level) ? static_cast<float>(level / ceiling_) : 1.f);
    };
    int divisions = r.h < 130 ? 2 : 4;
    for (int i = 0; i <= divisions; ++i) {
        const auto v = ceiling_ * (static_cast<double>(i) / divisions);
        float line = y(v);
        c.line({r.x, line}, {r.right(), line}, ink.withAlpha(i == 0 ? .32f : .13f));
        c.text({b.x + 1, line - 9, 42, 18}, i == 0 ? "0" : number(v, 3), Font::Mono, 10, quiet,
               kRight);
    }
    const int n = static_cast<int>(levels_.size());
    const float step = r.w / n;
    const float w = std::min(64.f, step * .71f);
    // Keep room for two digits. The highlighted bar always has a number.
    const int stride = step >= 18 ? 1 : step >= 10 ? 2 : 4;
    const int active = hover_ >= 0 && !drawing() ? hover_ : index_;
    for (int i = 0; i < n; ++i) {
        const bool target = i == active;
        const bool moved = original_[i] != levels_[i];
        const auto tone = moved ? accent : original;
        const float x = r.x + (i + .5f) * step, top = y(levels_[i]);
        if (target) c.fillRound({x - step * .5f, r.y - 5, step, r.h + 26}, 3, tone.withAlpha(.14f));
        if (moved) {
            float old = y(original_[i]);
            c.fillRect({x - w * .5f, old, w, r.bottom() - old}, original.withAlpha(.25f));
        }
        if (top < r.bottom())
            c.fillRound({x - w * .5f, top, w, r.bottom() - top}, std::min(2.f, w * .25f),
                        tone.withAlpha(target || moved ? .98f : .78f));
        c.fillRect({x - w * .5f, top - 1, w, 2}, tone);
        if (moved)
            c.fillRect({x - w * .53f, y(original_[i]) - 1, w * 1.06f, 2}, ink.withAlpha(.86f));
        if (target) c.fillCircle({x, top}, 3, ink);
        const bool label = (i == 0 || (i + 1) % stride == 0) && (i == 0 || (i * step >= 16)) &&
                           std::abs(i - active) * step >= 16;
        if (target || label)
            c.text({x - 14, r.bottom() + 3, 28, 18}, std::to_string(i + 1), Font::Mono, 11,
                   target  ? ink
                   : moved ? accent
                           : quiet,
                   kCenter);
    }
    if (focused()) c.strokeRound(b.inset(.5f), 5, accent.withAlpha(.55f));
    c.restore();
}
}  // namespace supple::gui::music_ui
