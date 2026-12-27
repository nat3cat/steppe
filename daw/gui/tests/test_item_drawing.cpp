// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// How items are drawn: names, fades, colours, contrast, bodies and thumbnails.
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <functional>
#include <memory>
#include <vector>

#include "generated_media.h"
#include "gui_fixture.h"
#include "image_checks.h"
#include "mixer/meter_feed.h"
#include "supple/engine/app.h"
#include "supple/model/session.h"
#include "supple/model/source_mapping.h"
#include "supple/ui/root.h"
#include "supple/ui/text_field.h"
#include "supple/ui/widgets.h"
#include "supple/views/arrange.h"
#include "supple/views/envelope_edit.h"
#include "supple/views/follow_words.h"
#include "supple/views/item_body.h"
#include "supple/views/launcher.h"
#include "supple/views/mouse_map.h"
#include "test_support.h"
#include "views_fixture.h"

using namespace supple;
using namespace supple::gui::test::arrangement;

TEST_CASE("locked items are marked") {
    Gl& g = gl();
    if (!g.ok) return;
    auto build = [](bool locked) {
        model::Session s = model::Session::create();
        model::EditTxn txn(s, 1);
        model::Track track;
        track.type = model::StripType::Channel;
        track.parent = model::kMaster;
        track.name = "T";
        const model::Id tid = txn.create(track);
        txn.modify<model::Track>(model::kMaster,
                                 [&](model::Track& m) { m.children.push_back(tid); });
        model::Item item;
        item.track = tid;
        item.length = 4;
        item.locked = locked;
        item.fadeIn.length = 0.25;
        const model::Id iid = txn.create(item);
        const model::Id take = txn.create(model::Take{});
        txn.modify<model::Item>(iid, [&](model::Item& i) {
            i.takes.push_back(take);
            i.activeTake = take;
        });
        return requireValue(txn.commit());
    };
    peaks::PeakService peaks(std::filesystem::temp_directory_path() / "supple-arrange-lock-cache",
                             [](std::function<void()>) {});
    auto render = [&](const model::Session& s) {
        ui::Root root(*g.window, g.fonts, ui::Theme::dark());
        auto arrange = std::make_unique<views::ArrangeView>(
            peaks, [](const model::MediaSource&) { return std::filesystem::path{}; },
            views::TransportSource{});
        arrange->show(s);
        arrange->setViewport({0, 60, 0});
        arrange->setFollow(views::Follow::Off);
        root.setContent(std::move(arrange));
        root.damageAll();
        root.frame(false);
        return root.readBack();
    };
    const gui::Image plain = render(build(false));
    const gui::Image marked = render(build(true));
    std::size_t diff = 0;
    for (std::size_t i = 0; i < plain.rgba.size(); i += 4)
        if (std::abs(int(plain.rgba[i]) - int(marked.rgba[i])) > 8) ++diff;
    CHECK(diff > 0);  // the padlock paints somewhere
}

TEST_CASE("an item is called by its take, else by its audio file") {
    const OneItem named = oneItem("", "Verse 1", "audio/vox take 3.wav");
    CHECK(views::Lanes::itemLabel(named.session, *named.session.items.find(named.item)) ==
          "Verse 1");
    const OneItem unnamed = oneItem("", "", "audio/vox take 3.wav");
    CHECK(views::Lanes::itemLabel(unnamed.session, *unnamed.session.items.find(unnamed.item)) ==
          "vox take 3");
    // Either separator ends the folder, on every platform; a leading dot is
    // not an extension.
    const OneItem windows = oneItem("", "", "C:\\Audio\\kick.01.wav");
    CHECK(views::Lanes::itemLabel(windows.session, *windows.session.items.find(windows.item)) ==
          "kick.01");
    const OneItem hidden = oneItem("", "", "media/.take");
    CHECK(views::Lanes::itemLabel(hidden.session, *hidden.session.items.find(hidden.item)) ==
          ".take");
    // Nothing to call it by: the view falls back to the item's id.
    const OneItem bare = oneItem("", "", "");
    CHECK(views::Lanes::itemLabel(bare.session, *bare.session.items.find(bare.item)).empty());
}

TEST_CASE("an item's fades are drawn under its name bar, when it has one") {
    const ui::Rect tall{10, 20, 100, 70};
    CHECK(views::Lanes::hasNameBar(tall));
    const ui::Rect body = views::Lanes::fadeArea(tall);
    CHECK(body.x == tall.x);
    CHECK(body.w == tall.w);
    CHECK(body.y == tall.y + views::Lanes::kNameBar);
    CHECK(body.bottom() == tall.bottom());
    const ui::Rect compact{10, 20, 100, 22};  // a 24-unit row: no room for a bar
    CHECK_FALSE(views::Lanes::hasNameBar(compact));
    CHECK(views::Lanes::fadeArea(compact).y == compact.y);
    CHECK(views::Lanes::fadeArea(compact).h == compact.h);
}

TEST_CASE("an item takes its track's colour, or its strip type's without one") {
    const ui::Theme theme = ui::Theme::dark();
    const OneItem green = oneItem("green", "", "");
    const OneItem custom = oneItem("#102030", "", "");
    const OneItem plain = oneItem("", "", "");
    auto colorOf = [&](const OneItem& o) {
        return ui::packRgba(views::Lanes::itemColor(theme, *o.session.items.find(o.item),
                                                    o.session.tracks.find(o.track),
                                                    model::StripType::Channel));
    };
    CHECK(colorOf(green) == ui::packRgba(theme.color("track-green")));
    CHECK(colorOf(custom) == ui::packRgba(ui::Color::hex(0x102030)));
    CHECK(colorOf(plain) == ui::packRgba(theme.color("channel")));
    const model::Item bare;
    CHECK(ui::packRgba(views::Lanes::itemColor(theme, bare, nullptr, model::StripType::Master)) ==
          ui::packRgba(theme.color("master")));
    // An item's own colour (item.set {color}) comes before its track's; one
    // the theme does not know leaves the track's.
    model::Item own = *green.session.items.find(green.item);
    own.color = "violet";
    CHECK(ui::packRgba(views::Lanes::itemColor(theme, own, green.session.tracks.find(green.track),
                                               model::StripType::Channel)) ==
          ui::packRgba(theme.color("track-violet")));
    own.color = "#0a0b0c";
    CHECK(ui::packRgba(views::Lanes::itemColor(theme, own, green.session.tracks.find(green.track),
                                               model::StripType::Channel)) ==
          ui::packRgba(ui::Color::hex(0x0a0b0c)));
    own.color = "no such colour";
    CHECK(ui::packRgba(views::Lanes::itemColor(theme, own, green.session.tracks.find(green.track),
                                               model::StripType::Channel)) ==
          ui::packRgba(theme.color("track-green")));

    // And the picture follows: the name bar of an item on a green track is
    // green, on an uncoloured channel the channels' blue.
    Gl& g = gl();
    if (!g.ok) return;
    peaks::PeakService peaks(std::filesystem::temp_directory_path() / "supple-arrange-color-cache",
                             [](std::function<void()>) {});
    auto nameBarPixel = [&](const OneItem& o) {
        ui::Root root(*g.window, g.fonts, theme);
        auto arrange = std::make_unique<views::ArrangeView>(
            peaks, [](const model::MediaSource&) { return std::filesystem::path{}; },
            views::TransportSource{});
        views::ArrangeView* view = arrange.get();
        arrange->show(o.session);
        arrange->setViewport({0, 60, 0});
        arrange->setFollow(views::Follow::Off);
        root.setContent(std::move(arrange));
        root.damageAll();
        root.frame(false);
        const ui::Rect r = view->lanes().itemRect(0, *o.session.items.find(o.item));
        REQUIRE(views::Lanes::hasNameBar(r));
        const gui::Image image = root.readBack();
        const float ratio = static_cast<float>(image.width) / g.window->width();
        // Right of the label, in the middle of the bar.
        const auto x = static_cast<std::size_t>((r.x + r.w * 0.75f) * ratio);
        const auto y = static_cast<std::size_t>((r.y + views::Lanes::kNameBar / 2) * ratio);
        const std::size_t i = (y * static_cast<std::size_t>(image.width) + x) * 4;
        return std::array<int, 3>{image.rgba[i], image.rgba[i + 1], image.rgba[i + 2]};
    };
    const auto onGreen = nameBarPixel(green);
    const auto onPlain = nameBarPixel(plain);
    CHECK(onGreen[1] > onGreen[0]);  // green over red and blue
    CHECK(onGreen[1] > onGreen[2]);
    CHECK(onPlain[2] > onPlain[1]);  // blue over green and red
    CHECK(onPlain[2] > onPlain[0]);
}

TEST_CASE("an item's label goes with its name bar: with the bar above the view it is not drawn") {
    Gl& g = gl();
    if (!g.ok) return;
    peaks::PeakService peaks(std::filesystem::temp_directory_path() / "supple-arrange-label-cache",
                             [](std::function<void()>) {});
    // Two sessions alike but for the take's name, on enough rows to scroll.
    const OneItem wide = oneItem("green", "WWWWWWWWWW", "media/a.wav", 16);
    const OneItem thin = oneItem("green", "iiii", "media/a.wav", 16);
    auto render = [&](const OneItem& o, float scrollY) {
        ui::Root root(*g.window, g.fonts, ui::Theme::dark());
        auto arrange = std::make_unique<views::ArrangeView>(
            peaks, [](const model::MediaSource&) { return std::filesystem::path{}; },
            views::TransportSource{});
        views::ArrangeView* view = arrange.get();
        arrange->show(o.session);
        arrange->setFollow(views::Follow::Off);
        root.setContent(std::move(arrange));
        root.frame(false);
        view->setViewport({0, 60, scrollY});
        root.damageAll();
        root.frame(false);
        CHECK(view->viewport().scrollY == scrollY);  // the rows did scroll
        // The lanes only: the track panel shows the same name in both.
        const ui::Rect lanes = view->lanes().bounds();
        const gui::Image image = root.readBack();
        const float ratio = static_cast<float>(image.width) / g.window->width();
        std::vector<std::uint8_t> out;
        for (auto y = static_cast<std::size_t>(lanes.y * ratio);
             y < static_cast<std::size_t>(lanes.bottom() * ratio); ++y)
            for (auto x = static_cast<std::size_t>(lanes.x * ratio);
                 x < static_cast<std::size_t>(lanes.right() * ratio); ++x)
                for (std::size_t k = 0; k < 3; ++k)
                    out.push_back(
                        image.rgba[(y * static_cast<std::size_t>(image.width) + x) * 4 + k]);
        return out;
    };
    CHECK(render(wide, 0) != render(thin, 0));    // the bar is in view: the names show
    CHECK(render(wide, 30) == render(thin, 30));  // the bar is above it: no name on the body
}

TEST_CASE("a clip's label and musical content contrast with their own surfaces") {
    auto luminance = [](ui::Color c) {
        auto linear = [](float v) {
            return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
        };
        return 0.2126f * linear(c.r) + 0.7152f * linear(c.g) + 0.0722f * linear(c.b) + 0.05f;
    };
    auto contrast = [&](ui::Color a, ui::Color b) {
        return std::max(luminance(a), luminance(b)) / std::min(luminance(a), luminance(b));
    };
    for (auto design : ui::kDesigns) {
        const auto theme = ui::Theme::builtIn(design);
        for (const char* name : {"yellow", "red", "blue", "orange", "teal", "green", "violet",
                                 "grey", "#000000", "#ffffff", "#707070", "#005500", "#fcfbea"}) {
            INFO(theme.name() << " " << name);
            const auto tint = *theme.trackColor(name);
            const auto style = ui::clipStyle(theme, tint);
            const auto notes = views::Lanes::noteColor(theme, tint);
            CHECK(notes == style.content);
            CHECK(contrast(style.label, style.title) >= 4.5f);
            CHECK(contrast(notes, style.face) >= 3.0f);
            const auto muted = ui::clipStyle(theme, tint, true);
            CHECK(contrast(muted.label, muted.title) >= 4.5f);
        }
        // Sweep the neutral axis and a cube of project colours, including
        // literals on each side of the light/dark ink crossover.
        float labelMin = 21, contentMin = 21, mutedMin = 21;
        auto sample = [&](ui::Color tint) {
            for (bool muted : {true, false}) {
                const auto style = ui::clipStyle(theme, tint, muted);
                labelMin = std::min({labelMin, contrast(style.label, style.title),
                                     contrast(theme.on(style.face), style.face)});
                auto& quietest = muted ? mutedMin : contentMin;
                quietest = std::min(quietest, contrast(style.content, style.face));
            }
        };
        for (unsigned grey = 0; grey < 256; ++grey) sample(ui::Color::hex(grey * 0x010101));
        for (unsigned red = 0; red < 256; red += 17)
            for (unsigned green = 0; green < 256; green += 17)
                for (unsigned blue = 0; blue < 256; blue += 17)
                    sample(ui::Color::hex((red << 16) | (green << 8) | blue));
        CAPTURE(theme.name());
        CHECK(labelMin >= 4.5f);
        CHECK(contentMin >= 3.f);
        CHECK(mutedMin >= 2.f);
    }
}

TEST_CASE("a selected item's outline is set off from its body by a hairline of the ground") {
    Gl& g = gl();
    if (!g.ok) return;
    const ui::Theme theme = ui::Theme::dark();
    peaks::PeakService peaks(std::filesystem::temp_directory_path() / "supple-arrange-ring-cache",
                             [](std::function<void()>) {});
    const OneItem o = oneItem("orange", "Bass", "media/a.wav");  // a light clip face
    ui::Root root(*g.window, g.fonts, theme);
    auto arrange = std::make_unique<views::ArrangeView>(
        peaks, [](const model::MediaSource&) { return std::filesystem::path{}; },
        views::TransportSource{});
    views::ArrangeView* view = arrange.get();
    arrange->show(o.session);
    arrange->setViewport({0, 60, 0});
    arrange->setFollow(views::Follow::Off);
    root.setContent(std::move(arrange));
    view->installOverlay(root);
    view->gestures().select({o.item});
    root.damageAll();
    root.frame(false);
    const ui::Rect r = view->lanes().itemRect(0, *o.session.items.find(o.item));
    const gui::Image image = root.readBack();
    const float ratio = static_cast<float>(image.width) / g.window->width();
    auto brightness = [&](float x, float y) {
        const auto i =
            (static_cast<std::size_t>(y * ratio) * static_cast<std::size_t>(image.width) +
             static_cast<std::size_t>(x * ratio)) *
            4;
        return (image.rgba[i] + image.rgba[i + 1] + image.rgba[i + 2]) / 3;
    };
    const float y = r.y + r.h * 0.75f;  // under the name bar, clear of the label
    const int outline = brightness(r.x + 1.0f, y), hairline = brightness(r.x + 2.5f, y),
              body = brightness(r.x + 6.0f, y);
    CHECK(outline > body + 40);  // the outline is brighter than the body
    CHECK(hairline < body);      // and a darker line lies between them
    CHECK(hairline < outline - 80);
}

// --- golden images ------------------------------------------------------------------

TEST_CASE("golden: items with fades, muted items and multi-take items") {
    Gl& g = gl();
    if (!g.ok) return;
    ui::Root root(*g.window, g.fonts, ui::Theme::dark());
    views::ArrangeView* arrange = mount(root);
    arrange->installOverlay(root);
    arrange->setFollow(views::Follow::Off);
    arrange->setPlayhead(2.0);
    views::Viewport v;
    v.startSeconds = 0;
    v.pixelsPerSecond = 40;
    arrange->setViewport(v);
    settle(root, arrange->lanes());
    golden(root, "arrange-items.png");
}

// A comp: the middle third of a two-take item plays
// its other take; each seam is a line across the pieces with a notch at its
// foot, over the two crossfade curves. Undone after, for the other goldens.
TEST_CASE("golden: a comp's seams") {
    Gl& g = gl();
    if (!g.ok) return;
    Session& s = session6();
    if (!s.app) return;
    std::optional<model::Id> it;
    for (const auto& e : s.app->head().items)
        if (e.value->takes.size() == 2 && !e.value->locked && !it) it = e.id;
    REQUIRE(it);
    const model::Item item = *s.app->head().items.find(*it);
    const std::size_t heard = static_cast<std::size_t>(
        std::find(item.takes.begin(), item.takes.end(), *item.activeTake) - item.takes.begin());
    auto args = json::Value::object({{"item", it->str()}});
    auto span = json::Value::object({{"from", item.position + item.length / 3},
                                     {"to", item.position + 2 * item.length / 3},
                                     {"index", static_cast<std::int64_t>(1 - heard)}});
    args["spans"] = json::Value::array();
    args["spans"].push_back(span);
    args["crossfade"] = 0.25;  // wide enough to see at this zoom
    const cmd::Origin origin{cmd::Origin::Type::Ui, "gui", {}};
    REQUIRE(s.dispatcher->execute({"take.comp", args, origin}));
    {
        ui::Root root(*g.window, g.fonts, ui::Theme::dark());
        views::ArrangeView* arrange = mount(root);
        arrange->installOverlay(root);
        arrange->setFollow(views::Follow::Off);
        const auto row = arrange->trackLayout().indexOf(item.track);
        REQUIRE(row);
        CHECK(arrange->lanes().compSeams(*row).size() == 2);
        views::Viewport v;
        v.startSeconds = s.app->head().timeMap->secondsAt(item.position) - 0.5;
        v.pixelsPerSecond = 28;  // the whole item: both seams
        arrange->setViewport(v);
        settle(root, arrange->lanes());
        golden(root, "arrange-comp.png");
    }
    REQUIRE(s.dispatcher->execute({"history.undo", json::Value::object(), origin}));
    CHECK(s.app->head().items.find(*it));
}

TEST_CASE("a following take's body draws each heard note where it sounds, in the window") {
    Gl& g = gl();
    if (!g.ok) return;
    // Two notes written, heard in two passes (four occurrences) at song beats
    // 8, 9, 10 and 11 of an item starting at beat 8; the window shows its
    // beats 1 to 4.
    const ui::Rect cell{10, 0, 100, 40};
    model::MidiSource source;
    source.sequence.ppq = 960;
    source.sequence.length = 1920;
    source.sequence.notes.push_back({0, 480, 0, 60, 96, 0});
    source.sequence.notes.push_back({960, 480, 0, 64, 96, 0});
    model::Take take;
    std::vector<model::SoundingNote> heard;
    for (int pass = 0; pass < 2; ++pass)
        for (std::uint32_t i = 0; i < 2; ++i) {
            model::SoundingNote o{};
            o.note = i;
            o.pass = pass;
            o.songBeat = 8.0 + 2.0 * pass + i;
            o.written = i == 0 ? 60 : 64;
            o.sounds.pitch = o.written + 2;  // a tone up
            heard.push_back(o);
        }
    views::MidiWindow window;
    window.xAt = [&](double beat) { return cell.x + static_cast<float>(beat * 25); };
    window.length = 4;
    window.from = 0;
    window.to = 4;
    window.end = cell.right();
    auto notes = requireValue(ui::RectRenderer::create());
    CHECK(views::drawSoundingBody(notes, cell, heard, take, source, window, 8.0, 0xffffffffu, 0) ==
          4);
    window.from = 1.5;  // the occurrences ending by then are out of view
    CHECK(views::drawSoundingBody(notes, cell, heard, take, source, window, 8.0, 0xffffffffu, 0) ==
          2);
    CHECK(views::drawSoundingBody(notes, cell, {}, take, source, window, 8.0, 0xffffffffu, 0) == 0);
    CHECK(notes.count() == 6);
}

TEST_CASE("a following take's mark: the Follow arrow and its own key where it starts") {
    model::Take take;
    CHECK(views::takeFollowMark(take).empty());  // it does not follow
    model::ContextPoint key;
    key.beat = 0;
    key.type = model::ContextType::Key;
    key.tonic = "D";
    key.scale = "minor";
    take.context = {key};
    CHECK(views::takeFollowMark(take).empty());  // a context alone is not following
    take.follow = model::ClipFollow::Key;
    CHECK(views::takeFollowMark(take) == std::string(views::kFollowMark) + "Dm");
    // Its key where the content starts: a slip past a change reads the later key.
    model::ContextPoint later = key;
    later.beat = 4;
    later.tonic = "G";
    later.scale = "major";
    take.context.push_back(later);
    take.startOffset = 5;
    CHECK(views::takeFollowMark(take) == std::string(views::kFollowMark) + "G");
}

TEST_CASE("item bodies draw from a take and a content window, without an item") {
    Gl& g = gl();
    if (!g.ok) return;
    // A cell 100 units wide showing four beats, as a clip cell will: a
    // one-beat take with an eighth note, looped, gives a note per beat.
    const ui::Rect cell{10, 0, 100, 40};
    model::MidiSource source;
    source.sequence.ppq = 960;
    source.sequence.length = 960;
    source.sequence.notes.push_back({0, 480, 0, 60, 96, 0});
    model::Take take;
    views::MidiWindow window;
    window.xAt = [&](double beat) { return cell.x + static_cast<float>(beat * 25); };
    window.length = 4;
    window.from = 0;
    window.to = 4;
    window.end = cell.right();
    window.loop = true;
    auto notes = requireValue(ui::RectRenderer::create());
    CHECK(views::drawMidiBody(notes, cell, take, source, window, 0xffffffffu, 0) == 4);
    window.from = 2;  // half of it in view
    CHECK(views::drawMidiBody(notes, cell, take, source, window, 0xffffffffu, 0) == 2);
    window.loop = false;  // once: the one note, out of view now
    CHECK(views::drawMidiBody(notes, cell, take, source, window, 0xffffffffu, 0) == 0);
    CHECK(notes.count() == 6);
    // Two seconds of stereo across the same cell: a column per unit and
    // channel, only where the frame's clip reaches.
    audio::AudioData audio;
    audio.sampleRate = 48000;
    audio.channels.assign(2, std::vector<float>(96000, 0.25f));
    const peaks::Pyramid pyramid = peaks::Pyramid::build(audio);
    views::AudioWindow seconds{[&](float x) { return static_cast<double>(x - cell.x) / 50.0; },
                               50.0, false};
    auto strips = requireValue(ui::StripRenderer::create());
    ui::GlFrame frame;
    frame.width = 200;
    frame.height = 100;
    frame.clip = {0, 0, 200, 100};
    CHECK(views::drawAudioBody(strips, frame, cell, pyramid, take, seconds, 1.0f, 0xffffffffu) ==
          200);
    frame.clip = {0, 0, 60, 100};
    CHECK(views::drawAudioBody(strips, frame, cell, pyramid, take, seconds, 1.0f, 0xffffffffu) ==
          100);
}

TEST_CASE("visible source passes preserve offset and rate with a bounded iteration count") {
    model::SourceBeatMapping map{2, 2, 8};
    CHECK(map.itemBeat(4) == doctest::Approx(1));
    CHECK(map.itemBeat(4, 2) == doctest::Approx(9));
    CHECK(map.visibleOrigins(20, true, 8, 10) == std::vector<double>{7});
    CHECK(model::visibleLoopPasses(0, 1e9, 4, true, 100000, 100008) ==
          std::vector<double>{100000, 100004, 100008});
    CHECK(model::visibleLoopPasses(0, 100, 0.001, true, 0, 100, 10).size() == 10);
    CHECK(model::visibleLoopPasses(0, 1, 1e-300, true, 0.5, 0.6).size() <= 1);
    model::SourceBeatMapping crossing{0, 1, 4};
    CHECK(crossing.visibleOrigins(8, true, 0, 8, 0.5) == std::vector<double>{-4, 0, 4});
    CHECK(crossing.visibleOrigins(8, true, 4, 8, 0.5) == std::vector<double>{0, 4});
    CHECK(crossing.visibleOrigins(8, true, 0, 8, 100) == std::vector<double>{-4, 0, 4});
    CHECK(crossing.visibleOrigins(1e9, true, 100000, 100008, 0.5) ==
          std::vector<double>{99996, 100000, 100004, 100008});
    crossing.offset = 3.5;
    CHECK(crossing.visibleOrigins(3, true, 0, 3, 0.5) == std::vector<double>{-3.5, 0.5});
    CHECK(crossing.shownPass(true) == 0);
    CHECK(crossing.shownShift(true) == 0);
    crossing.offset = -4.5;  // before the source: within the pass before the last one there
    CHECK(crossing.sourceOffset(true) == 3.5);
    CHECK(crossing.visibleOrigins(3, true, 0, 3, 0.5) == std::vector<double>{-3.5, 0.5});
    CHECK(crossing.shownPass(true) == 1);  // from 0.5 on
    CHECK(crossing.shownShift(true) == -4);
    CHECK(crossing.sourceOffset(false) == -4.5);
    CHECK(crossing.shownShift(false) == 0);
    crossing = {0, 2, 4};
    CHECK(crossing.visibleOrigins(8, true, 0, 8, 0.25) == std::vector<double>{-2, 0, 2, 4, 6});
    crossing = {0, 1, 1e-5};
    CHECK(crossing.visibleOrigins(1e9, true, 0, 1e9, 1).size() == 8192);
    map.rate = 0;
    CHECK(map.visibleOrigins(20, true, 8, 10).empty());
}

TEST_CASE(
    "MIDI thumbnails chase source-crossing tails and exclude loop starts outside the source") {
    Gl& g = gl();
    REQUIRE(g.ok);
    model::EditTxn build(model::Session::create(), 1);
    model::Track track;
    track.parent = model::kMaster;
    const auto tid = build.create(track);
    build.modify<model::Track>(model::kMaster, [&](auto& master) { master.children = {tid}; });
    model::MidiSource midi;
    midi.sequence.ppq = 960;
    midi.sequence.length = 4 * 960;
    midi.sequence.notes = {{3360, 960, 0, 72, 127, 0}};
    const auto source = build.create(midi);
    model::Take take;
    take.source = source;
    const auto takeId = build.create(take);
    model::Item item;
    item.track = tid;
    item.length = 8;
    item.loop = true;
    item.takes = {takeId};
    item.activeTake = takeId;
    const auto itemId = build.create(item);
    auto committed = requireValue(build.commit());
    peaks::PeakService peaks(std::filesystem::temp_directory_path() /
                                 ("supple-thumbnail-cache-" + std::to_string(testProcessId())),
                             [](std::function<void()>) {});
    auto draw = [&](const model::Session& session, double start, double zoom, std::size_t notes) {
        ui::Root root(*g.window, g.fonts, ui::Theme::dark());
        auto owned = std::make_unique<views::ArrangeView>(peaks, views::ArrangeView::Resolve{});
        auto* view = owned.get();
        view->show(session);
        view->setViewport({start, zoom, 0});
        root.setContent(std::move(owned));
        root.frame(false);
        CHECK(view->lanes().stats().notes == notes);
        return root.readBack();
    };
    // Playback's 4-beat source: the previous note is held from 0 through .5,
    // followed by notes at 3.5..4.5 and 7.5..8 (clipped at the item's end).
    const auto canonical = draw(committed, 0, 160, 3);
    draw(committed, 2, 160, 2);  // scroll to beat 4: chase the tail from pass 0
    for (double offset : {4., 12., 400.}) {
        model::EditTxn txn(committed, 2);
        txn.modify<model::Take>(takeId, [&](auto& tk) { tk.startOffset = offset; });
        auto edited = requireValue(txn.commit());
        const auto image = draw(edited, 0, 160, 3);
        CHECK((image.rgba == canonical.rgba));
    }
    {
        model::EditTxn txn(committed, 2);
        txn.modify<model::Take>(takeId, [](auto& tk) { tk.playrate = 2; });
        auto edited = requireValue(txn.commit());
        draw(edited, 0, 160, 5);
    }
    {
        model::EditTxn txn(committed, 2);
        txn.modify<model::MidiSource>(source, [](auto& src) {
            src.sequence.notes.push_back({3840, 960, 0, 0, 127, 0});
            src.sequence.notes.push_back({4800, 960, 0, 127, 127, 0});
        });
        auto edited = requireValue(txn.commit());
        const auto image = draw(edited, 0, 160, 3);
        CHECK((image.rgba == canonical.rgba));  // also exclude these pitches from scaling
        model::EditTxn noLoop(edited, 3);
        noLoop.modify<model::Item>(itemId, [](auto& it) { it.loop = false; });
        auto plain = requireValue(noLoop.commit());
        draw(plain, 2.25, 160, 2);  // nonlooping notes beyond source length still play
    }
    {
        model::EditTxn txn(committed, 2);
        txn.modify<model::Take>(takeId, [](auto& tk) { tk.startOffset = 3.5; });
        txn.modify<model::Item>(itemId, [](auto& it) { it.length = 3; });
        txn.modify<model::MidiSource>(source, [](auto& src) {
            src.sequence.notes.insert(src.sequence.notes.begin(), {0, 480, 0, 72, 127, 0});
        });
        auto edited = requireValue(txn.commit());
        draw(edited, 0, 160, 2);  // include the offset's final partial source cycle
    }
    {
        model::EditTxn txn(committed, 2);
        txn.modify<model::MidiSource>(source, [](auto& src) { src.sequence.length = 0; });
        auto edited = requireValue(txn.commit());
        draw(edited, 0, 160, 1);  // playback uses one pass when no loop length exists
    }

    {
        model::EditTxn txn(committed, 2);
        txn.modify<model::MidiSource>(source, [](auto& src) {
            src.sequence.length = 1;
            src.sequence.notes = {{0, 2, 0, 72, 127, 0}};
        });
        txn.modify<model::Item>(itemId, [](auto& it) { it.length = 100; });
        auto edited = requireValue(txn.commit());
        draw(edited, 0, 1, 8192);  // keep the pass/glyph drawing budget
    }
}
