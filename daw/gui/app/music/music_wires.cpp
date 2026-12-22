// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio

#include "music/music_signals.h"

#include <SDL3/SDL_keycode.h>
#include <algorithm>
#include <cmath>

namespace supple::gui::music_ui {
namespace {
using ui::Font;
using ui::Point;
using ui::Rect;
constexpr int right = ui::kMiddle | ui::kRight, centre = ui::kMiddle | ui::kCenter;

struct Column {
    Rect box;
    int start, count, capacity, first, shown;
    float height;
    Column(Rect area, int begin, int total, int offset) : box(area), start(begin), count(total) {
        capacity = std::max(1, static_cast<int>((box.h - 20) / 36));
        first = std::clamp(offset, 0, std::max(0, count - capacity));
        shown = std::min(capacity, count);
        height = std::clamp((box.h - 20) / std::max(1, shown), 1.f, 68.f);
    }
    Rect tile(int i) const {
        return {box.x, box.y + 20 + (box.h - 20 - height * shown) * .5f + height * i, box.w,
                height - 4};
    }
    int index(int i) const { return start + first + i; }
};

Column column(const Stage& s, Rect b, int side, int offset) {
    const int n = static_cast<int>(s.incoming.size());
    const float width = std::round(.32f * b.w);
    const float x = side ? b.right() - width : b.x;
    return {{x + 8, b.y + 2, width - 16, b.h - 4},
            side ? n : 0,
            side ? static_cast<int>(s.outgoing.size()) : n,
            offset};
}

void cable(ui::Canvas& c, Point a, Point z, ui::Color colour, bool active) {
    std::vector<Point> path;
    path.reserve(13);
    for (int i = 0; i <= 12; ++i) {
        const float t = i / 12.f;
        path.push_back({std::lerp(a.x, z.x, t), std::lerp(a.y, z.y, t * t * (3 - 2 * t))});
    }
    c.strokePath(path, c.theme().color("ground"), active ? 4.8f : 3.8f);
    c.strokePath(path, colour, active ? 2.4f : 1.7f);
    for (const auto p : {a, z}) {
        c.fillCircle(p, active ? 4.4f : 3.6f, colour);
        c.fillCircle(p, active ? 2.2f : 1.6f, c.theme().color("field"));
    }
}

void tile(ui::Canvas& c, const Wire& w, Rect box, ui::Color colour, bool active) {
    const auto& t = c.theme();
    const auto ink = t.color("ink"), quiet = t.color("ink-quiet");
    const auto radius = t.radius("s");
    c.fillRound(box, radius, t.color("raised"));
    if (active) c.fillRound(box, radius, colour.withAlpha(.12f));
    c.strokeRound(box.inset(.5f), radius, active ? colour : t.color("key-edge"),
                  active ? 1.5f : 1.f);
    const bool tall = box.h >= 50;
    const float top = box.y + (box.h - (tall ? 47 : 30)) * .5f;
    const float w1 = box.w - 17;
    const auto line = w.line ? "L" + std::to_string(w.line) : "";
    const auto name = w.name;
    const auto label = w.reading.empty() ? name : w.port;
    const auto value = w.reading.empty() ? line : w.reading;
    const float reserve =
        value.empty() ? 0.f : std::min(w1 * .56f, c.textWidth(value, Font::Ui, 11) + 6);
    c.text({box.x + 8, top, w1 - reserve, 15}, label, Font::UiBold, 12, active ? colour : ink);
    c.text({box.x + 8 + w1 - reserve, top, reserve, 15}, value, Font::Ui, 11, ink, right);
    auto place = w.reading.empty() ? w.port : name + (line.empty() ? "" : "   " + line);
    const bool knobs = !w.knobs.empty();
    if (tall || !knobs) c.text({box.x + 8, top + 15, w1, 15}, place, Font::Ui, 11, quiet);
    if (knobs) {
        const float y = top + (tall ? 31 : 15);
        c.fillCircle({box.x + 10, y + 7.5f}, 2.5f, t.color("track-violet"));
        c.text({box.x + 16, y, w1 - 8, 15}, w.knobs, Font::Ui, 11, ink);
    }
}

}  // namespace

const Wire* WireView::wire(const Stage& s, int index) {
    if (index < 0) return nullptr;
    const auto i = static_cast<std::size_t>(index);
    if (i < s.incoming.size()) return &s.incoming[i];
    const auto j = i - s.incoming.size();
    return j < s.outgoing.size() ? &s.outgoing[j] : nullptr;
}

void WireView::paint(ui::Canvas& c, Rect b, const Stage& s, double at, double duration, double head,
                     bool close, bool pending) {
    const auto& t = c.theme();
    const auto ink = t.color("ink"), quiet = t.color("ink-quiet"), accent = t.color("accent");
    const float w = std::round(.28f * b.w), h = std::min(172.f, b.h - 22);
    const auto box = Rect{b.x + (b.w - w) * .5f, b.y + (b.h - h) * .5f, w, h};
    const float radius = t.radius("m");
    c.fillRound(box.inset(-4), radius + 4, accent.withAlpha(.085f));
    c.fillRound(box, radius, t.color("raised"));
    c.strokeRound(box, radius, accent, 1.2f);
    const auto line = s.line ? "L" + std::to_string(s.line) : "";
    c.text({box.x + 10, box.y + 4, w - 58, 22}, s.name, Font::UiBold, 13, accent);
    c.text({box.right() - 49, box.y + 4, 40, 22}, line, Font::Mono, 11, quiet, right);
    const auto wave = Rect{box.x + 10, box.y + 28, box.w - 20, h - 72};
    c.fillRound(wave, t.radius("s"), t.color("field"));
    for (int i = 1; i < 8; ++i) {
        const float px = std::floor(wave.x + wave.w * static_cast<float>(i) / 8);
        c.fillRect({px, wave.y, 1, wave.h}, t.color("grid-beat"));
    }
    c.line({wave.x, wave.y + wave.h * .5f}, {wave.right(), wave.y + wave.h * .5f}, t.color("rule"));
    drawWave(c, s, wave, accent, close);
    if (head >= 0 && head <= 1) {
        const auto x = wave.x + static_cast<float>(head) * wave.w;
        c.line({x, wave.y}, {x, wave.bottom()}, t.color("playing"));
    }
    const auto range = (close ? "Window  " : "Note  ") + timeLabel(duration);
    c.text({wave.x, wave.bottom() + 2, wave.w, 16}, range, Font::Ui, 11, quiet, centre);
    const auto context = s.sound ? "Peak " + db(s.peak) + " dB"
                                 : reading(s.value) + (s.unit.empty() ? "" : " " + s.unit);
    c.text({wave.x, wave.bottom() + 18, wave.w, 20}, pending ? "Measuring…" : context, Font::Ui, 12,
           ink, centre);

    for (int side : {0, 1}) {
        const auto col = column(s, b, side, offset[side]);
        const auto title = side ? std::string("Feeds") : "At " + timeLabel(at);
        const auto header = c.textWidth(title, Font::UiBold, 11) + 9;
        c.text({col.box.x + 4, col.box.y, header - 4, 18}, title, Font::UiBold, 11, quiet);
        if (col.count > col.shown) {
            const auto count = std::to_string(col.first + 1) + "–" +
                               std::to_string(col.first + col.shown) + " / " +
                               std::to_string(col.count);
            c.text({col.box.x + header, col.box.y, col.box.w - header - 4, 18}, count, Font::Ui, 11,
                   quiet, right);
        }
        if (!col.shown) {
            const auto y = b.y + b.h * .5f;
            if (side && s.output) {
                const auto output = t.color("track-teal");
                const auto x = col.box.x + 16;
                cable(c, {box.right(), y}, {x, y}, output, false);
                c.text({x + 9, y - 14, col.box.w - 26, 28}, "Output", Font::UiBold, 12, ink);
            } else {
                c.text({col.box.x, y - 11, col.box.w, 22}, side ? "No further uses" : "Source",
                       Font::Ui, 12, quiet, centre);
            }
            continue;
        }
        for (int i = 0; i < col.shown; ++i) {
            const auto index = col.index(i);
            const auto* link = wire(s, index);
            const auto button = col.tile(i);
            const bool active = index == highlighted();
            const auto colour =
                active ? accent
                       : t.color((side ? !s.sound : link->control) ? "track-violet" : "track-teal");
            const auto y = box.y + box.h * (i + 1) / (col.shown + 1);
            const auto end = Point{side ? box.right() : box.x, y};
            const auto socket = Point{side ? button.x : button.right(), button.y + button.h * .5f};
            tile(c, *link, button, colour, active);
            cable(c, socket, end, colour, active);
        }
    }
}

int WireView::hit(const Stage& s, Rect b, Point pt) const {
    for (int side : {0, 1}) {
        const auto col = column(s, b, side, offset[side]);
        for (int i = 0; i < col.shown; ++i)
            if (col.tile(i).contains(pt)) return col.index(i);
    }
    return -1;
}

void WireView::scroll(const Stage& s, Rect b, Point pt, float distance) {
    if (!distance) return;
    const int side = pt.x >= b.x + b.w * .5f;
    const auto col = column(s, b, side, offset[side]);
    offset[side] =
        std::clamp(col.first + (distance < 0 ? 1 : -1), 0, std::max(0, col.count - col.shown));
    picked = -1;
    hover = hit(s, b, pt);
}

bool WireView::navigate(const Stage& s, Rect b, int key) {
    int side = picked >= 0 ? picked >= static_cast<int>(s.incoming.size()) : s.incoming.empty();
    if (key == SDLK_RIGHT) side = 1;
    if (key == SDLK_LEFT) side = 0;
    const auto col = column(s, b, side, offset[side]);
    int index = picked - col.start;
    if (index < 0 || index >= col.count) index = -1;
    switch (key) {
        case SDLK_LEFT:
        case SDLK_RIGHT:
            index = col.first;
            break;
        case SDLK_UP:
            index = index < 0 ? col.first + col.shown - 1 : index - 1;
            break;
        case SDLK_DOWN:
            index = index < 0 ? col.first : index + 1;
            break;
        case SDLK_HOME:
            index = 0;
            break;
        case SDLK_END:
            index = col.count - 1;
            break;
        case SDLK_PAGEUP:
            index -= col.capacity;
            break;
        case SDLK_PAGEDOWN:
            index += col.capacity;
            break;
        default:
            return false;
    }
    hover = -1;
    if (col.count > 0) {
        index = std::clamp(index, 0, col.count - 1);
        picked = index + col.start;
        offset[side] = std::clamp(col.first, index - col.shown + 1, index);
    } else
        picked = -1;
    return true;
}

}  // namespace supple::gui::music_ui
