// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include "supple/ui/design.h"

// All marks use the same optical centre and stroke. A local transformation
// keeps neighbouring glyphs on a common grid, independent of the DPI.
#include <nanovg.h>

#include <algorithm>
#include <cmath>
#include <initializer_list>

namespace supple::ui {

void drawIcon(Canvas& c, Icon icon, const Rect& target, Color ink, float size) {
    if (icon == Icon::None || target.empty()) return;
    size = std::min({size, target.w, target.h});
    if (size < 4) return;
    auto* vg = c.vg();
    c.save();
    nvgTranslate(vg, std::round(target.x + (target.w - size) / 2),
                 std::round(target.y + (target.h - size) / 2));
    nvgScale(vg, size / 20, size / 20);
    nvgLineCap(vg, NVG_ROUND);
    nvgLineJoin(vg, NVG_ROUND);
    const float w = std::max(1.65f, 21.f / size);
    const NVGcolor pigment = nvgRGBAf(ink.r, ink.g, ink.b, ink.a);
    nvgStrokeColor(vg, pigment);
    nvgStrokeWidth(vg, w);
    auto path = [&](std::initializer_list<Point> points) {
        nvgBeginPath(vg);
        auto it = points.begin();
        nvgMoveTo(vg, it->x, it->y);
        while (++it != points.end()) nvgLineTo(vg, it->x, it->y);
        nvgStroke(vg);
    };
    auto line = [&](float x1, float y1, float x2, float y2) { path({{x1, y1}, {x2, y2}}); };
    auto frame = [&](float x, float y, float a, float b, float r = 1.5f) {
        c.strokeRound({x, y, a, b}, r, ink, w);
    };
    auto dot = [&](float x, float y, float r = 1.55f) { c.fillCircle({x, y}, r, ink); };
    auto ring = [&](float x, float y, float r) { c.strokeCircle({x, y}, r, ink, w); };
    auto wave = [&] {
        for (int i = -2; i <= 2; ++i) {
            const float x = 10 + static_cast<float>(i) * 3.6f;
            const float h = i == 0 ? 7.5f : i == -1 ? 4.5f : i == 1 ? 5.5f : 1.75f;
            line(x, 10 - h, x, 10 + h);
        }
    };
    switch (icon) {
        case Icon::None:
            break;
        case Icon::Mark:
            // A small rising bank of blades, leaning together in the wind.
            for (int i = 0; i < 4; ++i) {
                const float x = 0.5f + 4.1f * static_cast<float>(i);
                const float h = 6 + 3.25f * static_cast<float>(i);
                c.fillPath(
                    {{x, 17.5f}, {x + 3.15f, 17.5f}, {x + 6, 17.5f - h}, {x + 2.45f, 20.4f - h}},
                    ink);
            }
            break;
        case Icon::Mono:
            c.strokeCircle({7, 10}, 4.9f, ink, 1.5f);
            c.strokeCircle({13, 10}, 4.9f, ink, 1.5f);
            break;
        case Icon::Polarity:
            c.strokeCircle({10, 10}, 5.8f, ink, 1.6f);
            line(4, 17, 16, 3);
            break;
        case Icon::Menu:
            for (float y : {5, 10, 15}) line(3, y, 17, y);
            break;
        case Icon::Close:
            line(5, 5, 15, 15);
            line(15, 5, 5, 15);
            break;
        case Icon::Check:
            path({{3, 10}, {8, 15}, {17, 5}});
            break;
        case Icon::Plus:
            line(3, 10, 17, 10);
            line(10, 3, 10, 17);
            break;
        case Icon::Minus:
            line(3, 10, 17, 10);
            break;
        case Icon::Previous:
            path({{12.5f, 4}, {6.5f, 10}, {12.5f, 16}});
            break;
        case Icon::Next:
            path({{7.5f, 4}, {13.5f, 10}, {7.5f, 16}});
            break;
        case Icon::Up:
            path({{4, 13}, {10, 7}, {16, 13}});
            break;
        case Icon::Down:
            path({{4, 7}, {10, 13}, {16, 7}});
            break;
        case Icon::More:
            for (float x : {4, 10, 16}) dot(x, 10);
            break;
        case Icon::Redo:
        case Icon::Undo:
            if (icon == Icon::Redo) {
                nvgTranslate(vg, 20, 0);
                nvgScale(vg, -1, 1);
            }
            path({{7, 3}, {2.5f, 7.5f}, {7, 12}});
            nvgBeginPath(vg);
            nvgMoveTo(vg, 3, 7.5f);
            nvgLineTo(vg, 11, 7.5f);
            nvgBezierTo(vg, 15, 7.5f, 17, 10, 17, 13.5f);
            nvgLineTo(vg, 17, 16);
            nvgStroke(vg);
            break;
        case Icon::ZoomIn:
        case Icon::ZoomOut:
        case Icon::Search:
            ring(8.5f, 8.5f, 6);
            line(13, 13, 17.5f, 17.5f);
            if (icon != Icon::Search) line(6, 8.5f, 11, 8.5f);
            if (icon == Icon::ZoomIn) line(8.5f, 6, 8.5f, 11);
            break;
        case Icon::Shortcuts:
            frame(0.5f, 3, 19, 14, 3);
            for (float x : {5, 8, 11, 14}) {
                dot(x, 7, 0.8f);
                dot(x + 0.5f, 10, 0.8f);
            }
            line(7, 13, 13, 13);
            break;
        case Icon::Sidebar:
            frame(1, 2, 18, 16, 3);
            line(12.5f, 4, 12.5f, 16);
            break;
        case Icon::Theme:
            ring(10, 10, 7.5f);
            nvgBeginPath(vg);
            nvgArc(vg, 10, 10, 7, -1.57f, 1.57f, NVG_CW);
            nvgClosePath(vg);
            nvgFillColor(vg, pigment);
            nvgFill(vg);
            break;
        case Icon::Settings:
            for (int i = 0; i < 3; ++i) {
                const float y = 4 + static_cast<float>(i) * 6;
                const float at = i == 1 ? 7 : 13;
                line(2, y, at - 2, y);
                line(at + 2, y, 18, y);
                ring(at, y, 1.9f);
            }
            break;
        case Icon::Inspector:
            ring(10, 10, 7.5f);
            dot(10, 6.5f, 1.1f);
            line(10, 10, 10, 14);
            break;
        case Icon::Clock:
        case Icon::History:
            if (icon == Icon::History) {
                path({{2, 3}, {2, 8}, {6.5f, 8}});
                c.strokeArc({10, 10}, 7.25f, 3.65f, 9.15f, ink, w);
            } else
                ring(10, 10, 7.5f);
            line(10, 6, 10, 10);
            line(10, 10, 13, 12);
            break;
        case Icon::Folder:
            path({{2, 16}, {2, 4}, {8, 4}, {10, 6}, {18, 6}, {18, 16}, {2, 16}});
            line(2, 9, 18, 9);
            break;
        case Icon::File:
            path({{4, 18}, {4, 2}, {12, 2}, {16, 6}, {16, 18}, {4, 18}});
            path({{11, 2}, {11, 7}, {16, 7}});
            break;
        case Icon::Save:
            path({{2.5f, 17.5f},
                  {2.5f, 2.5f},
                  {14, 2.5f},
                  {17.5f, 6},
                  {17.5f, 17.5f},
                  {2.5f, 17.5f}});
            frame(5, 10, 10, 8, 1);
            line(7, 6, 11, 6);
            break;
        case Icon::Import:
        case Icon::Export:
            path({{2.5f, 12.5f}, {2.5f, 17}, {17.5f, 17}, {17.5f, 12.5f}});
            line(10, 2.5f, 10, 12);
            if (icon == Icon::Export)
                path({{6, 6.5f}, {10, 2.5f}, {14, 6.5f}});
            else
                path({{6, 8}, {10, 12}, {14, 8}});
            break;
        case Icon::Trash:
            path({{4, 6}, {5.5f, 17.5f}, {14.5f, 17.5f}, {16, 6}});
            line(2.5f, 5, 17.5f, 5);
            line(8, 2, 12, 2);
            line(8, 9, 8.5f, 14);
            line(12, 9, 11.5f, 14);
            break;
        case Icon::Edit:
            path({{3, 17}, {4, 12}, {14.5f, 1.5f}, {18.5f, 5.5f}, {8, 16}, {3, 17}});
            line(12, 4, 16, 8);
            break;
        case Icon::Freeze:
            line(10, 1.5f, 10, 18.5f);
            line(2.5f, 5.5f, 17.5f, 14.5f);
            line(2.5f, 14.5f, 17.5f, 5.5f);
            path({{7, 3.5f}, {10, 6}, {13, 3.5f}});
            path({{7, 16.5f}, {10, 14}, {13, 16.5f}});
            path({{3, 9}, {6.4f, 8}, {5.5f, 4}});
            path({{17, 11}, {13.6f, 12}, {14.5f, 16}});
            break;
        case Icon::Layers:
            path({{1.5f, 6}, {10, 2}, {18.5f, 6}, {10, 10}, {1.5f, 6}});
            path({{2, 10}, {10, 14}, {18, 10}});
            path({{2, 14}, {10, 18}, {18, 14}});
            break;
        case Icon::Paste:
            path({{6, 4}, {3, 4}, {3, 18}, {17, 18}, {17, 4}, {14, 4}});
            frame(6, 1.7f, 8, 4.3f);
            line(7, 10, 13, 10);
            line(7, 14, 11, 14);
            break;
        case Icon::Mouse:
            frame(4, 1.5f, 12, 17, 6);
            line(10, 5, 10, 8);
            break;
        case Icon::Group:
            frame(2, 2, 6, 5);
            frame(12, 13, 6, 5);
            frame(2, 13, 6, 5);
            path({{5, 7}, {5, 10}, {15, 10}, {15, 13}});
            line(5, 10, 5, 13);
            break;
        case Icon::Merge:
            path({{2, 4}, {6, 4}, {11, 10}, {17, 10}});
            path({{2, 16}, {6, 16}, {11, 10}});
            path({{14, 6.5f}, {17.5f, 10}, {14, 13.5f}});
            break;
        case Icon::End:
            line(16, 3, 16, 17);
            c.fillPath({{4, 3}, {13.5f, 10}, {4, 17}}, ink);
            break;
        case Icon::Copy:
            frame(6, 6, 13, 13, 3);
            path({{2, 13}, {2, 2}, {13, 2}});
            break;
        case Icon::Refresh:
        case Icon::Sync:
            c.strokeArc({10, 10}, 7, 3.3f, 5.8f, ink, w);
            c.strokeArc({10, 10}, 7, 0.16f, 2.7f, ink, w);
            path({{17, 2}, {17, 7}, {12, 7}});
            path({{3, 18}, {3, 13}, {8, 13}});
            break;
        case Icon::Warning:
            path({{10, 2}, {19, 17}, {1, 17}, {10, 2}});
            line(10, 8, 10, 11);
            dot(10, 14, 0.9f);
            break;
        case Icon::Lock:
            frame(3, 8, 14, 11, 2);
            c.strokeArc({10, 7.5f}, 4, 3.14f, 6.29f, ink, w);
            dot(10, 13, 1.3f);
            break;
        case Icon::Track:
            for (float y : {4, 10, 16}) {
                dot(3, y, 1.35f);
                line(7, y, 17, y);
            }
            break;
        case Icon::Audio:
            wave();
            break;
        case Icon::Midi:
            c.fillRound({2, 13, 6, 3}, 1, ink);
            c.fillRound({8, 9, 5, 3}, 1, ink);
            c.fillRound({10, 4, 8, 3}, 1, ink);
            c.fillRound({14, 13, 4, 3}, 1, ink);
            break;
        case Icon::Notes:
            path({{6, 14}, {6, 5}, {16, 3}, {16, 12}});
            line(6, 8, 16, 6);
            dot(4, 14.5f, 2.6f);
            dot(14, 12.5f, 2.6f);
            break;
        case Icon::Piano:
        case Icon::Chords:
            frame(1, 3, 18, 14, 2);
            line(7, 4, 7, 16);
            line(13, 4, 13, 16);
            c.fillRect({5.25f, 4, 3.5f, 7}, ink);
            c.fillRect({11.25f, 4, 3.5f, 7}, ink);
            break;
        case Icon::Cable:
            path({{3, 5}, {3, 10}, {17, 10}, {17, 15}});
            ring(3, 3, 2);
            ring(17, 17, 2);
            break;
        case Icon::Automation:
            line(4, 13, 8, 7);
            line(12, 7, 16, 13);
            dot(3, 14, 2);
            ring(10, 5, 2);
            dot(17, 14, 2);
            break;
        case Icon::Mixer:
            for (int i = 0; i < 3; ++i) {
                const float x = 4 + static_cast<float>(i) * 6;
                const float at = i == 1 ? 13 : i == 2 ? 6 : 8;
                line(x, 2, x, at - 2);
                line(x, at + 2, x, 18);
                c.fillRound({x - 2.25f, at - 1.5f, 4.5f, 3}, 1, ink);
            }
            break;
        case Icon::Effects:
            path({{12, 1.5f}, {4, 11}, {9, 11}, {8, 18.5f}, {16, 8.5f}, {11, 8.5f}, {12, 1.5f}});
            break;
        case Icon::Routing:
            path({{3, 5}, {10, 5}, {10, 15}, {17, 15}});
            path({{3, 15}, {7, 15}});
            path({{13, 5}, {17, 5}});
            dot(3, 5, 2.2f);
            dot(17, 15, 2.2f);
            dot(3, 15);
            dot(17, 5);
            break;
        case Icon::Rack:
            for (float y : {2, 11}) {
                frame(1, y, 18, 7, 2);
                line(5, y + 3.5f, 9, y + 3.5f);
                dot(15, y + 3.5f, 1.1f);
            }
            break;
        case Icon::Grid:
        case Icon::Launcher:
            for (float x : {2, 11})
                for (float y : {2, 11}) {
                    if (icon == Icon::Launcher && x == 2 && y == 11)
                        c.fillRound({x, y, 7, 7}, 1.4f, ink);
                    else
                        frame(x, y, 7, 7);
                }
            break;
        case Icon::Arrange:
            c.fillRound({2, 3, 11, 3}, 1, ink);
            c.fillRound({6, 8.5f, 12, 3}, 1, ink);
            c.fillRound({2, 14, 8, 3}, 1, ink);
            break;
        case Icon::Browser:
            frame(1, 2, 18, 16, 2);
            line(3, 7, 17, 7);
            line(7, 7, 7, 16);
            break;
        case Icon::Code:
            path({{6, 5}, {1, 10}, {6, 15}});
            path({{14, 5}, {19, 10}, {14, 15}});
            line(12, 2, 8, 18);
            break;
        case Icon::Branch:
            ring(5, 4, 2);
            line(5, 6, 5, 14);
            ring(5, 16, 2);
            path({{5, 12}, {15, 9}, {15, 6}});
            ring(15, 4, 2);
            break;
        case Icon::Listen:
            c.strokeArc({10, 11}, 7, 3.14f, 6.29f, ink, w);
            frame(2, 10, 5, 8, 2);
            frame(13, 10, 5, 8, 2);
            break;
        case Icon::Power:
            c.strokeArc({10, 10.5f}, 7, -0.92f, 4.05f, ink, w);
            line(10, 2, 10, 10);
            break;
        case Icon::Start:
            line(4, 3, 4, 17);
            c.fillPath({{16, 3}, {6.5f, 10}, {16, 17}}, ink);
            break;
        case Icon::Play:
            c.fillPath({{5, 2.5f}, {17.5f, 10}, {5, 17.5f}}, ink);
            break;
        case Icon::Stop:
            c.fillRound({3.5f, 3.5f, 13, 13}, 2, ink);
            break;
        case Icon::Record:
            dot(10, 10, 6.5f);
            break;
        case Icon::Loop:
            path({{2.5f, 10}, {2.5f, 7}, {4.5f, 5}, {16, 5}, {13, 2}});
            line(16, 5, 13, 8);
            path({{17.5f, 10}, {17.5f, 13}, {15.5f, 15}, {4, 15}, {7, 18}});
            line(4, 15, 7, 12);
            break;
        case Icon::Punch:
            path({{6, 3}, {2.5f, 3}, {2.5f, 17}, {6, 17}});
            path({{14, 3}, {17.5f, 3}, {17.5f, 17}, {14, 17}});
            dot(10, 10, 3.6f);
            break;
        case Icon::Click:
            path({{8, 2.5f}, {12, 2.5f}, {16.5f, 17.5f}, {3.5f, 17.5f}, {8, 2.5f}});
            line(9, 14, 16.5f, 5);
            line(6, 14, 14, 14);
            dot(14, 8, 1.55f);
            break;
        case Icon::Count:
            path({{2, 10}, {14, 10}, {10, 6}});
            line(14, 10, 10, 14);
            line(17, 3, 17, 17);
            break;
        case Icon::Follow:
            frame(1, 4, 14, 12);
            line(9, 2, 9, 18);
            path({{16, 7}, {19, 10}, {16, 13}});
            break;
        case Icon::Magnet:
            path({{3, 3},
                  {3, 12},
                  {6, 17},
                  {14, 17},
                  {17, 12},
                  {17, 3},
                  {12, 3},
                  {12, 11},
                  {8, 11},
                  {8, 3},
                  {3, 3}});
            line(3, 7, 8, 7);
            line(12, 7, 17, 7);
            break;
        case Icon::Split:
            ring(5, 5, 2.6f);
            ring(5, 15, 2.6f);
            line(7, 7, 17, 16);
            line(7, 13, 17, 4);
            break;
        case Icon::Pin:
            path({{5, 3}, {15, 3}, {13, 6}, {13, 10}, {16, 13}, {4, 13}, {7, 10}, {7, 6}, {5, 3}});
            line(10, 13, 10, 18);
            break;
        case Icon::Favorite:
            path({{10, 2},
                  {12.5f, 7},
                  {18, 8},
                  {14, 12},
                  {15, 17.5f},
                  {10, 15},
                  {5, 17.5f},
                  {6, 12},
                  {2, 8},
                  {7.5f, 7},
                  {10, 2}});
            break;
        case Icon::Filter:
            path({{2, 3}, {18, 3}, {12, 10}, {12, 16}, {8, 18}, {8, 10}, {2, 3}});
            break;
        case Icon::Expand:
            path({{2, 8}, {2, 3}, {7, 3}});
            path({{13, 3}, {18, 3}, {18, 8}});
            path({{2, 12}, {2, 17}, {7, 17}});
            path({{13, 17}, {18, 17}, {18, 12}});
            break;
        case Icon::Collapse:
            path({{2, 7}, {7, 7}, {7, 2}});
            path({{13, 2}, {13, 7}, {18, 7}});
            path({{2, 13}, {7, 13}, {7, 18}});
            path({{13, 18}, {13, 13}, {18, 13}});
            break;
    }
    c.restore();
}

Icon actionIcon(std::string_view id) {
    struct Entry {
        std::string_view action;
        Icon icon;
    };
    static constexpr Entry entries[] = {{"ui.file.recover", Icon::History},
                                        {"ui.file.save_history", Icon::Branch},
                                        {"ui.quit", Icon::Power},
                                        {"ui.file.template.load", Icon::Layers},
                                        {"ui.file.template.save", Icon::Save},
                                        {"ui.render.mix", Icon::Audio},
                                        {"ui.screenset.save", Icon::Save},
                                        {"ui.screenset.load", Icon::Folder},
                                        {"ui.screenset.delete", Icon::Trash},
                                        {"ui.music.instruments", Icon::Piano},
                                        {"ui.music.open_instrument", Icon::Folder},
                                        {"ui.music.new", Icon::Code},
                                        {"ui.music.edit", Icon::Code},
                                        {"ui.music.resume", Icon::Code},
                                        {"ui.mouse", Icon::Mouse},
                                        {"ui.help.crash_reports", Icon::Warning},
                                        {"ui.help.skill", Icon::Import},
                                        {"ui.help.skill_link", Icon::Copy},
                                        {"ui.help.mcp", Icon::Cable},
                                        {"ui.help.agent", Icon::Code},
                                        {"transport.seek:end", Icon::End},
                                        {"track.add:buss", Icon::Group},
                                        {"track.add:master", Icon::Mixer},
                                        {"ui.track.template.load", Icon::Layers},
                                        {"ui.track.template.save", Icon::Save},
                                        {"ui.item.cut", Icon::Split},
                                        {"ui.item.copy", Icon::Copy},
                                        {"ui.item.paste", Icon::Paste},
                                        {"ui.item.duplicate", Icon::Layers},
                                        {"edit.delete", Icon::Trash},
                                        {"ui.item.consolidate", Icon::Merge},
                                        {"ui.item.heal", Icon::Merge},
                                        {"item.split:playhead", Icon::Split},
                                        {"history.undo", Icon::Undo},
                                        {"history.redo", Icon::Redo},
                                        {"ui.actions", Icon::Search},
                                        {"ui.file.new", Icon::File},
                                        {"ui.file.open", Icon::Folder},
                                        {"ui.file.save", Icon::Save},
                                        {"ui.file.save_as", Icon::Copy},
                                        {"ui.file.import", Icon::Import},
                                        {"ui.render", Icon::Export},
                                        {"ui.preferences", Icon::Settings},
                                        {"ui.audio.device", Icon::Audio},
                                        {"ui.mixer", Icon::Mixer},
                                        {"ui.rack", Icon::Rack},
                                        {"ui.view.chords", Icon::Chords},
                                        {"ui.clips", Icon::Launcher},
                                        {"ui.routing", Icon::Routing},
                                        {"ui.history", Icon::History},
                                        {"ui.inspector", Icon::Inspector},
                                        {"ui.browser", Icon::Browser},
                                        {"ui.sidebar", Icon::Sidebar},
                                        {"ui.music.scores", Icon::Code},
                                        {"ui.theme", Icon::Theme},
                                        {"ui.sync.settings", Icon::Sync},
                                        {"transport.toggle", Icon::Play},
                                        {"transport.record", Icon::Record},
                                        {"transport.loop.toggle", Icon::Loop},
                                        {"transport.seek:start", Icon::Start},
                                        {"track.add:channel", Icon::Plus},
                                        {"ui.midi.edit", Icon::Piano},
                                        {"ui.fx.chain", Icon::Effects},
                                        {"ui.project.timecode", Icon::Clock}};
    for (const auto& item : entries)
        if (item.action == id) return item.icon;
    return Icon::None;
}

}  // namespace supple::ui
