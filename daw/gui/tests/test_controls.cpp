// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Faders, knobs, meters, buttons, labels and form controls.
#include <SDL3/SDL.h>
#include <doctest/doctest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "gui_fixture.h"
#include "image_checks.h"
#include "supple/ui/controls.h"
#include "supple/ui/edge_scroll.h"
#include "supple/ui/forms.h"
#include "supple/ui/list.h"
#include "supple/ui/popup.h"
#include "supple/ui/root.h"
#include "supple/ui/scroll_view.h"
#include "supple/ui/text_area.h"
#include "supple/ui/text_field.h"
#include "supple/ui/widgets.h"
#include "ui_fixture.h"

using namespace supple;
using namespace supple::ui;
using namespace supple::gui::test::toolkit;

TEST_CASE("a label sizes to its text; a button sizes to its label plus padding") {
    REQUIRE_GL();
    Root root(*fixture().window, fixture().fonts, Theme::dark());
    auto content = std::make_unique<Node>("root");
    content->layout.dir = Layout::Dir::Row;
    auto& label = content->emplace<Label>("label", "Tempo");
    auto& button = content->emplace<Button>("button", "Render…");
    root.setContent(std::move(content));
    root.frame(false);
    CHECK(label.bounds().w > 20);
    CHECK(label.bounds().w < 80);
    CHECK(button.bounds().w > label.bounds().w);
    CHECK(button.bounds().h == 28);
    label.setText("A much longer tempo label");
    root.frame(false);
    CHECK(label.bounds().w > 120);  // content size follows the text
}

TEST_CASE("a button's mark sits after its text, in its own colour, and widens it") {
    REQUIRE_GL();
    Root root(*fixture().window, fixture().fonts, Theme::dark());
    auto content = std::make_unique<Node>("root");
    content->layout.dir = Layout::Dir::Row;
    auto& plain = content->emplace<Button>("plain", "fx");
    auto& marked = content->emplace<Button>("marked", "fx");
    marked.setMark("~", "signal-cv");
    root.setContent(std::move(content));
    root.frame(false);
    CHECK(marked.bounds().w > plain.bounds().w);
    CHECK(marked.valueText() == "fx");  // the mark is not the text
    CHECK(marked.mark() == "~");
    // The mark's colour is drawn: some pixel of the button is signal-cv's.
    const gui::Image img = root.readBack();
    const float ratio = static_cast<float>(img.width) / fixture().window->width();
    const Color cv = Theme::dark().color("signal-cv");
    // signal-cv is the only violet here; the mark's thin strokes blend into
    // the ground, so its hue is what is looked for, not its exact value.
    (void)cv;
    auto near = [&](float x, float y) {
        const std::size_t i =
            (static_cast<std::size_t>(y * ratio) * static_cast<std::size_t>(img.width) +
             static_cast<std::size_t>(x * ratio)) *
            4;
        const int r = img.rgba[i], g = img.rgba[i + 1], b = img.rgba[i + 2];
        return b - g > 25 && r - g > 10;
    };
    auto hasCv = [&](const Rect& b) {
        for (float y = b.y; y < b.bottom(); y += 0.5f)
            for (float x = b.x; x < b.right(); x += 0.5f)
                if (near(x, y)) return true;
        return false;
    };
    CHECK(hasCv(marked.bounds()));
    CHECK_FALSE(hasCv(plain.bounds()));
    marked.setMark("");
    root.frame(false);
    CHECK(marked.bounds().w == plain.bounds().w);
}

TEST_CASE("a label's mark follows its text, and a long text elides before it") {
    REQUIRE_GL();
    Root root(*fixture().window, fixture().fonts, Theme::dark());
    auto content = std::make_unique<Node>("root");
    content->layout.dir = Layout::Dir::Column;
    auto& shortName = content->emplace<Label>("short", "Gain", Font::Ui, "small");
    auto& longName = content->emplace<Label>("long", "Hickory on the vocal bus, the long way round",
                                             Font::Ui, "small");
    for (Label* l : {&shortName, &longName}) {
        l->layout.width = SizeRule::fixed(110);
        l->setMark("~", "signal-cv");
    }
    root.setContent(std::move(content));
    root.frame(false);
    CHECK(longName.valueText() == "Hickory on the vocal bus, the long way round");
    CHECK(longName.mark() == "~");
    CHECK(longName.markColor() == "signal-cv");
    gui::Image img = root.readBack();
    const float ratio = static_cast<float>(img.width) / fixture().window->width();
    auto pixel = [&](float x, float y) {
        const std::size_t i =
            (static_cast<std::size_t>(y * ratio) * static_cast<std::size_t>(img.width) +
             static_cast<std::size_t>(x * ratio)) *
            4;
        return std::array<int, 3>{img.rgba[i], img.rgba[i + 1], img.rgba[i + 2]};
    };
    auto violet = [&](float x, float y) {
        const auto [r, g, b] = pixel(x, y);
        return b - g > 25 && r - g > 10;
    };
    auto ink = [&](float x, float y) {  // the text's light neutral grey
        const auto [r, g, b] = pixel(x, y);
        return r > 110 && std::abs(r - g) < 14 && std::abs(b - g) < 14;
    };
    auto any = [&](const Rect& b, auto&& test) {
        for (float y = b.y; y < b.bottom(); y += 0.5f)
            for (float x = b.x; x < b.right(); x += 0.5f)
                if (test(x, y)) return true;
        return false;
    };
    // The long name: its mark at the column's right end, and no ink of the
    // elided text under it.
    const Rect lb = longName.bounds();
    const Rect markRoom{lb.right() - 9, lb.y, 9, lb.h};
    CHECK(any(markRoom, violet));
    CHECK_FALSE(any(markRoom, ink));
    CHECK(any(Rect{lb.x, lb.y, lb.w - 14, lb.h}, ink));
    // The short name: its mark right after it, not at the column's end.
    const Rect sb = shortName.bounds();
    CHECK(any(Rect{sb.x, sb.y, 60, sb.h}, violet));
    CHECK_FALSE(any(Rect{sb.x + 60, sb.y, sb.w - 60, sb.h}, violet));
    // No mark: the text has the whole column again.
    longName.setMark("");
    root.frame(false);
    img = root.readBack();
    CHECK_FALSE(any(longName.bounds(), violet));
    CHECK(any(Rect{lb.right() - 9, lb.y, 9, lb.h}, ink));
}

TEST_CASE("modulation: a span sums its routes, bipolar both ways, unipolar one way") {
    const ModulationRoute lfo{6, false}, follower{3, true}, down{-12, true};
    const ModulationView one = modulationSpan(std::array{lfo});
    CHECK(one.low == -6);
    CHECK(one.high == 6);
    CHECK(one.depth == 6);
    const ModulationView neg = modulationSpan(std::array{down});
    CHECK(neg.low == -12);
    CHECK(neg.high == 0);
    const ModulationView sum = modulationSpan(std::array{lfo, follower});
    CHECK(sum.low == -6);
    CHECK(sum.high == 9);
    CHECK(sum.depth == 3);  // the last route's: the one a bar drag edits
    CHECK_FALSE(sum.live);
    CHECK(modulationSpan({}) == ModulationView{});
}

TEST_CASE(
    "modulation: faders, a slider, a knob and pan bars draw it in signal-cv; the bar drags depth") {
    REQUIRE_GL();
    Root root(*fixture().window, fixture().fonts, Theme::dark());
    auto content = std::make_unique<Node>("root");
    content->layout.dir = Layout::Dir::Row;
    content->layout.padding = Insets::all(12);
    content->layout.gap = 16;
    auto& fader = content->emplace<Fader>("vfader");
    auto& plain = content->emplace<Fader>("plain");  // never modulated
    auto& col = panel(*content, "col", Layout::Dir::Column);
    col.layout.width = SizeRule::fraction();
    col.layout.gap = 12;
    auto& hfader = col.emplace<Fader>("hfader", Fader::Orientation::Horizontal);
    auto& slider = col.emplace<Slider>("slider");
    auto& knob = col.emplace<Knob>("knob");
    auto& pan = col.emplace<PanControl>("pan");
    root.setContent(std::move(content));
    fader.setValue(-6);
    plain.setValue(-6);
    hfader.setValue(-3);
    slider.setValue(0.4);
    pan.setSplit(PanControl::Split::Width);
    // An LFO on the fader (±6 dB), a follower pulling the horizontal one down
    // (0..-12 dB), the slider ±0.2, the knob 0..0.3, the pan ±50% and the
    // width 0..-60%; each playing partway.
    auto with = [](ModulationView v, double live) {
        v.live = live;
        return v;
    };
    fader.setModulation(with(modulationSpan(std::array{ModulationRoute{6, false}}), 3));
    hfader.setModulation(with(modulationSpan(std::array{ModulationRoute{-12, true}}), -4));
    slider.setModulation(with(modulationSpan(std::array{ModulationRoute{0.2, false}}), 0.1));
    knob.setModulation(with(modulationSpan(std::array{ModulationRoute{0.3, true}}), 0.15));
    pan.setModulation(0, with(modulationSpan(std::array{ModulationRoute{50, false}}), -20));
    pan.setModulation(1, with(modulationSpan(std::array{ModulationRoute{-60, true}}), -30));
    root.frame(false);
    gui::test::snapshot(root, "modulated-controls.png");
    // The bar beside the fader's track, between the base and the live value,
    // is signal-cv; the unmodulated fader has nothing there.
    const ui::Rect bar = fader.modulationBar();
    REQUIRE(bar.h > 0);
    CHECK(plain.modulationBar().h == 0);
    const float baseY = bar.bottom() - static_cast<float>(faderPosition(-6)) * bar.h;
    const float liveY = bar.bottom() - static_cast<float>(faderPosition(-3)) * bar.h;
    const gui::Image image = root.readBack();
    const float ratio = static_cast<float>(image.width) / fixture().window->width();
    auto pixel = [&](float x, float y) {
        const std::size_t i =
            (static_cast<std::size_t>(y * ratio) * static_cast<std::size_t>(image.width) +
             static_cast<std::size_t>(x * ratio)) *
            4;
        return std::array<int, 3>{image.rgba[i], image.rgba[i + 1], image.rgba[i + 2]};
    };
    const Color cv = Theme::dark().color("signal-cv");
    const auto near = [](std::array<int, 3> got, Color want) {
        return std::abs(got[0] - static_cast<int>(want.r * 255)) < 24 &&
               std::abs(got[1] - static_cast<int>(want.g * 255)) < 24 &&
               std::abs(got[2] - static_cast<int>(want.b * 255)) < 24;
    };
    const float midX = bar.x + bar.w / 2;
    CHECK(near(pixel(midX, (baseY + liveY) / 2), cv));  // live: bright
    const float plainX = plain.bounds().x + (midX - fader.bounds().x);
    CHECK_FALSE(near(pixel(plainX, (baseY + liveY) / 2), cv));
    // A drag from the bar, clear of the cap, reports a depth gesture; the
    // value stays.
    std::vector<std::pair<double, Gesture>> depths;
    int changes = 0;
    fader.onDepth = [&](double d, Gesture g) { depths.emplace_back(d, g); };
    fader.onChange = [&](double, Gesture) { ++changes; };
    const float lowY = bar.bottom() - static_cast<float>(faderPosition(-30)) * bar.h;
    root.pointer({PointerEvent::Type::Down, {midX, lowY}, 1});
    root.pointer({PointerEvent::Type::Move, {midX, lowY - bar.h * 0.1f}, 1});
    root.pointer({PointerEvent::Type::Up, {midX, lowY - bar.h * 0.1f}, 1});
    REQUIRE(depths.size() == 3);
    CHECK(depths[0] == std::pair{6.0, Gesture::Begin});
    CHECK(depths[1].second == Gesture::Move);
    CHECK(depths[1].first == doctest::Approx(6 + 0.1 * 72));  // a tenth of the travel: 7.2 dB
    CHECK(depths[2] == std::pair{depths[1].first, Gesture::End});
    CHECK(changes == 0);
    CHECK(fader.value() == -6);
    CHECK(fader.modulation()->depth == doctest::Approx(13.2));
    // The same press on a fader without modulation moves its value as before.
    plain.onChange = [&](double, Gesture) { ++changes; };
    root.pointer({PointerEvent::Type::Down, {plainX, lowY}, 1});
    root.pointer({PointerEvent::Type::Move, {plainX, lowY - bar.h * 0.1f}, 1});
    root.pointer({PointerEvent::Type::Up, {plainX, lowY - bar.h * 0.1f}, 1});
    CHECK(changes == 3);
    CHECK(plain.value() > -6);
    // The width bar's modulation, under its track: depth in percent.
    std::vector<std::tuple<int, double, Gesture>> panDepths;
    pan.onDepth = [&](int part, double d, Gesture g) { panDepths.emplace_back(part, d, g); };
    const ui::Rect widthBar = pan.modulationBar(1);
    REQUIRE(widthBar.w > 0);
    const ui::Point under{widthBar.x + widthBar.w / 2, widthBar.y + 1};
    root.pointer({PointerEvent::Type::Down, under, 1});
    root.pointer({PointerEvent::Type::Move, {under.x + widthBar.w / 4, under.y}, 1});
    root.pointer({PointerEvent::Type::Up, {under.x + widthBar.w / 4, under.y}, 1});
    REQUIRE(panDepths.size() == 3);
    CHECK(std::get<0>(panDepths[1]) == 1);
    CHECK(std::get<1>(panDepths[1]) == doctest::Approx(-60 + 50));  // a quarter bar: +50%
    CHECK(pan.second() == 100);
    // A knob's ring, outside its face, takes the depth drag too.
    double knobDepth = 0;
    knob.onDepth = [&](double d, Gesture) { knobDepth = d; };
    const ui::Rect kb = knob.bounds();
    root.pointer({PointerEvent::Type::Down, {kb.x + 1, kb.y + kb.h / 2}, 1});
    root.pointer({PointerEvent::Type::Move, {kb.x + 1, kb.y + kb.h / 2 - 15}, 1});
    root.pointer({PointerEvent::Type::Up, {kb.x + 1, kb.y + kb.h / 2 - 15}, 1});
    CHECK(knobDepth == doctest::Approx(0.3 + 0.1));  // 15 of the knob's 150 units
    CHECK(knob.value() == doctest::Approx(0.5));
    // The zone is 8 units across the bar: 2.5 beside it still grabs depth,
    // 3.5 beside it is the fader's own.
    depths.clear();
    root.pointer({PointerEvent::Type::Down, {bar.right() + 2.4f, lowY}, 1});
    root.pointer({PointerEvent::Type::Up, {bar.right() + 2.4f, lowY}, 1});
    CHECK(depths.size() == 2);
    depths.clear();
    root.pointer({PointerEvent::Type::Down, {bar.right() + 3.6f, lowY}, 1});
    root.pointer({PointerEvent::Type::Up, {bar.right() + 3.6f, lowY}, 1});
    CHECK(depths.empty());
    // Alt keeps its meaning on a modulated fader: an Alt-drag on the cap
    // moves the value, and the caller reads Alt ("this member alone").
    const ui::Rect fb = fader.bounds();
    const float capY = bar.bottom() - static_cast<float>(faderPosition(-6)) * bar.h;
    const ui::Point onCap{fb.x + fb.w / 2 - 4, capY};
    root.pointer({PointerEvent::Type::Down, onCap, 1, 1, kAlt});
    root.pointer({PointerEvent::Type::Move, {onCap.x, onCap.y + bar.h * 0.1f}, 1, 1, kAlt});
    root.pointer({PointerEvent::Type::Up, {onCap.x, onCap.y + bar.h * 0.1f}, 1, 1, kAlt});
    CHECK(depths.empty());
    CHECK(fader.value() < -6);
    CHECK(fader.gestureModifiers() == kAlt);
    // A knob's ring reaches past its bounds, as the rack knob's does (face
    // edge + 1 to + 7): 3 units above the knob still grabs it.
    knobDepth = 0;
    const ui::Point above{kb.x + kb.w / 2, kb.y - 3};
    root.pointer({PointerEvent::Type::Down, above, 1});
    root.pointer({PointerEvent::Type::Move, {above.x, above.y - 15}, 1});
    root.pointer({PointerEvent::Type::Up, {above.x, above.y - 15}, 1});
    CHECK(knobDepth == doctest::Approx(0.4 + 0.1));
    CHECK(knob.value() == doctest::Approx(0.5));
    // Without modulation nothing is drawn and the zone is gone.
    fader.setModulation(std::nullopt);
    CHECK(fader.modulationBar().h == 0);
    CHECK(fader.depthZone().w == 0);
    depths.clear();
    root.pointer({PointerEvent::Type::Down, {bar.x + 1, lowY}, 1});
    root.pointer({PointerEvent::Type::Up, {bar.x + 1, lowY}, 1});
    CHECK(depths.empty());
}

TEST_CASE("golden image: a small panel in the dark theme") {
    REQUIRE_GL();
    Root root(*fixture().window, fixture().fonts, Theme::dark());
    auto content = std::make_unique<Node>("root");
    content->layout.dir = Layout::Dir::Column;
    content->layout.padding = Insets::all(16);
    content->layout.gap = 12;
    content->emplace<Label>("title", "Render", Font::UiBold, "title");
    auto& row = panel(*content, "row", Layout::Dir::Row);
    row.layout.height = SizeRule::fixed(28);
    row.layout.gap = 8;
    row.emplace<Button>("go", "Render 1 file");
    row.emplace<Button>("dry", "Dry run");
    content->emplace<Label>("hint", "renders/song.wav", Font::Mono, "mono", "ink-quiet");
    root.setContent(std::move(content));
    // Every pixel: antialiasing may differ by driver, layout and colours do not.
    gui::test::golden(root, "panel-dark.png", 48, 0);
}

TEST_CASE("form rows line their controls up after a label column") {
    REQUIRE_GL();
    Root root(*fixture().window, fixture().fonts, Theme::dark());
    auto content = std::make_unique<Node>("form");
    content->layout.dir = Layout::Dir::Column;
    auto& a =
        formRow(*content, "rate", "Rate", {.labelWidth = 90}).emplace<Button>("rate.set", "48k");
    auto& b = formRow(*content, "size", "Block size", {.labelWidth = 90, .height = 30})
                  .emplace<Button>("size.set", "256");
    root.setContent(std::move(content));
    root.frame(false);
    CHECK(a.bounds().x == b.bounds().x);
    CHECK(a.bounds().x == 98);  // the column and the gap
    CHECK(root.find("size")->bounds().h == 30);
    CHECK(dynamic_cast<Label*>(root.find("rate.label"))->text() == "Rate");
}

TEST_CASE("a scroll bar pages on track clicks and reports drags") {
    REQUIRE_GL();
    Root root(*fixture().window, fixture().fonts, Theme::dark());
    auto content = std::make_unique<Node>("root");
    content->layout.dir = Layout::Dir::Row;
    auto& bar = content->emplace<ScrollBar>("bar", ScrollBar::Axis::Vertical);
    bar.layout.width = SizeRule::fixed(ScrollBar::kThickness);
    float last = -1;
    bar.onScroll = [&](float v) { last = v; };
    root.setContent(std::move(content));
    root.frame(false);
    bar.setRange(1000, 200);
    CHECK(bar.needed());
    const Rect b = bar.bounds();
    root.pointer({PointerEvent::Type::Down, {b.x + 5, b.bottom() - 5}, 1});
    root.pointer({PointerEvent::Type::Up, {b.x + 5, b.bottom() - 5}, 1});
    CHECK(last == doctest::Approx(200));  // one page
    bar.setValue(0);
    root.pointer({PointerEvent::Type::Down, {b.x + 5, b.y + 5}, 1});  // on the thumb
    root.pointer({PointerEvent::Type::Move, {b.x + 5, b.y + 5 + (b.h - 40) / 2}});
    root.pointer({PointerEvent::Type::Up, {b.x + 5, b.y + 5 + (b.h - 40) / 2}, 1});
    CHECK(last == doctest::Approx(400).epsilon(0.02));  // half the travel of an 800-unit range
}

TEST_CASE("mixer controls: fader taper and gestures, pan, meter hold and clip, toggle") {
    // The taper round-trips over its range; -inf at the bottom.
    for (double db = -60; db <= 12; db += 0.5)
        CHECK(faderDb(faderPosition(db)) == doctest::Approx(db).epsilon(1e-9));
    CHECK(faderPosition(kFaderSilenceDb) == 0.0);
    CHECK(faderDb(0.0) == kFaderSilenceDb);
    CHECK(faderPosition(0.0) > 0.6);
    CHECK(faderPosition(0.0) < 0.8);
    REQUIRE_GL();
    Root root(*fixture().window, fixture().fonts, Theme::dark());
    auto content = std::make_unique<Node>("root");
    content->layout.dir = Layout::Dir::Row;
    content->layout.padding = Insets::all(8);
    content->layout.gap = 8;
    auto& fader = content->emplace<Fader>("fader");
    auto& meter = content->emplace<Meter>("meter");
    auto& col = content->emplace<Node>("col");
    col.layout.dir = Layout::Dir::Column;
    col.layout.width = SizeRule::fixed(120);
    auto& pan = col.emplace<PanControl>("pan");
    bool soloed = false;
    auto& solo = col.emplace<Toggle>("solo", "S", "meter-hot", [&](bool on) { soloed = on; });
    std::vector<std::pair<double, Gesture>> calls;
    fader.onChange = [&](double db, Gesture g) { calls.emplace_back(db, g); };
    root.setContent(std::move(content));
    root.frame(false);
    // A drag up: Begin, Moves, End; the value rises; model updates are ignored meanwhile.
    const Rect b = fader.bounds();
    const Point cap{b.x + b.w / 2,
                    b.bottom() - 8 - static_cast<float>(faderPosition(0)) * (b.h - 16)};
    root.pointer({PointerEvent::Type::Down, cap, 1});
    root.pointer({PointerEvent::Type::Move, {cap.x, cap.y - 20}, 1});
    fader.setValue(-30);  // the model echoing an older value mid-drag
    root.pointer({PointerEvent::Type::Move, {cap.x, cap.y - 40}, 1});
    root.pointer({PointerEvent::Type::Up, {cap.x, cap.y - 40}, 1});
    REQUIRE(calls.size() >= 3);
    CHECK(calls.front().second == Gesture::Begin);
    CHECK(calls.back().second == Gesture::End);
    CHECK(fader.value() > 0.5);
    // Double-click resets to unity.
    PointerEvent dbl{PointerEvent::Type::Down, cap, 1};
    dbl.clicks = 2;
    root.pointer(dbl);
    root.pointer({PointerEvent::Type::Up, cap, 1});
    CHECK(fader.value() == 0.0);
    CHECK(calls.back().second == Gesture::Set);
    // Pan: a drag right of the centre pans right.
    const Rect pb = pan.bounds();
    root.pointer({PointerEvent::Type::Down, {pb.x + pb.w / 2, pb.y + 8}, 1});
    root.pointer({PointerEvent::Type::Move, {pb.x + pb.w * 0.75f, pb.y + 8}, 1});
    root.pointer({PointerEvent::Type::Up, {pb.x + pb.w * 0.75f, pb.y + 8}, 1});
    CHECK(pan.value() > 30);
    CHECK(pan.valueText().back() == 'R');
    // Meter: a hot reading shows, clips latch until clicked.
    const float peak[2] = {1.2f, 0.5f}, rms[2] = {0.5f, 0.2f};
    meter.push(peak, rms);
    CHECK(meter.clipped());
    CHECK(meter.shownPeakDb(1) == doctest::Approx(20 * std::log10(0.5)).epsilon(0.01));
    // Its highest peak stays until a click or a reset, and is told in tenths.
    int told = 0;
    meter.onPeak = [&] { ++told; };
    CHECK(meter.maxPeakDb() == doctest::Approx(20 * std::log10(1.2)).epsilon(0.01));
    const float lower[2] = {0.25f, 0.25f};
    meter.push(lower, rms);
    CHECK(meter.maxPeakDb() == doctest::Approx(20 * std::log10(1.2)).epsilon(0.01));
    CHECK(told == 0);
    const float barely[2] = {1.2001f, 0.5f}, higher[2] = {1.5f, 0.5f};
    meter.push(barely, rms);
    CHECK(told == 0);  // under a tenth of a dB: nothing new to show
    meter.push(higher, rms);
    CHECK(told == 1);
    CHECK(Meter::position(-60) == doctest::Approx(0));
    CHECK(Meter::position(6) == doctest::Approx(1));
    CHECK(Meter::position(0) > Meter::position(-6));
    // A bar's colour belongs to the level: green low down, then yellow,
    // orange and, from just under 0 dB up, red; blended between them.
    {
        const Theme theme = Theme::dark();
        auto same = [](Color one, Color other) {
            return std::abs(one.r - other.r) + std::abs(one.g - other.g) +
                       std::abs(one.b - other.b) <
                   0.01f;
        };
        const Color green = theme.color("meter"), yellow = theme.color("meter-hot"),
                    red = theme.color("meter-clip");
        CHECK(same(Meter::colorAt(theme, -60), green));
        CHECK(same(Meter::colorAt(theme, -18), green));
        CHECK(same(Meter::colorAt(theme, -9), yellow));
        CHECK(same(Meter::colorAt(theme, -1), red));
        CHECK(same(Meter::colorAt(theme, 0), red));
        CHECK(same(Meter::colorAt(theme, 6), red));
        // Orange sits between yellow and red, and the steps between are blends.
        const Color orange = Meter::colorAt(theme, -4);
        CHECK(orange.g < yellow.g);
        CHECK(orange.g > red.g);
        const Color between = Meter::colorAt(theme, -13.5f);
        CHECK(between.r > green.r);
        CHECK(between.r < yellow.r);
        // It never goes back towards green on the way up.
        float last = Meter::colorAt(theme, -60).g;
        for (float db = -60; db <= 6; db += 0.5f) {
            const float g = Meter::colorAt(theme, db).g;
            CHECK(g <= last + 1e-4f);
            last = g;
        }
    }
    root.frame(false);
    CHECK(root.click("meter"));
    CHECK_FALSE(meter.clipped());
    CHECK(meter.maxPeakDb() == Meter::kNoPeak);
    CHECK(told == 2);
    meter.reset();  // nothing held: nothing to tell
    CHECK(told == 2);
    meter.onPeak = {};
    // Toggle.
    CHECK(root.click("solo"));
    CHECK(soloed);
    CHECK(solo.on());
}

TEST_CASE("a vertical meter draws its scale's levels as lines, on the well and on a bar") {
    REQUIRE_GL();
    const Theme theme = Theme::dark();
    Root root(*fixture().window, fixture().fonts, theme);
    auto content = std::make_unique<Node>("root");
    content->layout.dir = Layout::Dir::Row;
    content->layout.padding = Insets::all(8);
    auto& meter = content->emplace<Meter>("meter");
    meter.layout.width = SizeRule::fixed(12);
    meter.layout.height = SizeRule::fixed(164);
    root.setContent(std::move(content));
    root.frame(false);
    REQUIRE(meter.bounds().h == 164);
    // A pixel's colour is the token's, within what blending and rounding give.
    auto shows = [&](const gui::Image& image, float x, float y, const char* token) {
        const float ratio = root.pixelRatio();
        const auto i =
            (static_cast<std::size_t>(y * ratio) * static_cast<std::size_t>(image.width) +
             static_cast<std::size_t>(x * ratio)) *
            4;
        const Color want = theme.color(token);
        return std::abs(image.rgba[i] - static_cast<int>(std::lround(want.r * 255))) +
                   std::abs(image.rgba[i + 1] - static_cast<int>(std::lround(want.g * 255))) +
                   std::abs(image.rgba[i + 2] - static_cast<int>(std::lround(want.b * 255))) <=
               6;
    };
    // Where the meter draws the line of `db`: the middle of its one-unit row,
    // in the left lane.
    auto row = [&](float db) {
        const Rect b = meter.bounds();
        return Point{b.x + 2, std::round(b.y + Meter::kClipLight +
                                         (1 - Meter::position(db)) * (b.h - Meter::kClipLight)) +
                                  0.5f};
    };
    const std::vector<float> marks{0, -12, -24, -36, -48};
    // Without a scale an idle meter is its well, but for the line at 0 dB.
    root.frame(false);
    const gui::Image bare = root.readBack();
    for (float db : marks)
        CHECK_MESSAGE(shows(bare, row(db).x, row(db).y, db == 0 ? "ink-faint" : "well"), db);
    // With one, each level is a line in the panel's colour, and the well
    // shows between the lines.
    meter.setMarks(marks);
    root.frame(false);
    const gui::Image scaled = root.readBack();
    for (float db : marks) {
        CHECK_MESSAGE(shows(scaled, row(db).x, row(db).y, db == 0 ? "ink-faint" : "panel"), db);
        CHECK_MESSAGE(shows(scaled, row(db).x, row(db).y + 4, "well"), db);
        CHECK_MESSAGE(shows(scaled, row(db).x, row(db).y - 4, "well"), db);
    }
    // A bar does not hide them: at -6 dB it covers the lines from -12 down,
    // which still show, and it shows between them.
    const float level[2] = {0.5f, 0.5f};
    meter.push(level, level);
    root.frame(false);
    const gui::Image lit = root.readBack();
    for (float db : marks) {
        if (db == 0) continue;
        CHECK_MESSAGE(shows(lit, row(db).x, row(db).y, "panel"), db);
        CHECK_FALSE_MESSAGE(shows(lit, row(db).x, row(db).y + 4, "panel"), db);
        CHECK_FALSE_MESSAGE(shows(lit, row(db).x, row(db).y + 4, "well"), db);
    }
}

TEST_CASE("a button too narrow for its text draws its narrow text, else the text") {
    REQUIRE_GL();
    // The button alone in a row, `width` wide; the frame read back.
    auto draw = [](float width, const char* text, const char* narrow) {
        Root root(*fixture().window, fixture().fonts, Theme::dark());
        auto content = std::make_unique<Node>("root");
        content->layout.dir = Layout::Dir::Row;
        content->layout.padding = Insets::all(16);
        auto& button = content->emplace<Button>("b", text);
        button.setNarrowText(narrow);
        button.layout.width = SizeRule::fixed(width);
        button.layout.height = SizeRule::fixed(14);
        root.setContent(std::move(content));
        root.frame(false);
        return root.readBack();
    };
    // Narrow: "2" in place of an elided "Group 2", as a button saying "2".
    CHECK(pixelDistance(draw(24, "Group 2", "2"), draw(24, "2", "")) == 0);
    CHECK(pixelDistance(draw(24, "Group 2", "2"), draw(24, "Group 2", "")) > 0);
    // Wide enough: the text, the narrow text unused.
    CHECK(pixelDistance(draw(120, "Group 2", "2"), draw(120, "Group 2", "")) == 0);
}

TEST_CASE("colour is state: an off pill and a quiet button at rest are ink alone") {
    REQUIRE_GL();
    const Theme theme = Theme::dark();
    Root root(*fixture().window, fixture().fonts, theme);
    auto content = std::make_unique<Node>("root");
    content->layout.dir = Layout::Dir::Row;
    content->layout.padding = Insets::all(16);
    content->layout.gap = 16;
    auto pill = [&](const char* id, bool on) -> Toggle& {
        auto& t = content->emplace<Toggle>(id, "S", "solo");
        t.cell = true;
        t.layout.width = SizeRule::fixed(24);
        t.layout.height = SizeRule::fixed(16);
        t.setOn(on);
        return t;
    };
    Toggle& off = pill("off", false);
    Toggle& on = pill("on", true);
    auto& quiet = content->emplace<Button>("quiet", "fx");
    quiet.quiet = true;
    auto& boxed = content->emplace<Button>("boxed", "fx");
    root.setContent(std::move(content));
    root.frame(false);
    const gui::Image image = root.readBack();
    const float ratio = root.pixelRatio();
    auto at = [&](float x, float y) {
        const auto i =
            (static_cast<std::size_t>(y * ratio) * static_cast<std::size_t>(image.width) +
             static_cast<std::size_t>(x * ratio)) *
            4;
        return std::array<int, 3>{image.rgba[i], image.rgba[i + 1], image.rgba[i + 2]};
    };
    // The share of a node's pixels that are plainly coloured: the theme's inks
    // and grounds are warm greys, their channels within 24 of each other.
    auto coloured = [&](const Node& node) {
        const Rect b = node.bounds();
        int n = 0, all = 0;
        for (float y = b.y; y < b.bottom(); y += 1 / ratio)
            for (float x = b.x; x < b.right(); x += 1 / ratio) {
                const auto p = at(x, y);
                ++all;
                if (std::max({p[0], p[1], p[2]}) - std::min({p[0], p[1], p[2]}) > 60) ++n;
            }
        return static_cast<double>(n) / all;
    };
    CHECK(coloured(off) == 0.0);  // neither its outline nor its letter
    CHECK(coloured(on) > 0.5);    // filled with the state's colour
    // A quiet button has no box at rest: its edge is the surface it lies on.
    const Rect q = quiet.bounds(), b = boxed.bounds();
    const auto surface = at(q.x - 4, q.y + q.h / 2);
    CHECK(at(q.x + 0.5f, q.y + q.h / 2) == surface);
    CHECK(at(b.x + 0.5f, b.y + b.h / 2) != surface);
    // Its text is quiet ink at rest and full ink with emphasis: more light.
    auto light = [&](const Node& node) {
        const Rect r = node.bounds();
        long sum = 0;
        for (float y = r.y; y < r.bottom(); y += 1 / ratio)
            for (float x = r.x; x < r.right(); x += 1 / ratio) sum += at(x, y)[0];
        return sum;
    };
    const long rest = light(quiet);
    CHECK_FALSE(quiet.emphasis());
    quiet.setEmphasis(true);
    root.frame(false);
    const gui::Image lit = root.readBack();
    long sum = 0;
    for (float y = q.y; y < q.bottom(); y += 1 / ratio)
        for (float x = q.x; x < q.right(); x += 1 / ratio)
            sum += lit.rgba[(static_cast<std::size_t>(y * ratio) *
                                 static_cast<std::size_t>(lit.width) +
                             static_cast<std::size_t>(x * ratio)) *
                            4];
    CHECK(sum > rest);
}

TEST_CASE("a split pan control: two bars, each its own value and home (ADR-0066)") {
    REQUIRE_GL();
    Root root(*fixture().window, fixture().fonts, Theme::dark());
    auto content = std::make_unique<Node>("root");
    content->layout.dir = Layout::Dir::Row;
    content->layout.padding = Insets::all(8);
    auto& col = content->emplace<Node>("col");
    col.layout.dir = Layout::Dir::Column;
    col.layout.width = SizeRule::fixed(200);
    auto& pan = col.emplace<PanControl>("pan");
    std::vector<std::pair<double, Gesture>> first, second;
    pan.onChange = [&](double v, Gesture g) { first.emplace_back(v, g); };
    pan.onSecondChange = [&](double v, Gesture g) { second.emplace_back(v, g); };
    pan.setSplit(PanControl::Split::Dual);
    pan.setValue(-100);
    pan.setSecond(100);
    root.setContent(std::move(content));
    root.frame(false);
    const Rect b = pan.bounds();
    // A drag in the right half moves the second bar only.
    const Point right{b.x + b.w * 0.9f, b.y + 8};
    root.pointer({PointerEvent::Type::Down, right, 1});
    root.pointer({PointerEvent::Type::Move, {right.x - b.w * 0.2f, right.y}, 1});
    root.pointer({PointerEvent::Type::Up, {right.x - b.w * 0.2f, right.y}, 1});
    CHECK(first.empty());
    REQUIRE_FALSE(second.empty());
    CHECK(pan.second() < 100);
    CHECK(pan.part() == 1);
    CHECK(pan.value() == -100);
    // A double-click in the left half sends dual's left input home: hard left.
    pan.setValue(20);
    PointerEvent dbl{PointerEvent::Type::Down, {b.x + b.w * 0.1f, b.y + 8}, 1};
    dbl.clicks = 2;
    root.pointer(dbl);
    root.pointer({PointerEvent::Type::Up, {b.x + b.w * 0.1f, b.y + 8}, 1});
    REQUIRE_FALSE(first.empty());
    CHECK(first.back().first == -100);
    CHECK(first.back().second == Gesture::Set);
    // Width: the second bar's home is 100%, and the text names both.
    pan.setSplit(PanControl::Split::Width);
    pan.setValue(0);
    pan.setSecond(40);
    CHECK(pan.valueText() == "C, width 40%");
    PointerEvent home{PointerEvent::Type::Down, right, 1};
    home.clicks = 2;
    root.pointer(home);
    root.pointer({PointerEvent::Type::Up, right, 1});
    CHECK(pan.second() == 100);
    // Keys move the chosen bar: down picks the second, up the first.
    root.focus(&pan);
    root.key(SDLK_DOWN);
    root.key(SDLK_LEFT);
    CHECK(pan.second() == 95);
    root.key(SDLK_UP);
    root.key(SDLK_RIGHT);
    CHECK(pan.value() == 5);
    // Unsplit, it is one bar again.
    pan.setSplit(PanControl::Split::None);
    pan.setValue(-30);
    CHECK(pan.valueText() == "30L");
}

TEST_CASE("the normalized slider: relative drags, a default, keys") {
    REQUIRE_GL();
    Root root(*fixture().window, fixture().fonts, Theme::dark());
    auto content = std::make_unique<Node>("root");
    content->layout.dir = Layout::Dir::Row;
    content->layout.padding = Insets::all(8);
    content->layout.width = SizeRule::fixed(400);
    auto& slider = content->emplace<Slider>("slider");
    slider.layout.width = SizeRule::fixed(300);
    std::vector<std::pair<double, Gesture>> calls;
    slider.onChange = [&](double v, Gesture g) { calls.emplace_back(v, g); };
    root.setContent(std::move(content));
    root.frame(false);
    const Rect b = slider.bounds();
    // A press never jumps the value; it opens the gesture instead.
    slider.setValue(0.6);
    slider.setDefault(0.25);
    root.pointer({PointerEvent::Type::Down, {b.x + 20, b.y + 8}, 1});
    CHECK(slider.value() == doctest::Approx(0.6));
    CHECK(calls.back().second == Gesture::Begin);
    // The drag is relative to the press: +half the travel.
    root.pointer({PointerEvent::Type::Move, {b.x + 20 + 150, b.y + 8}, 1});
    CHECK(calls.back().second == Gesture::Move);
    CHECK(slider.value() > 0.8);
    const double mid = slider.value();
    slider.setValue(0.9);  // the model echoing an older value mid-drag is ignored
    root.pointer({PointerEvent::Type::Move, {b.x + 20 + 150, b.y + 8}, 1});
    CHECK(slider.value() == doctest::Approx(mid).epsilon(1e-9));
    root.pointer({PointerEvent::Type::Up, {b.x + 20 + 150, b.y + 8}, 1});
    CHECK(calls.back().second == Gesture::End);
    // A double click returns to the caller's default.
    PointerEvent dbl{PointerEvent::Type::Down, {b.x + 40, b.y + 8}, 1};
    dbl.clicks = 2;
    root.pointer(dbl);
    root.pointer({PointerEvent::Type::Up, {b.x + 40, b.y + 8}, 1});
    CHECK(slider.value() == doctest::Approx(0.25));
    CHECK(calls.back().second == Gesture::Set);
    // Keys and the wheel are one-shot Sets; Home/End snap to the ends.
    calls.clear();
    root.focus(&slider);
    root.key(SDLK_HOME);
    CHECK(slider.value() == 0.0);
    root.key(SDLK_END);
    CHECK(slider.value() == 1.0);
    root.key(SDLK_LEFT);
    CHECK(slider.value() == doctest::Approx(0.99));
    CHECK(calls.back().second == Gesture::Set);
    CHECK_FALSE(slider.valueText().empty());
}

TEST_CASE("the wheel takes a fader down to silence and back") {
    REQUIRE_GL();
    Root root(*fixture().window, fixture().fonts, Theme::dark());
    auto content = std::make_unique<Node>("root");
    content->layout.dir = Layout::Dir::Column;
    auto& fader = content->emplace<Fader>("fader");
    root.setContent(std::move(content));
    root.frame(false);
    PointerEvent wheel{PointerEvent::Type::Wheel, {fader.bounds().x + 5, fader.bounds().y + 5}};
    const auto turn = [&](float y) {
        wheel.wheelY = y;
        root.pointer(wheel);
        return fader.value();
    };
    fader.setValue(-59.8);
    CHECK(turn(-1) == kFaderSilenceDb);
    CHECK(fader.valueText() == "-inf dB");
    CHECK(turn(-1) == kFaderSilenceDb);
    CHECK(turn(1) > kFaderSilenceDb);
}

TEST_CASE("collapsed fader and slider tracks keep finite drag values") {
    REQUIRE_GL();
    const Theme theme = Theme::dark();
    Canvas canvas(fixture().window->vg(), fixture().fonts, theme);
    Fader fader("small");
    Slider slider("small");
    for (Node* node : {static_cast<Node*>(&fader), static_cast<Node*>(&slider)}) {
        node->arrange(canvas, {0, 0, 0, 0});
        CHECK(node->onPointer({PointerEvent::Type::Down, {0, 0}, 1}));
        CHECK(node->onPointer({PointerEvent::Type::Move, {0, 0}, 1}));
        CHECK(node->onPointer({PointerEvent::Type::Up, {0, 0}, 1}));
    }
    CHECK(std::isfinite(fader.value()));
    CHECK(std::isfinite(slider.value()));
}

TEST_CASE("unchanged button text and scrollbar ranges leave the content cache intact") {
    REQUIRE_GL();
    Root root(*fixture().window, fixture().fonts, Theme::dark());
    auto content = std::make_unique<Node>("unchanged-controls");
    content->layout.dir = Layout::Dir::Row;
    auto& button = content->emplace<Button>("button", "read");
    auto& bar = content->emplace<ScrollBar>("bar", ScrollBar::Axis::Vertical);
    bar.layout.width = SizeRule::fixed(ScrollBar::kThickness);
    bar.layout.height = SizeRule::fraction();
    bar.setRange(500, 100);
    bar.setValue(20);
    root.setContent(std::move(content));
    root.frame(false);
    const auto repaints = root.stats().repaints;
    button.setText("read");
    bar.setRange(500, 100);
    CHECK_FALSE(root.wantsFrame());
    root.frame(false);
    CHECK(root.stats().repaints == repaints);
    button.setText("write");
    CHECK(root.wantsFrame());
    root.frame(false);
    bar.setRange(10, 100);  // changed range also clamps its value
    CHECK(bar.value() == 0);
    CHECK(root.wantsFrame());
}

TEST_CASE("form controls: dropdown, editable dropdown, checkbox, fold section, checklist") {
    REQUIRE_GL();
    Root root(*fixture().window, fixture().fonts, Theme::dark());
    auto content = std::make_unique<Node>("root");
    content->layout.dir = Layout::Dir::Column;
    auto& format = content->emplace<Dropdown>(
        "format", std::vector<Choice>{{"wav", "WAV"}, {"flac", "FLAC"}, {"mp3", "MP3", false}},
        "wav");
    auto& rate = content->emplace<EditableDropdown>(
        "rate", std::vector<Choice>{{"44100", "44100"}, {"48000", "48000"}}, "", "Project");
    auto& box = content->emplace<Checkbox>("box", "Only turn down");
    auto& fold = content->emplace<FoldSection>("fold", "Loudness");
    fold.body().emplace<Label>("fold.inner", "inside");
    auto& list = content->emplace<Checklist>("list");
    root.setContent(std::move(content));
    std::vector<std::string> changes;
    format.onChange = [&](const std::string& v) { changes.push_back(v); };
    rate.onChange = [&](const std::string& v) { changes.push_back("rate " + v); };
    bool toggled = false;
    box.onToggle = [&](bool on) { toggled = on; };
    std::vector<std::string> checked;
    list.onChange = [&](const std::vector<std::string>& c) { checked = c; };
    list.setItems({{"tr_1", "Drums"}, {"tr_2", "Bass"}}, {"tr_2"});
    root.frame(false);
    // The dropdown opens a menu with the current choice checked; a pick calls back.
    CHECK(format.valueText() == "WAV");
    root.click("format");
    root.frame(false);
    Node* menu = root.find("format.menu");
    REQUIRE(menu);
    auto items = menuItems(*menu);
    REQUIRE(items.size() == 3);
    CHECK(items[0].checked);
    CHECK_FALSE(items[2].enabled);
    items[1].run();
    CHECK(changes == std::vector<std::string>{"flac"});
    CHECK(format.value() == "flac");
    root.closePopups();
    format.setValue("wav");  // from the owner: no callback
    CHECK(changes.size() == 1);
    // The editable dropdown: typed text is free; a suggestion fills it.
    CHECK(rate.field().placeholder() == "Project");
    rate.setPlaceholder("Project (48000)");
    CHECK(rate.field().placeholder() == "Project (48000)");
    root.click("rate.pick");
    root.frame(false);
    REQUIRE(root.find("rate.menu"));
    menuItems(*root.find("rate.menu"))[0].run();
    CHECK(rate.text() == "44100");
    CHECK(changes.back() == "rate 44100");
    root.closePopups();
    // The checkbox toggles on a click, not from the owner.
    root.click("box");
    CHECK(toggled);
    CHECK(box.checked());
    box.setChecked(false);
    CHECK(toggled);
    // The fold section hides its body and shows its summary.
    CHECK_FALSE(fold.isOpen());
    CHECK_FALSE(fold.body().visible);
    fold.setSummary("-14 LUFS");
    root.click("fold.toggle");
    CHECK(fold.isOpen());
    CHECK(fold.body().visible);
    // The checklist: All / None and single boxes report the checked values.
    CHECK(list.valueText() == "tr_2");
    root.frame(false);
    root.click("list.all");
    CHECK(checked == std::vector<std::string>{"tr_1", "tr_2"});
    root.click("list.none");
    CHECK(checked.empty());
    root.frame(false);
    root.click("list.item.0");
    CHECK(checked == std::vector<std::string>{"tr_1"});
}

TEST_CASE("a control's drag reaches its callback once per frame, the latest position first") {
    REQUIRE_GL();
    Root root(*fixture().window, fixture().fonts, Theme::dark());
    auto content = std::make_unique<Node>("root");
    content->layout.dir = Layout::Dir::Row;
    content->layout.padding = Insets::all(8);
    auto& fader = content->emplace<Fader>("fader");
    int plainMoves = 0;
    struct Probe : Node {
        int* moves;
        Probe(int* m) : Node("probe"), moves(m) { interactive = true; }
        bool onPointer(const PointerEvent& e) override {
            if (e.type == PointerEvent::Type::Down) {
                if (Root* r = root()) r->capture(this);
                return true;
            }
            if (e.type == PointerEvent::Type::Move) ++*moves;
            return true;
        }
    };
    auto& probe = content->emplace<Probe>(&plainMoves);
    probe.layout.width = SizeRule::fixed(100);
    probe.layout.height = SizeRule::fixed(40);
    std::vector<std::pair<double, Gesture>> calls;
    fader.onChange = [&](double db, Gesture g) { calls.emplace_back(db, g); };
    root.setContent(std::move(content));
    root.frame(false);
    const float scale = fixture().window->inputScale();
    auto sdl = [&](SDL_EventType type, Point p) {
        SDL_Event e{};
        e.type = type;
        if (type == SDL_EVENT_MOUSE_MOTION) {
            e.motion.x = p.x * scale;
            e.motion.y = p.y * scale;
        } else {
            e.button.button = SDL_BUTTON_LEFT;
            e.button.clicks = 1;
            e.button.x = p.x * scale;
            e.button.y = p.y * scale;
        }
        root.handle(e);
    };
    const Rect b = fader.bounds();
    const Point cap{b.x + b.w / 2,
                    b.bottom() - 8 - static_cast<float>(faderPosition(0)) * (b.h - 16)};
    sdl(SDL_EVENT_MOUSE_BUTTON_DOWN, cap);
    REQUIRE(calls.size() == 1);
    CHECK(calls.back().second == Gesture::Begin);
    for (float dy : {10.f, 20.f, 30.f}) sdl(SDL_EVENT_MOUSE_MOTION, {cap.x, cap.y - dy});
    CHECK(calls.size() == 1);  // held for the frame
    CHECK(root.motionPending());
    CHECK(root.wantsFrame());
    root.frame(false);
    REQUIRE(calls.size() == 2);
    CHECK(calls.back().second == Gesture::Move);
    const double top = calls.back().first;
    CHECK(top > 0);
    // A release follows the drag's latest position.
    sdl(SDL_EVENT_MOUSE_MOTION, {cap.x, cap.y - 35});
    sdl(SDL_EVENT_MOUSE_MOTION, {cap.x, cap.y - 40});
    sdl(SDL_EVENT_MOUSE_BUTTON_UP, {cap.x, cap.y - 40});
    REQUIRE(calls.size() == 4);
    CHECK(calls[2].second == Gesture::Move);
    CHECK(calls[2].first > top);
    CHECK(calls[3].second == Gesture::End);
    CHECK_FALSE(root.motionPending());
    // A capture that does not coalesce sees every motion.
    const Rect pb = probe.bounds();
    REQUIRE(pb.h > 10);
    sdl(SDL_EVENT_MOUSE_BUTTON_DOWN, {pb.x + 5, pb.y + 5});
    for (float dx : {1.f, 2.f, 3.f}) sdl(SDL_EVENT_MOUSE_MOTION, {pb.x + 5 + dx, pb.y + 5});
    CHECK(plainMoves == 3);
    sdl(SDL_EVENT_MOUSE_BUTTON_UP, {pb.x + 8, pb.y + 5});
    // A control hidden mid-drag takes no more of it.
    sdl(SDL_EVENT_MOUSE_BUTTON_DOWN, cap);
    const auto before = calls.size();
    sdl(SDL_EVENT_MOUSE_MOTION, {cap.x, cap.y - 50});
    root.releaseWithin(&fader);
    CHECK_FALSE(root.motionPending());
    root.frame(false);
    REQUIRE(calls.size() == before + 1);
    CHECK(calls.back().second == Gesture::End);
}

TEST_CASE("rich text wraps across runs, keeps the spaces between them and grows with its lines") {
    REQUIRE_GL();
    Root root(*fixture().window, fixture().fonts, Theme::dark());
    auto content = std::make_unique<Node>("root");
    content->layout.dir = Layout::Dir::Row;
    content->layout.align = Layout::Align::Start;
    auto& column = content->emplace<Node>("column");
    column.layout.dir = Layout::Dir::Column;
    column.layout.width = SizeRule::fixed(300);
    auto& text = column.emplace<RichText>(
        "rich", std::vector<TextRun>{{"The ", Font::Ui, "ink"},
                                     {"Canary Verb", Font::UiBold, "ink"},
                                     {" was running when it closed, and what follows is quiet.",
                                      Font::Ui, "ink-quiet"}});
    root.setContent(std::move(content));
    root.frame(false);
    CHECK(text.valueText() ==
          "The Canary Verb was running when it closed, and what follows is quiet.");
    const float wide = text.bounds().h;
    CHECK(wide > 0);
    // A narrower paragraph is taller.
    column.layout.width = SizeRule::fixed(120);
    root.relayout();
    root.frame(false);
    CHECK(text.bounds().h > wide);
    // A single word is a single line, of the height of one line of text.
    text.setRuns({{"Short", Font::UiBold, "ink"}});
    root.frame(false);
    CHECK(text.bounds().h < wide);
    CHECK(text.valueText() == "Short");
}
