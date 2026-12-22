// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A score that draws on an automation lane.
#include "music_studio.h"

namespace {
using namespace supple;
using namespace supple::gui::test;

model::Id musicalLane(Studio& f, bool ramp = false) {
    f.exec("music.write", Value::object({{"source", "emit(sine(220),0,12,.1)"},
                                         {"length", 12},
                                         {"new_track", true},
                                         {"name", "Cello"}}));
    auto points = Value::array();
    points.push_back(Value::object({{"beat", 0}, {"value", -2}}));
    if (ramp) points.push_back(Value::object({{"beat", 4}, {"value", -6}}));
    auto e = f.exec("env.add",
                    Value::object({{"track", "tr_1"}, {"param", "volume"}, {"points", points}}));
    return *model::Id::parse(e["env"].asString());
}

TEST_CASE("music editor: hear a gesture in the mix, jump to its line, then write one item") {
    Studio f(true);
    if (!f.music) return;
    const auto env = musicalLane(f);
    const auto start = f.app->head().version;
    REQUIRE(f.music->draw(env, 0, 4));
    f.settle();
    INFO(f.diagnostic("music.status"));
    CHECK(f.text("music.write") == "Draw item");
    CHECK(f.text("music.phrase") == "3");
    CHECK(f.text("music.summary").starts_with("Automation"));
    CHECK(f.text("music.target").find("Volume") != std::string::npos);
    CHECK(dynamic_cast<ui::Toggle&>(f.node("music.mix")).on());
    CHECK_FALSE(f.node("music.mix").enabled);
    CHECK_FALSE(f.node("music.live").visible);
    CHECK_FALSE(f.node("music.cover").visible);
    gui::test::snapshot(f.r(), "music-automation.png");
    const auto b = f.node("music.phrase").bounds();
    ui::Point point{b.x + 10 + (b.w - 20) * .35f, b.bottom() - 19};
    REQUIRE(f.node("music.phrase").hintAt(point).name.find("Line") != std::string::npos);
    f.r().pointer({.type = ui::PointerEvent::Type::Down, .pos = point, .button = 1});
    f.r().pointer({.type = ui::PointerEvent::Type::Up, .pos = point, .button = 1});
    f.settle();
    CHECK(f.code().caretLineColumn().first > 5);
    CHECK_FALSE(f.app->audition().status().playing);
    f.click("music.loop");
    f.r().key(SDLK_RETURN, ui::kCtrl);
    f.settle();
    CHECK(f.app->audition().status().playing);
    CHECK(f.app->audition().status().seconds == doctest::Approx(2.));
    CHECK(f.app->head().autoItems.empty());
    CHECK(f.app->head().version == start);
    CHECK_FALSE(std::filesystem::exists(f.app->rendersDir() / "auditions"));
    f.click("music.write");
    f.settle();
    REQUIRE(f.app->head().autoItems.size() == 1);
    CHECK(f.text("music.write") == "Update points");
    CHECK(f.node("music.copy").visible);
    CHECK_FALSE(f.node("music.length").enabled);
    CHECK(f.music->draftKey().empty());
    const auto id = f.app->head().autoItems.begin()->id;
    const std::string newCode = "curve(0,-6)\ncurve(beats,-2)";
    f.type(newCode);
    f.settle();
    f.click("music.write");
    f.settle();
    REQUIRE(f.app->head().autoItems.size() == 1);
    REQUIRE(f.app->head().autoItems.find(id)->music->source == newCode);
    f.panel->close();
    f.exec("history.undo");
    REQUIRE(f.music->draw(id, 2, 99));
    f.settle();
    CHECK(f.text("music.phrase") == "3");
    CHECK(f.text("music.length") == "4");
}

TEST_CASE("music editor: cover is explicit and belongs only to the chosen span") {
    Studio f(true, true);
    if (!f.music) return;
    const auto env = musicalLane(f, true);
    REQUIRE(f.music->draw(env, 0, 4));
    f.settle();
    CHECK(f.node("music.cover").visible);
    CHECK_FALSE(f.node("music.write").enabled);
    CHECK(f.node("music.cover").bounds().w >= 150);
    gui::test::snapshot(f.r(), "music-cover-light.png");
    f.click("music.preview");
    f.settle();
    CHECK(f.app->audition().status().playing);
    f.click("music.preview");
    f.click("music.cover");
    CHECK(f.node("music.write").enabled);
    f.fill("music.length", "2");
    f.settle();
    CHECK_FALSE(f.node("music.write").enabled);
    f.click("music.cover");
    CHECK(f.node("music.write").enabled);
    auto points = Value::array();
    points.push_back(Value::object({{"beat", 0}, {"value", -8}}));
    points.push_back(Value::object({{"beat", 4}, {"value", -1}}));
    f.exec("env.points.set", Value::object({{"env", env.str()}, {"points", points}}));
    f.settle();
    CHECK_FALSE(f.node("music.write").enabled);
    f.click("music.cover");
    f.click("music.write");
    f.settle();
    CHECK(f.app->head().autoItems.size() == 1);
    CHECK_FALSE(f.node("music.cover").visible);
    CHECK(f.node("music.write").enabled);
}

TEST_CASE("music editor: a handwritten point survives another version of the same idea") {
    Studio f;
    if (!f.music) return;
    const auto env = musicalLane(f);
    REQUIRE(f.music->draw(env, 1, 4));
    f.settle();
    f.click("music.write");
    f.settle();
    auto pts = Value::array();
    pts.push_back(Value::object({{"beat", 0}, {"value", -9}}));
    f.exec("autoitem.set", Value::object({{"item", "ai_1"}, {"points", pts}}));
    f.settle();
    INFO(f.diagnostic("music.status"));
    CHECK_FALSE(f.node("music.write").enabled);
    f.type("curve(0,-2)");
    f.settle();
    CHECK_FALSE(f.node("music.write").enabled);
    f.click("music.copy");
    f.settle();
    CHECK(f.node("music.write").enabled);
    CHECK(f.text("music.write") == "Draw item");
    f.click("music.write");
    f.settle();
    REQUIRE(f.app->head().autoItems.size() == 2);
    CHECK(f.app->head().autoItems.find(*model::Id::parse("ai_1"))->points[0].value == -9);
    CHECK(f.app->head().autoItems.find(*model::Id::parse("ai_2"))->position == 5);
    f.type("curve(0,-4)");
    f.exec("music.automate",
           Value::object({{"automation_item", "ai_2"}, {"source", "curve(0,-7)"}}));
    f.settle();
    CHECK_FALSE(f.node("music.write").enabled);
    CHECK(f.code().text() == "curve(0,-4)");
}

TEST_CASE("music editor: switching In mix during preview hears the channel mute") {
    Studio f(true);
    if (!f.music) return;
    musicalLane(f);
    f.exec("track.set", Value::object({{"track", "tr_1"}, {"mute", true}}));
    const auto before = f.app->head().version;
    REQUIRE(f.music->open("it_1"));
    f.settle();
    auto peak = [&] {
        f.settle();
        REQUIRE(f.app->audition().status().playing);
        f.manualBackend->run(8);
        f.app->tick();
        f.frame();
        const auto end = f.manualBackend->cycles() * 256;
        const auto& out = f.manualBackend->capture().channels[0];
        float mx = 0;
        for (auto n = end - 1024; n < end; ++n) mx = std::max(mx, std::abs(out[n]));
        return mx;
    };
    f.click("music.preview");
    CHECK(peak() > .05f);
    f.click("music.mix");
    CHECK(peak() < .00001f);
    f.click("music.mix");
    CHECK(peak() > .05f);
    CHECK(f.app->head().version == before);
    CHECK_FALSE(std::filesystem::exists(f.app->rendersDir() / "auditions"));
}

TEST_CASE("music editor: a revision typed during Draw can be written after a project undo") {
    Studio f;
    if (!f.music) return;
    auto env = musicalLane(f);
    REQUIRE(f.music->draw(env, 3, 4));
    f.settle();
    const auto source = f.code().text();
    f.click("music.write");
    f.type("curve(0,-3)");
    f.settle();
    REQUIRE(f.app->head().autoItems.size() == 1);
    CHECK(f.app->head().autoItems.begin()->value->music->source == source);
    CHECK(f.text("music.write") == "Update points");
    CHECK_FALSE(f.music->draftKey().empty());
    f.exec("history.undo");
    f.settle();
    CHECK_FALSE(f.node("music.write").enabled);
    f.click("music.draft");
    f.choose("Keep code on a free span");
    f.settle();
    CHECK(f.code().text() == "curve(0,-3)");
    f.click("music.write");
    f.settle();
    REQUIRE(f.app->head().autoItems.size() == 1);
    const auto& replacement = *f.app->head().autoItems.begin()->value;
    CHECK(replacement.position == 3);
    CHECK(replacement.music->source == "curve(0,-3)");
    CHECK(f.music->draftKey().empty());
}

TEST_CASE("music editor: Make room remembers its recording after the source item is removed") {
    Studio f;
    if (!f.music) return;
    const auto env = musicalLane(f);
    REQUIRE(f.music->draw(env, 0, 4));
    f.settle();
    f.click("music.examples");
    f.choose("Make room");
    f.settle();
    f.click("music.material");
    f.choose("Cello   ·   it_1");
    f.settle();
    INFO(f.diagnostic("music.status"));
    REQUIRE(f.code().text().find("level(") != std::string::npos);
    f.click("music.write");
    f.settle();
    REQUIRE(f.app->head().autoItems.size() == 1);
    const auto id = f.app->head().autoItems.begin()->id;
    const auto& original = *f.app->head().autoItems.find(id);
    REQUIRE(original.music->input);
    REQUIRE(original.points.size() > 3);
    CHECK(original.points[1].value < -2);
    const auto points = original.points;
    f.panel->close();
    f.exec("item.remove", Value::object({{"item", "it_1"}}));
    REQUIRE(f.music->draw(id, 0, 4));
    f.settle();
    CHECK(f.node("music.write").enabled);
    f.click("music.write");
    f.settle();
    CHECK(f.app->head().autoItems.find(id)->points == points);
}

TEST_CASE(
    "music editor: a different program committed before the draw result is polled is a conflict") {
    Studio f;
    if (!f.music) return;
    const auto lane = musicalLane(f);
    REQUIRE(f.music->draw(lane, 0, 4));
    f.settle();
    SUBCASE("the first write") {}
    SUBCASE("updating the same item") {
        f.click("music.write");
        f.settle();
    }
    const std::string mine = "curve(0,-3)";
    const std::string theirs = "curve(0,-3) -- same sound, different code";
    f.type(mine);
    f.settle();
    f.click("music.write");
    f.exec("job.wait", Value::object({{"job", f.music->jobId()}}));
    f.exec("music.automate", Value::object({{"automation_item", "ai_1"}, {"source", theirs}}));
    f.settle();
    CHECK(f.code().text() == mine);
    CHECK_FALSE(f.music->draftKey().empty());
    CHECK_FALSE(f.node("music.write").enabled);
    CHECK(f.text("music.target") == "Changed");
    f.type("curve(0,-4)");
    f.settle();
    CHECK_FALSE(f.node("music.write").enabled);
    f.click("music.draft");
    f.choose("Keep code on a free span");
    f.settle();
    f.click("music.write");
    f.settle();
    REQUIRE(f.app->head().autoItems.size() == 2);
    CHECK(f.app->head().autoItems.find(*model::Id::parse("ai_1"))->music->source == theirs);
    CHECK(f.app->head().autoItems.find(*model::Id::parse("ai_2"))->music->source == "curve(0,-4)");
}
}  // namespace
