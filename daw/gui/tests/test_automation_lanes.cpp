// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Automation lanes: which rows there are, their titles, scales, curves and
// modulation bands, and the edits of points.
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include <cmath>
#include <cstring>
#include <filesystem>
#include <functional>
#include <memory>
#include <tuple>
#include <vector>

#include "generated_media.h"
#include "gui_fixture.h"
#include "image_checks.h"
#include "mixer/meter_feed.h"
#include "shell/ui_persistence.h"
#include "supple/engine/app.h"
#include "supple/model/session.h"
#include "supple/ui/root.h"
#include "supple/ui/text_field.h"
#include "supple/ui/widgets.h"
#include "supple/views/arrange.h"
#include "supple/views/envelope_edit.h"
#include "supple/views/envelope_lane.h"
#include "supple/views/launcher.h"
#include "supple/views/mouse_map.h"
#include "views_fixture.h"

using namespace supple;
using namespace supple::gui::test::arrangement;

TEST_CASE("an automation lane draws its curve in its track's colour, or its strip type's") {
    const ui::Theme theme = ui::Theme::dark();
    CHECK(ui::packRgba(views::Lanes::trackColor(theme, nullptr, model::StripType::Buss)) ==
          ui::packRgba(theme.color("buss")));
    Gl& g = gl();
    if (!g.ok) return;
    peaks::PeakService peaks(std::filesystem::temp_directory_path() / "supple-arrange-env-cache",
                             [](std::function<void()>) {});
    // The pixels of the volume lane's row near `want` and near `other`.
    auto count = [&](const std::string& trackColor, ui::Color want, ui::Color other) {
        OneItem o = oneItem(trackColor, "", "");
        {
            model::EditTxn txn(o.session, 2);
            model::Envelope env;
            env.target = {o.track, "volume"};
            env.points = {{0.0, -6.0}, {4.0, 0.0}, {8.0, -12.0}};
            txn.create(env);
            auto committed = requireValue(txn.commit());
            o.session = committed;
        }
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
        REQUIRE(view->trackLayout().rowCount() >= 2);
        REQUIRE(view->trackLayout().rows()[1].lane());
        const ui::Rect lane = view->lanes().rowRect(1);
        const gui::Image image = root.readBack();
        const float ratio = static_cast<float>(image.width) / g.window->width();
        auto matches = [](const unsigned char* px, ui::Color c) {
            return std::abs(px[0] - c.r * 255) < 12 && std::abs(px[1] - c.g * 255) < 12 &&
                   std::abs(px[2] - c.b * 255) < 12;
        };
        std::pair<int, int> n{0, 0};
        for (auto y = static_cast<std::size_t>(lane.y * ratio);
             y < static_cast<std::size_t>(lane.bottom() * ratio); ++y)
            for (auto x = static_cast<std::size_t>((lane.x + 20) * ratio);
                 x < static_cast<std::size_t>(lane.right() * ratio); ++x) {
                const unsigned char* px =
                    &image.rgba[(y * static_cast<std::size_t>(image.width) + x) * 4];
                n.first += matches(px, want);
                n.second += matches(px, other);
            }
        return n;
    };
    const auto green = count("green", theme.color("track-green"), theme.color("channel"));
    CHECK(green.first > 50);
    CHECK(green.second == 0);
    const auto plain = count("", theme.color("channel"), theme.color("track-green"));
    CHECK(plain.first > 50);
    CHECK(plain.second == 0);
}

TEST_CASE(
    "an automation lane kept in seconds draws its points on its curve, as one in beats does") {
    Gl& g = gl();
    if (!g.ok) return;
    peaks::PeakService peaks(std::filesystem::temp_directory_path() / "supple-arrange-env-cache",
                             [](std::function<void()>) {});
    const auto draw = [&](model::Timebase timebase) {
        OneItem o = oneItem("green", "", "");
        model::EditTxn txn(o.session, 2);
        model::Envelope env;
        env.target = {o.track, "volume"};
        env.timebase = timebase;
        env.points = {{0.0, -6.0}, {4.0, 0.0}, {8.0, -12.0}};
        if (timebase == model::Timebase::Time)
            for (auto& point : env.points) point.pos = o.session.timeMap->secondsAt(point.pos);
        txn.create(env);
        const model::Session session = requireValue(txn.commit());
        ui::Root root(*g.window, g.fonts, ui::Theme::dark());
        auto arrange = std::make_unique<views::ArrangeView>(
            peaks, [](const model::MediaSource&) { return std::filesystem::path{}; },
            views::TransportSource{});
        arrange->show(session);
        arrange->setViewport({0, 60, 0});
        root.setContent(std::move(arrange));
        root.damageAll();
        root.frame(false);
        gui::test::snapshot(
            root, timebase == model::Timebase::Time ? "lane-seconds.png" : "lane-beats.png");
        return root.readBack().rgba;
    };
    CHECK(draw(model::Timebase::Time) == draw(model::Timebase::Beats));
}

TEST_CASE("mixer curves retain their anchors in elapsed time on either side of a drawing") {
    model::EditTxn t(model::Session::create(), 1);
    t.create(model::TempoPointObj{4, 60, false});
    model::Envelope env;
    env.target = {model::kMaster, "volume"};
    env.points = {{0, 0, model::PointShape::Slow}, {8, -18}};
    auto id = t.create(env);
    model::AutomationItem ai;
    ai.envelope = id;
    ai.position = 1;
    ai.length = ai.sourceLength = 2;
    ai.points = {{0, -14}, {2, -6}};
    t.create(ai);
    const auto s = requireValue(t.commit());
    views::EnvelopeCurve curve(s, id, views::EnvScale{});
    CHECK(curve.valueAt(4, 0) == doctest::Approx(-18. * 7. / 27.));  // 2 s of 6 s
    CHECK(curve.valueAt(2, 0) == doctest::Approx(-10.));
    CHECK(curve.valueAt(3, 0) == doctest::Approx(-18. * .15625));
    CHECK(curve.valueAt(0.5, 0) == doctest::Approx(-18. * (3. - 2. / 24.) / (24. * 24.)));
}

TEST_CASE("automation drawing samples playback boundaries without expanding loops") {
    model::EditTxn txn(model::Session::create(), 1);
    model::Envelope env;
    env.target = {model::kMaster, "volume"};
    bool normalized = false, loop = true;
    SUBCASE("empty underlying envelope") {}
    SUBCASE("underlying envelope") { env.points = {{0, 0, model::PointShape::Slow}, {30, 10}}; }
    SUBCASE("nonlooping source") { loop = false; }
    SUBCASE("normalized plugin domain") {
        normalized = true;
        env.points = {{0, 1, model::PointShape::Slow}, {30, 10}};
    }
    const auto id = txn.create(env);
    model::AutomationItem item;
    item.envelope = id;
    item.position = 4;
    item.length = 9.5;
    item.sourceLength = 4;
    item.loop = loop;
    item.points = {{0, 2, model::PointShape::Slow}, {1, 8, model::PointShape::Square}, {3, 4}};
    item.baseline = 2;
    item.amplitude = 0.5;
    const auto ai = txn.create(item);
    auto session = txn.preview();
    views::EnvScale scale;
    if (normalized) {
        auto spec = std::make_shared<params::DescribedParam>();
        spec->spec.min = 1;
        spec->spec.max = 10;
        spec->spec.curve = {params::CurveKind::Log};
        scale.kind = views::EnvScale::Kind::Plugin;
        scale.param = spec;
    }
    auto expanded = model::effectivePoints(session, id), drawn = env.points;
    if (normalized)
        for (auto* points : {&expanded, &drawn})
            for (auto& point : *points) point.value = scale.toNorm(point.value);
    views::EnvelopeCurve curve(session, id, scale);
    for (int i = 0; i <= 160; ++i) {
        const double beat = i * 0.125;
        INFO(beat);
        // Around the item the original segment goes on.
        const bool original = !drawn.empty() && (beat < 4 || beat >= 13.5);
        const double value = model::pointsValueAt(original ? drawn : expanded, beat,
                                                  normalized ? scale.toNorm(0) : 0);
        CHECK(curve.valueAt(beat, 0) ==
              doctest::Approx(normalized ? scale.fromNorm(value) : value));
    }
    txn.modify<model::AutomationItem>(ai, [](auto& x) { x.length = 1e9; });
    views::EnvelopeCurve huge(txn.preview(), id, scale);
    if (loop) CHECK(huge.valueAt(100000004.5, 0) == doctest::Approx(curve.valueAt(4.5, 0)));
    txn.modify<model::AutomationItem>(ai, [](auto& x) { x.sourceLength = 1e-300; });
    views::EnvelopeCurve tiny(txn.preview(), id, scale);
    CHECK(std::isfinite(tiny.valueAt(1e8, 0)));
}

TEST_CASE("a lane's curve taken in for the beats in view is the whole curve there") {
    for (const bool plugin : {false, true})
        for (const bool drawn : {false, true})
            for (const auto timebase : {model::Timebase::Beats, model::Timebase::Time}) {
                CAPTURE(plugin);
                CAPTURE(drawn);
                CAPTURE(timebase == model::Timebase::Time);
                model::EditTxn txn(model::Session::create(), 1);
                txn.create(model::TempoPointObj{8, 60, false});
                model::Envelope env;
                env.target = {model::kMaster, "volume"};
                env.timebase = timebase;
                for (int i = 0; i < 400; ++i)
                    env.points.push_back({i * 0.1, double(i * 7 % 23), model::PointShape::Slow});
                const auto id = txn.create(env);
                if (drawn)
                    for (const double at : {2.0, 9.0, 30.0}) {
                        model::AutomationItem item;
                        item.envelope = id;
                        item.position = at;
                        item.length = item.sourceLength = 3;
                        item.points = {{0, 1}, {1.5, 9}, {3, 2}};
                        txn.create(item);
                    }
                const auto session = txn.preview();
                views::EnvScale scale;
                if (plugin) scale.kind = views::EnvScale::Kind::Plugin;
                const views::EnvelopeCurve whole(session, id, scale);
                for (const auto [from, to] :
                     {std::pair{0., 1.}, std::pair{3.3, 14.2}, std::pair{10., 11.}, {25., 60.}}) {
                    const views::EnvelopeCurve seen(session, id, scale, {from, to});
                    for (int i = 0; i <= 64; ++i) {
                        const double beat = from + (to - from) * i / 64;
                        CAPTURE(beat);
                        CHECK(seen.valueAt(beat, 0) == whole.valueAt(beat, 0));
                    }
                }
            }
}

TEST_CASE("plugin automation drawing interpolates logarithmic parameters in normalized units") {
    model::EditTxn txn(model::Session::create(), 1);
    model::Envelope env;
    env.target = {model::kMaster, "volume"};
    env.points = {{0, 100}, {4, 10000}};
    const auto id = txn.create(env);
    auto spec = std::make_shared<params::DescribedParam>();
    spec->spec.min = 100;
    spec->spec.max = 10000;
    spec->spec.curve = {params::CurveKind::Log};
    views::EnvScale scale;
    scale.kind = views::EnvScale::Kind::Plugin;
    scale.param = spec;
    views::EnvelopeCurve curve(txn.preview(), id, scale);
    CHECK(curve.valueAt(2, 100) == doctest::Approx(1000));
    scale.normalizedInterpolation = false;
    views::EnvelopeCurve plain(txn.preview(), id, scale);
    CHECK(plain.valueAt(2, 100) == doctest::Approx(5050));
}

TEST_CASE("behind an automation item cut short a lane holds the value the item ended with") {
    model::EditTxn txn(model::Session::create(), 1);
    model::Envelope env;
    env.target = {model::kMaster, "volume"};
    const auto id = txn.create(env);
    model::AutomationItem item;
    item.envelope = id;
    item.position = 4;
    item.length = 2;
    item.sourceLength = 4;
    item.points = {{0, 100}, {4, 10000}};
    txn.create(item);
    auto spec = std::make_shared<params::DescribedParam>();
    spec->spec.min = 100;
    spec->spec.max = 10000;
    spec->spec.curve = {params::CurveKind::Log};
    views::EnvScale scale;
    scale.kind = views::EnvScale::Kind::Plugin;
    scale.param = spec;
    const views::EnvelopeCurve curve(txn.preview(), id, scale);
    CHECK(curve.valueAt(5.999, 100) == doctest::Approx(1000).epsilon(0.01));
    CHECK(curve.valueAt(7, 100) == doctest::Approx(1000));
    CHECK(curve.valueAt(0, 500) == doctest::Approx(100));
}

TEST_CASE("a plug-in parameter's lane is titled with its effect and the parameter's name") {
    model::EditTxn txn(model::Session::create(), 1);
    model::FxInstance fx;
    fx.plugin.id = "com.example.synth";
    fx.plugin.name = "Marram";
    const auto synth = txn.create(fx);
    fx.label = "Lead";
    const auto labelled = txn.create(fx);
    model::Track tr;
    tr.parent = model::kMaster;
    tr.chain = {synth, labelled};
    const auto track = txn.create(tr);
    txn.modify<model::Track>(model::kMaster, [&](auto& m) { m.children.push_back(track); });
    auto s = requireValue(txn.commit());
    model::Envelope env;
    env.target = {synth, "filter1.cutoff"};
    // Described (the lane's scale): the name the plug-in gives it.
    auto described = std::make_shared<params::DescribedParam>();
    described->key = "filter1.cutoff";
    described->name = "Filter 1 Cutoff";
    views::EnvScale scale;
    scale.kind = views::EnvScale::Kind::Plugin;
    scale.param = described;
    CHECK(views::envTitle(env, s, &scale) == "Marram \u00b7 Filter 1 Cutoff");
    // Not described: the key, still after the effect's name.
    CHECK(views::envTitle(env, s) == "Marram \u00b7 filter1.cutoff");
    // The effect's own label wins over the plug-in's name.
    env.target = {labelled, "filter1.cutoff"};
    CHECK(views::envTitle(env, s, &scale) == "Lead \u00b7 Filter 1 Cutoff");
}

TEST_CASE("playrate envelope scale: logarithmic ratios, unity and bounded editing") {
    model::Envelope env;
    env.target = {model::kMaster, "playrate"};
    const auto scale = views::envScale(env);
    REQUIRE(scale);
    CHECK(scale->kind == views::EnvScale::Kind::Playrate);
    CHECK(scale->reference() == 1);
    CHECK(scale->toNorm(0.25) == 0);
    CHECK(scale->toNorm(1) == 0.5);
    CHECK(scale->toNorm(4) == 1);
    CHECK(scale->fromNorm(-1) == 0.25);
    CHECK(scale->fromNorm(2) == 4);
    CHECK(scale->text(1) == "1.000x");
    CHECK(views::envTitle(env) == "Playrate");
    CHECK(views::envUnit(env, *scale) == "playrate");
    for (double value : {0.25, 0.5, 0.75, 1.0, 1.5, 2.0, 4.0})
        CHECK(scale->fromNorm(scale->toNorm(value)) == doctest::Approx(value));
    const std::vector<model::EnvPoint> points{{0, 1}, {4, 2}};
    const auto moved = views::movePoints(points, points, 0, 2, *scale);
    for (const auto& point : moved.points) CHECK(point.value == 4);
    env.target.object = {model::Kind::Track, 1};
    CHECK_FALSE(views::envScale(env));
    env.target.object = {model::Kind::Route, 0};
    CHECK_FALSE(views::envScale(env));
}

TEST_CASE("a master's lane: armed or holding items, above its automation lanes") {
    model::EditTxn txn(model::Session::create(), 1);
    model::Track track;
    track.parent = model::kMaster;
    const auto child = txn.create(track);
    track.type = model::StripType::Buss;
    const auto buss = txn.create(track);
    txn.modify<model::Track>(model::kMaster,
                             [&](auto& master) { master.children = {child, buss}; });
    model::Envelope env;
    env.target = {model::kMaster, "volume"};
    env.points = {{0, 0}};
    const auto masterEnv = txn.create(env);
    auto s = txn.commit().value();
    views::TrackLayout layout;
    REQUIRE(layout.show(s));
    auto checkNumbers = [&] {
        REQUIRE(layout.indexOf(child));
        REQUIRE(layout.indexOf(buss));
        CHECK(layout.rows()[*layout.indexOf(child)].number == 1);
        CHECK(layout.rows()[*layout.indexOf(buss)].number == 2);
        if (auto row = layout.indexOf(model::kMaster)) CHECK(layout.rows()[*row].number == 0);
        REQUIRE(layout.indexOfEnv(masterEnv));
        CHECK(layout.rows()[*layout.indexOfEnv(masterEnv)].number == 0);
    };
    CHECK_FALSE(layout.indexOf(model::kMaster));
    CHECK(layout.indexOfEnv(masterEnv) == 0);
    checkNumbers();
    // Armed: the master's row first, its lanes, then its children at depth 0.
    model::EditTxn arm(s, 2);
    arm.modify<model::Track>(model::kMaster, [](auto& m) { m.record.armed = true; });
    auto armed = arm.commit().value();
    const auto armChanges = arm.changes();
    REQUIRE(layout.show(armed));
    CHECK(layout.indexOf(model::kMaster) == 0);
    checkNumbers();
    CHECK(layout.indexOfEnv(masterEnv) == 1);
    CHECK(layout.indexOf(child) == 2);
    CHECK(layout.rows()[2].depth == 0);
    // Disarmed with a print: the lane stays; without either it goes.
    model::EditTxn print(armed, 3);
    print.modify<model::Track>(model::kMaster, [](auto& m) { m.record.armed = false; });
    model::Take take;
    const auto tk = print.create(take);
    model::Item item;
    item.track = model::kMaster;
    item.length = 1;
    item.takes = {tk};
    item.activeTake = tk;
    const auto it = print.create(item);
    auto printed = print.commit().value();
    const auto printChanges = print.changes();
    layout.show(printed);
    CHECK(layout.indexOf(model::kMaster) == 0);
    checkNumbers();
    model::EditTxn gone(printed, 4);
    gone.remove<model::Item>(it);
    gone.remove<model::Take>(tk);
    auto plain = gone.commit().value();
    const auto goneChanges = gone.changes();
    REQUIRE(layout.show(plain));
    CHECK_FALSE(layout.indexOf(model::kMaster));
    checkNumbers();
}

TEST_CASE("an automation lane follows its rack, its take's item and its send to another track") {
    model::EditTxn build(model::Session::create(), 1);
    model::Track track;
    track.parent = model::kMaster;
    const auto first = build.create(track), second = build.create(track);
    build.modify<model::Track>(model::kMaster,
                               [&](auto& master) { master.children = {first, second}; });
    model::Rack rack;
    rack.track = first;
    const auto rackId = build.create(rack);
    model::RackModule module;
    module.rack = rackId;
    module.type = "vca";
    const auto knob = build.create(module);
    model::FxInstance effect;
    effect.plugin.id = "test.delay";
    const auto fx = build.create(effect);
    model::Take take;
    take.chain = {fx};
    const auto takeId = build.create(take);
    model::Item item;
    item.track = first;
    item.length = 1;
    item.takes = {takeId};
    item.activeTake = takeId;
    const auto itemId = build.create(item);
    model::Route send;
    send.from.track = first;
    send.to.track = model::kMaster;
    const auto route = build.create(send);
    std::vector<model::Id> lanes;
    for (const model::EnvTarget& target :
         {model::EnvTarget{knob, "level"}, {fx, "time"}, {route, "volume"}}) {
        model::Envelope env;
        env.target = target;
        env.points = {{0, 0}};
        lanes.push_back(build.create(env));
    }
    views::TrackLayout layout;
    layout.pluginScales = [](const model::Envelope&) { return std::optional(views::EnvScale{}); };
    model::Session now = build.preview();
    std::uint64_t version = now.version;
    REQUIRE(layout.show(now));
    auto trackOf = [&](std::size_t lane) {
        const auto row = layout.indexOfEnv(lanes[lane]);
        return row ? layout.rows()[*row].track : model::Id{};
    };
    for (std::size_t i = 0; i < lanes.size(); ++i) CHECK(trackOf(i) == first);
    auto edit = [&](auto&& change) {
        model::EditTxn txn(now, ++version);
        change(txn);
        now = txn.preview();
        return layout.show(now);
    };
    CHECK(edit([&](auto& txn) {
        txn.template modify<model::Rack>(rackId, [&](auto& r) { r.track = second; });
    }));
    CHECK(trackOf(0) == second);
    CHECK(edit([&](auto& txn) {
        txn.template modify<model::Item>(itemId, [&](auto& it) { it.track = second; });
    }));
    CHECK(trackOf(1) == second);
    CHECK(edit([&](auto& txn) {
        txn.template modify<model::Route>(route, [&](auto& r) { r.from.track = second; });
    }));
    CHECK(trackOf(2) == second);
    // The effect goes to another take, on an item of the first track.
    CHECK(edit([&](auto& txn) {
        model::Take other;
        other.chain = {fx};
        model::Item holder;
        holder.track = first;
        holder.length = 1;
        holder.takes = {txn.create(other)};
        txn.create(holder);
        txn.template modify<model::Take>(takeId, [](auto& tk) { tk.chain.clear(); });
    }));
    CHECK(trackOf(1) == first);
    // Edits that move no row lay nothing out again.
    const auto rebuilds = layout.rebuilds();
    CHECK_FALSE(edit([&](auto& txn) {
        txn.template modify<model::Track>(first, [](auto& tr) { tr.volumeDb = -6; });
        txn.template modify<model::FxInstance>(fx, [](auto& f) { f.params[1] = 0.5; });
        txn.template modify<model::Rack>(rackId, [](auto& r) { r.name = "Bass"; });
    }));
    CHECK(layout.rebuilds() == rebuilds);
}

TEST_CASE(
    "automation rows carry their target; a lane, with or without an envelope, holds no item") {
    model::EditTxn txn(model::Session::create(), 1);
    model::Track track;
    track.parent = model::kMaster;
    const auto channel = txn.create(track);
    txn.modify<model::Track>(model::kMaster,
                             [&](auto& master) { master.children.push_back(channel); });
    model::Envelope env;
    env.target = {channel, "pan"};
    env.points = {{0, 0}};
    const auto pan = txn.create(env);
    env.target = {channel, "volume"};
    const auto volume = txn.create(env);
    auto s = txn.commit().value();
    views::TrackLayout layout;
    REQUIRE(layout.show(s));
    // The channel, then its lanes in envelope order: volume before pan.
    REQUIRE(layout.rowCount() == 3);
    const views::TrackRow& row = layout.rows()[0];
    CHECK_FALSE(row.lane());
    CHECK_FALSE(row.target);
    CHECK(views::holdsItem(s, row, nullptr));
    for (auto [index, id, param] :
         {std::tuple{std::size_t{1}, volume, "volume"}, std::tuple{std::size_t{2}, pan, "pan"}}) {
        const views::TrackRow& lane = layout.rows()[index];
        CHECK(layout.indexOfEnv(id) == index);
        REQUIRE(lane.lane());
        CHECK(*lane.target == model::EnvTarget{channel, param});
        CHECK(lane.env == id);
        CHECK(lane.track == channel);
        CHECK_FALSE(views::holdsItem(s, lane, nullptr));
        CHECK(layout.heightOf(index) == doctest::Approx(static_cast<double>(layout.envHeight())));
    }
    // A lane keyed by its target alone (a modulated parameter without
    // automation) is a lane all the same: no item lands on it.
    views::TrackRow modulated{channel, model::StripType::Channel, 0,
                              model::EnvTarget{channel, "volume"}, std::nullopt};
    CHECK(modulated.lane());
    CHECK_FALSE(views::holdsItem(s, modulated, nullptr));
}

TEST_CASE("an automation lane with no points draws the value its control is set to") {
    model::EditTxn txn(model::Session::create(), 1);
    model::Track strip;
    strip.parent = model::kMaster;
    strip.volumeDb = -6;
    strip.pan = 20;
    strip.width = 70;
    strip.panLeft = -80;
    strip.panRight = 60;
    strip.mute = true;
    const auto track = txn.create(strip);
    txn.modify<model::Track>(model::kMaster, [&](auto& m) { m.children.push_back(track); });
    model::Route route;
    route.from.track = track;
    route.to.track = model::kMaster;
    route.volumeDb = -9;
    route.pan.percent = -40;
    route.mute = true;
    const auto send = txn.create(route);
    model::TrackGroup group;
    group.vca = model::Vca{.volumeDb = -3, .mute = true};
    const auto vca = txn.create(group);
    model::Project project = txn.project();
    project.playrate.rate = 1.25;
    txn.setProject(project);
    const auto s = requireValue(txn.commit());
    const auto value = [&](model::Id object, const char* param) {
        model::Envelope env;
        env.target = {object, param};
        const auto scale = views::envScale(env);
        REQUIRE(scale);
        return views::targetValue(s, env.target, *scale);
    };
    CHECK(value(track, "volume") == -6);
    CHECK(value(track, "pan") == 20);
    CHECK(value(track, "width") == 70);
    CHECK(value(track, "pan_left") == -80);
    CHECK(value(track, "pan_right") == 60);
    CHECK(value(track, "mute") == 1);
    CHECK(value(send, "volume") == -9);
    CHECK(value(send, "pan") == -40);
    CHECK(value(send, "mute") == 1);
    CHECK(value(vca, "volume") == -3);
    CHECK(value(vca, "mute") == 1);
    CHECK(value(model::kMaster, "playrate") == 1.25);
}

TEST_CASE("modulated targets have lanes keyed by target, with or without an envelope") {
    // Built with EditTxn, as the model tests build them (the views take no
    // engine; the app's tests make routes with modulate): channel A homes a
    // rack whose LFO and ADSR feed a Mod Out; channel B is modulated; A sends
    // to a buss.
    model::EditTxn txn(model::Session::create(), 1);
    auto addTrack = [&](model::StripType type) {
        model::Track tr;
        tr.type = type;
        tr.parent = model::kMaster;
        const auto id = txn.create(tr);
        txn.modify<model::Track>(model::kMaster, [&](auto& m) { m.children.push_back(id); });
        return id;
    };
    const auto a = addTrack(model::StripType::Channel);
    const auto b = addTrack(model::StripType::Channel);
    const auto buss = addTrack(model::StripType::Buss);
    txn.modify<model::Track>(b, [](model::Track& t) {
        t.volumeDb = -6;
        t.panMode = model::PanMode::Width;
    });
    const auto rack = txn.create(model::Rack{a, "Modulators"});
    model::RackModule mod;
    mod.rack = rack;
    mod.type = "com.suppleaudio.rack.lfo";
    const auto lfo = txn.create(mod);
    mod.type = std::string(model::kModOutModule);
    const auto modOut = txn.create(mod);
    txn.create(model::Cable{{lfo, "out"}, {modOut, "in_1"}, std::nullopt, ""});
    model::Route send;
    send.from.track = a;
    send.to.track = buss;
    const auto sendId = txn.create(send);
    auto route = [&](std::string input, model::Id object, std::string param, double depth,
                     bool lane = true, bool enabled = true) {
        model::Modulation m;
        m.source = {modOut, std::move(input)};
        m.target = {object, std::move(param)};
        m.depth = depth;
        m.lane = lane;
        m.enabled = enabled;
        return txn.create(m);
    };
    route("in_1", b, "volume", 6);                            // a lane without an envelope
    route("in_2", b, "volume", 3, true, false);               // disabled: the lane, not the band
    route("in_2", b, "pan", 30);                              // in_2 counts as 0..1 below
    const auto width = route("in_1", b, "width", 50, false);  // lane false: none
    route("in_1", sendId, "volume", -12);                     // under the strip it leaves
    model::Envelope env;
    env.target = {b, "pan"};
    env.points = {{0, 0}};
    const auto panEnv = txn.create(env);  // the pan lane is its envelope's: one lane
    auto s = requireValue(txn.commit());
    views::TrackLayout layout;
    REQUIRE(layout.show(s));
    // A, its send's level lane, B, its volume (no envelope) then pan, the buss.
    REQUIRE(layout.rowCount() == 6);
    const auto sendLane = layout.indexOfTarget({sendId, "volume"});
    REQUIRE(sendLane);
    CHECK(*sendLane == 1);
    CHECK(layout.rows()[1].track == a);
    CHECK_FALSE(layout.rows()[1].env);
    const auto volume = layout.indexOfTarget({b, "volume"});
    const auto pan = layout.indexOfTarget({b, "pan"});
    REQUIRE(volume);
    REQUIRE(pan);
    CHECK(*volume == 3);
    CHECK(*pan == 4);
    CHECK(layout.rows()[3].lane());
    CHECK_FALSE(layout.rows()[3].env);
    CHECK(layout.rows()[4].env == panEnv);
    CHECK(layout.indexOfEnv(panEnv) == 4);
    CHECK_FALSE(layout.indexOfTarget({b, "width"}));
    CHECK(layout.heightOf(3) == doctest::Approx(static_cast<double>(layout.envHeight())));
    CHECK_FALSE(views::holdsItem(s, layout.rows()[3], nullptr));
    // The bands, in the lanes' units: ±6 dB (the disabled route adds
    // nothing), 0..30 on the pan from a 0..1 source, -12..12 dB on the send.
    const views::UnipolarSource unipolar = [](const model::Session&, const model::ModSource& src) {
        return src.input == "in_2";
    };
    const auto vScale = layout.scaleOf(model::EnvTarget{b, "volume"});
    REQUIRE(vScale);
    const auto vBand = views::modulationBand(s, {b, "volume"}, *vScale, unipolar);
    REQUIRE(vBand);
    CHECK(vBand->low == -6);
    CHECK(vBand->high == 6);
    CHECK(views::targetValue(s, {b, "volume"}, *vScale) == -6);
    const auto pBand =
        views::modulationBand(s, {b, "pan"}, *layout.scaleOf(model::EnvTarget{b, "pan"}), unipolar);
    REQUIRE(pBand);
    CHECK(pBand->low == 0);
    CHECK(pBand->high == 30);
    const auto sBand = views::modulationBand(s, {sendId, "volume"}, *vScale, {});
    REQUIRE(sBand);
    CHECK(sBand->low == -12);
    CHECK(sBand->high == 12);
    CHECK_FALSE(views::modulationBand(s, {buss, "volume"}, *vScale, unipolar));
    // Turning a route's lane on adds its target's lane; a hidden envelope on
    // a modulated target gives the lane its curve.
    model::EditTxn more(s, 2);
    more.modify<model::Modulation>(width, [](model::Modulation& m) { m.lane = true; });
    env.target = {b, "volume"};
    env.visible = false;
    const auto hiddenVolume = more.create(env);
    auto s2 = requireValue(more.commit());
    REQUIRE(layout.show(s2));
    REQUIRE(layout.rowCount() == 7);
    CHECK(layout.indexOfTarget({b, "width"}));
    CHECK(layout.rows()[*layout.indexOfTarget({b, "volume"})].env == hiddenVolume);
    // Without routes asking for one, the lane goes.
    model::EditTxn off(s2, 3);
    for (const auto& m : s2.modulations)
        off.modify<model::Modulation>(m.id, [](model::Modulation& r) { r.lane = false; });
    auto s3 = requireValue(off.commit());
    REQUIRE(layout.show(s3));
    CHECK(layout.rowCount() == 4);  // A, B, its pan envelope's lane, the buss
    CHECK(layout.indexOfEnv(panEnv));
    CHECK_FALSE(layout.indexOfTarget({b, "volume"}));
}

TEST_CASE("a plug-in lane's modulation band follows the parameter's curve (CLAP domain)") {
    // The engine adds depth x the CLAP range to the CLAP value, which for a
    // stock plug-in's float parameter is its position on the curve. A log
    // cutoff at 1 kHz, depth 0.1 bipolar, moves 0.1 of the travel each way:
    // 0.3 decades, 501 Hz to 1995 Hz.
    model::EditTxn txn(model::Session::create(), 1);
    model::FxInstance fx;
    fx.plugin.id = "log-cutoff-test";
    const auto filter = txn.create(fx);
    model::Track tr;
    tr.parent = model::kMaster;
    tr.chain.push_back(filter);
    const auto track = txn.create(tr);
    txn.modify<model::Track>(model::kMaster, [&](auto& m) { m.children.push_back(track); });
    const auto rack = txn.create(model::Rack{track, "Modulators"});
    model::RackModule mod;
    mod.rack = rack;
    mod.type = std::string(model::kModOutModule);
    const auto modOut = txn.create(mod);
    model::Modulation route;
    route.source = {modOut, "in_1"};
    route.target = {filter, "cutoff"};
    route.depth = 0.1;
    txn.create(route);
    auto s = requireValue(txn.commit());

    auto d = json::Value::object({{"id", 1},
                                  {"name", "Cutoff"},
                                  {"type", "float"},
                                  {"unit", "Hz"},
                                  {"min", 20.0},
                                  {"max", 20000.0},
                                  {"default", 1000.0},
                                  {"curve", "log"}});
    auto described = requireValue(params::fromDescription("cutoff", d));
    views::EnvScale scale;
    scale.kind = views::EnvScale::Kind::Plugin;
    scale.param = std::shared_ptr<const params::DescribedParam>(std::move(described));
    CHECK(scale.modulationUnit() == 1.0);  // a float's CLAP range is its 0..1 travel

    const auto band = views::modulationBand(s, {filter, "cutoff"}, scale, {});
    REQUIRE(band);
    CHECK(band->low == doctest::Approx(-0.1));
    CHECK(band->high == doctest::Approx(0.1));
    CHECK(views::modulatedValue(scale, 1000.0, band->high) ==
          doctest::Approx(1000.0 * std::pow(10.0, 0.3)).epsilon(1e-6));
    CHECK(views::modulatedValue(scale, 1000.0, band->low) ==
          doctest::Approx(1000.0 / std::pow(10.0, 0.3)).epsilon(1e-6));
    // Without automation the lane's base is the parameter's value: the
    // patch's for a semantic plug-in, the last CLAP value for a plain one;
    // the default only when neither has it.
    CHECK(views::targetValue(s, {filter, "cutoff"}, scale) == 1000.0);  // the default
    model::EditTxn set(s, 2);
    set.modify<model::FxInstance>(filter, [](model::FxInstance& f) {
        json::Value patch = json::Value::object(), values = json::Value::object();
        values["cutoff"] = 4000.0;
        patch["params"] = std::move(values);
        f.patch = std::move(patch);
        f.params[7] = 0.25;
    });
    auto withValue = requireValue(set.commit());
    CHECK(views::targetValue(withValue, {filter, "cutoff"}, scale) == 4000.0);
    CHECK(views::targetValue(withValue, {filter, "7"}, scale) == 0.25);
    // The sum stays in the range, as the plug-in clamps it.
    CHECK(views::modulatedValue(scale, 15000.0, 0.5) == doctest::Approx(20000.0));
    // A mixer value's domain is its own unit.
    views::EnvScale volume;
    CHECK(volume.modulationUnit() == 1.0);
    CHECK(views::modulatedValue(volume, -6.0, 3.0) == -3.0);
}

TEST_CASE("master automation lanes are visible while hidden track lanes remain hidden") {
    model::EditTxn txn(model::Session::create(), 1);
    model::Track track;
    track.parent = model::kMaster;
    track.hiddenTcp = true;
    const auto hidden = txn.create(track);
    txn.modify<model::Track>(model::kMaster,
                             [&](auto& master) { master.children.push_back(hidden); });
    model::Envelope env;
    env.target = {model::kMaster, "playrate"};
    env.points = {{0, 1}};
    const auto masterEnv = txn.create(env);
    env.target = {hidden, "volume"};
    env.points = {{0, 0}};
    const auto hiddenEnv = txn.create(env);
    views::TrackLayout layout;
    REQUIRE(layout.show(txn.preview()));
    REQUIRE(layout.rowCount() == 1);
    CHECK(layout.indexOfEnv(masterEnv) == 0);
    CHECK_FALSE(layout.indexOf(model::kMaster));
    CHECK_FALSE(layout.indexOfEnv(hiddenEnv));
}

TEST_CASE("envelope point edits: move stops at the start and keeps time order; paste replaces") {
    using model::EnvPoint;
    const views::EnvScale volume{};
    const std::vector<EnvPoint> pts = {{1, -6}, {2, -12}, {4, 0}, {6, -3}};
    // Moving the first and third left by 3 beats: the group stops at 0.
    auto moved = views::movePoints(pts, {pts[0], pts[2]}, -3, 0, volume);
    REQUIRE(moved.points.size() == 4);
    CHECK(moved.points[0].pos == doctest::Approx(0));
    CHECK(moved.points[0].value == doctest::Approx(-6));
    CHECK(moved.points[1].pos == doctest::Approx(2));  // the unselected one, unchanged
    CHECK(moved.points[2].pos == doctest::Approx(3));
    CHECK(moved.selected.size() == 2);
    // Moved past a neighbour, the points stay in time order.
    moved = views::movePoints(pts, {pts[0]}, 2, 0, volume);
    CHECK(moved.points[0].pos == doctest::Approx(2));
    CHECK(moved.points[1].pos == doctest::Approx(3));
    // Values move on the lane and stop at its top.
    moved = views::movePoints(pts, {pts[2]}, 0, 2.0, volume);
    CHECK(volume.toNorm(moved.points[2].value) == doctest::Approx(1.0));
    // A stale selection entry names nothing.
    CHECK(views::selectedIndices(pts, {EnvPoint{5, 0}}).empty());
    // A step can have coincident points. Pick in reverse, repeat a click,
    // and match a large beat within the same relative tolerance as samePoint.
    const std::vector<EnvPoint> step = {{1, -6}, {1, -12}, {1, -6}, {100000, 0}};
    const std::vector<EnvPoint> picks = {{100000.00005, 0}, step[0], step[0]};
    CHECK(views::selectedIndices(step, picks) == std::vector<std::size_t>{0, 2, 3});
    CHECK(views::deletePoints(step, picks).points == std::vector<EnvPoint>{step[1]});
    CHECK(views::containsPoint(step, step[1]));
    CHECK_FALSE(views::containsPoint(step, {1, -2}));
    // Paste over beats 1..3: the points in that span are replaced.
    const auto clip = views::copyPoints(pts, {pts[2], pts[3]}, volume, "volume");
    REQUIRE(clip.points.size() == 2);
    CHECK(clip.points[0].pos == 0);
    CHECK(clip.points[1].pos == doctest::Approx(2));
    const auto pasted = views::pastePoints(pts, clip, 1, volume, "volume");
    REQUIRE(pasted.points.size() == 4);  // {1,-6} and {2,-12} replaced by two
    CHECK(pasted.points[0].pos == doctest::Approx(1));
    CHECK(pasted.points[0].value == doctest::Approx(0));
    CHECK(pasted.points[1].pos == doctest::Approx(3));
    CHECK(pasted.selected.size() == 2);
    // Deleting and shaping touch only the selection.
    CHECK(views::deletePoints(pts, {pts[1]}).points.size() == 3);
    const auto shaped = views::shapePoints(pts, {pts[3]}, model::PointShape::Square);
    CHECK(shaped.points[3].shape == model::PointShape::Square);
    CHECK(shaped.points[0].shape == model::PointShape::Linear);
}
