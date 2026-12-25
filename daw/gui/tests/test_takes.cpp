// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Takes: hearing, comping and exploding them, alone and on tracks grouped for
// edits.
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include <filesystem>

#include "arrange/audio_edit.h"
#include "generated_media.h"
#include "gestures_fixture.h"
#include "gui_fixture.h"
#include "image_checks.h"
#include "supple/audio/audio_file.h"
#include "supple/engine/app.h"
#include "supple/gui/png.h"
#include "supple/gui/window.h"
#include "supple/json/write.h"
#include "supple/model/groups.h"
#include "supple/model/schemas.h"
#include "supple/peaks/peaks.h"
#include "supple/ui/list.h"
#include "supple/ui/root.h"
#include "supple/ui/widgets.h"
#include "supple/views/arrange.h"
#include "supple/views/comp_view.h"
#include "supple/views/envelope_lane.h"
#include "supple/views/tcp.h"
#include "ui_driver.h"

using namespace supple;
using gui::test::kUser;
using namespace supple::gui::test::arrange;

namespace {

// The generated item with two takes, and the index of the one heard.
std::pair<model::Id, std::size_t> twoTakeItem(Fixture& f) {
    std::optional<model::Id> it;
    for (const auto& e : f.app->head().items)
        if (e.value->takes.size() == 2) it = e.id;
    REQUIRE(it);
    const auto& takes = f.item(*it).takes;
    return {*it,
            static_cast<std::size_t>(
                std::find(takes.begin(), takes.end(), *f.item(*it).activeTake) - takes.begin())};
}

// The items of a track holding `takes` takes, in time order.
std::vector<const model::Item*> piecesOf(Fixture& f, model::Id track, std::size_t takes = 2) {
    std::vector<const model::Item*> out;
    for (const auto& e : f.app->head().items)
        if (e.value->track == track && e.value->takes.size() == takes) out.push_back(e.value.get());
    std::sort(out.begin(), out.end(), [](auto* a, auto* b) { return a->position < b->position; });
    return out;
}

std::size_t heardOf(const model::Item& it) {
    return static_cast<std::size_t>(std::find(it.takes.begin(), it.takes.end(), *it.activeTake) -
                                    it.takes.begin());
}

// Every edit the gestures send, as well as running it.
std::vector<std::vector<views::EditStep>>& recordSteps(Fixture& f) {
    auto sent = std::make_shared<std::vector<std::vector<views::EditStep>>>();
    auto& g = f.view->gestures();
    g.run = [run = g.run, sent](const std::string& label,
                                const std::vector<views::EditStep>& steps) {
        sent->push_back(steps);
        return run(label, steps);
    };
    static std::vector<std::shared_ptr<std::vector<std::vector<views::EditStep>>>> keep;
    keep.push_back(sent);
    return *sent;
}

ui::Point laneAt(const ui::Rect& ir, std::size_t lanes, std::size_t lane, float x) {
    const ui::Rect l = views::Lanes::takeLaneRect(ir, lanes, lane);
    return {x, l.y + l.h / 2};
}

// The track's items as JSON, by position: what two ways of making a comp must agree on.
std::string trackJson(Fixture& f, model::Id track) {
    std::string out;
    for (const model::Item* it : piecesOf(f, track)) {
        // Each run makes new take ids: the heard take by its index instead.
        json::Value j = model::toJson(*it);
        j.asObject().erase("takes");
        j.asObject().erase("active_take");
        j["heard"] = static_cast<std::int64_t>(heardOf(*it));
        out += json::writeCanonical(j) + "\n";
    }
    return out;
}

}  // namespace

// The GUI comps with take.comp, the call an agent makes.
TEST_CASE("take comping: a click hears a take, a swipe comps with take.comp as an agent does") {
    Fixture f;
    if (!f.ok) return;
    auto [it, heard] = twoTakeItem(f);
    const std::size_t other = 1 - heard;
    const model::Id track = f.item(it).track;
    const ui::Rect r = f.rectOf(it);
    REQUIRE(views::Lanes::showsTakeLanes(r, 2));
    auto& sent = recordSteps(f);
    // A click on the other take's lane of a lone item: it plays that take
    // throughout (one step).
    auto steps = f.steps();
    f.click(laneAt(r, 2, other, r.x + r.w * 0.5f));
    REQUIRE(sent.size() == 1);
    CHECK(sent[0][0].command == "take.activate");
    CHECK(heardOf(f.item(it)) == other);
    CHECK(f.steps() == steps + 1);
    // A swipe across the middle of the first take's lane: one take.comp with
    // the span, and no crossfade (a first comp takes take.comp's 10 ms, equal
    // power). The pieces overlap at each seam and fade there.
    steps = f.steps();
    f.drag(laneAt(r, 2, heard, r.x + r.w * 0.3f), laneAt(r, 2, heard, r.x + r.w * 0.6f));
    REQUIRE(sent.size() == 2);
    REQUIRE(sent[1].size() == 1);
    CHECK(sent[1][0].command == "take.comp");
    const json::Value swipe = sent[1][0].args;
    CHECK_FALSE(swipe.find("crossfade"));
    REQUIRE(swipe.find("spans")->size() == 1);
    CHECK(swipe.find("spans")->asArray()[0].find("index")->asInt() ==
          static_cast<std::int64_t>(heard));
    CHECK(f.steps() == steps + 1);
    auto pieces = piecesOf(f, track);
    REQUIRE(pieces.size() == 3);
    CHECK(heardOf(*pieces[0]) == other);
    CHECK(heardOf(*pieces[1]) == heard);
    CHECK(heardOf(*pieces[2]) == other);
    CHECK(pieces[0]->fadeOut.length == doctest::Approx(0.01).epsilon(0.01));
    CHECK(pieces[1]->fadeIn.length == doctest::Approx(0.01).epsilon(0.01));
    CHECK(pieces[1]->fadeIn.shape == model::FadeShape::Cos);
    CHECK(pieces[0]->fadeIn.length == doctest::Approx(0.5));  // the outer fades stay
    CHECK(pieces[2]->fadeOut.length == doctest::Approx(0.75));
    // The same call from an agent gives the same items.
    const std::string byGui = trackJson(f, track);
    REQUIRE(f.dispatcher->execute({"history.undo", json::Value::object(), kUser}));
    REQUIRE(f.dispatcher->execute({"take.comp", swipe, kUser}));
    f.sync();
    CHECK(trackJson(f, track) == byGui);

    // A comp whose crossfade was set (50 ms, linear): the next swipe sends no
    // crossfade, and take.comp gives the seams it makes the comp's own.
    // (The swipe's call again, with a crossfade.)
    json::Value set = swipe;
    set["crossfade"] = 0.05;
    set["crossfade_shape"] = "linear";
    REQUIRE(f.dispatcher->execute({"take.comp", set, kUser}));
    f.sync();
    pieces = piecesOf(f, track);
    REQUIRE(pieces.size() == 3);
    const ui::Rect last = f.rectOf([&] {
        for (const auto& e : f.app->head().items)
            if (e.value.get() == pieces[2]) return e.id;
        return model::Id{};
    }());
    f.drag(laneAt(last, 2, heard, last.x + last.w * 0.4f),
           laneAt(last, 2, heard, last.x + last.w * 0.7f));
    REQUIRE(sent.size() == 3);
    CHECK(sent[2][0].command == "take.comp");
    CHECK_FALSE(sent[2][0].args.find("crossfade"));
    CHECK_FALSE(sent[2][0].args.find("crossfade_shape"));
    pieces = piecesOf(f, track);
    REQUIRE(pieces.size() == 5);
    for (std::size_t i = 0; i + 1 < pieces.size(); ++i) {
        CHECK(pieces[i]->fadeOut.length == doctest::Approx(0.05).epsilon(0.01));
        CHECK(pieces[i]->fadeOut.shape == model::FadeShape::Linear);
    }

    // A click on a lane in a comp re-comps that piece alone, with no
    // crossfade: the first piece takes the middle one's take and joins it.
    const ui::Rect first = f.rectOf([&] {
        for (const auto& e : f.app->head().items)
            if (e.value.get() == pieces[0]) return e.id;
        return model::Id{};
    }());
    f.click(laneAt(first, 2, heard, first.x + first.w * 0.5f));
    REQUIRE(sent.size() == 4);
    CHECK(sent[3][0].command == "take.comp");
    CHECK_FALSE(sent[3][0].args.find("crossfade"));
    pieces = piecesOf(f, track);
    REQUIRE(pieces.size() == 4);
    CHECK(heardOf(*pieces[0]) == heard);
    CHECK(heardOf(*pieces[1]) == other);
    // A click on the take a piece already plays sends nothing.
    f.click(laneAt(first, 2, heard, first.x + first.w * 0.2f));
    CHECK(sent.size() == 4);
}

// The seams of a comp: drawn where the take changes, and a drag on one is a
// take.comp with that span edge moved and no crossfade (the seam keeps its own).
TEST_CASE("a comp's seam: found and hit where the take changes, dragged with take.comp") {
    Fixture f;
    if (!f.ok) return;
    auto [it, heard] = twoTakeItem(f);
    const model::Id track = f.item(it).track;
    const model::Session& s0 = f.app->head();
    const double start = f.item(it).position, length = f.item(it).length;
    // A comp made by an agent: the middle third plays the other take.
    auto args = json::Value::object({{"item", it.str()}});
    auto span = json::Value::object({{"from", start + length / 3},
                                     {"to", start + 2 * length / 3},
                                     {"index", static_cast<std::int64_t>(1 - heard)}});
    args["spans"] = json::Value::array();
    args["spans"].push_back(span);
    REQUIRE(f.dispatcher->execute({"take.comp", args, kUser}));
    f.sync();
    (void)s0;
    const std::size_t row = *f.view->trackLayout().indexOf(track);
    const auto seams = f.view->lanes().compSeams(row);  // a copy: the cache is rebuilt
    REQUIRE(seams.size() == 2);
    const model::Session& s = f.app->head();
    CHECK(seams[0].seconds == doctest::Approx(s.timeMap->secondsAt(start + length / 3)));
    auto pieces = piecesOf(f, track);
    REQUIRE(pieces.size() == 3);
    // The seam takes the press across the pieces' height: not a trim.
    auto& g = f.view->gestures();
    const float x = f.view->lanes().xAt(seams[0].seconds);
    const ui::Rect right = f.rectOf(seams[0].right);
    for (float y : {right.y + 12, right.y + right.h / 2, right.bottom() - 2}) {
        const auto h = g.hit({x + 2, y});
        REQUIRE(h);
        CHECK(h->zone == views::ItemGestures::Zone::Seam);
        CHECK(h->item == seams[0].right);
        CHECK(h->seamLeft == seams[0].left);
    }
    CHECK(g.cursorAt({x, right.y + right.h / 2}) == ui::Cursor::ResizeHorizontal);
    // The comp's outer start still trims.
    const ui::Rect first = f.rectOf(seams[0].left);
    CHECK(g.hit({first.x + 2, first.y + first.h / 2})->zone == views::ItemGestures::Zone::TrimLeft);
    // A free drag (Shift) moves the seam right by 20 px: one take.comp with
    // the two stretches beside it and no crossfade; the seam keeps its own.
    auto& sent = recordSteps(f);
    const auto steps = f.steps();
    const double before = seams[0].seconds;
    const float y = right.y + right.h / 2;
    f.drag({x, y}, {x + 20, y}, {.mods = ui::kShift});
    REQUIRE(sent.size() == 1);
    REQUIRE(sent[0].size() == 1);
    CHECK(sent[0][0].command == "take.comp");
    CHECK(sent[0][0].args.find("spans")->size() == 2);
    CHECK_FALSE(sent[0][0].args.find("crossfade"));
    CHECK(f.steps() == steps + 1);
    const auto moved = f.view->lanes().compSeams(row);
    REQUIRE(moved.size() == 2);
    CHECK(moved[0].seconds - before ==
          doctest::Approx(20.0 / f.view->viewport().pixelsPerSecond).epsilon(0.02));
    pieces = piecesOf(f, track);
    REQUIRE(pieces.size() == 3);
    CHECK(pieces[0]->fadeOut.length == doctest::Approx(0.01).epsilon(0.01));
    // The seam's top is the comp's crossfade: a drag sets its length (twice
    // the distance from the seam, as it is centred on it) at every seam.
    const auto now = f.view->lanes().compSeams(row);
    const float xs = f.view->lanes().xAt(now[0].seconds);
    const ui::Rect r2 = f.rectOf(now[0].right);
    REQUIRE(g.hit({xs, r2.y + 3}));
    CHECK(g.hit({xs, r2.y + 3})->zone == views::ItemGestures::Zone::CompFade);
    const double pps = f.view->viewport().pixelsPerSecond;
    f.drag({xs, r2.y + 3}, {xs + static_cast<float>(0.25 * pps), r2.y + 3}, {.mods = ui::kShift});
    REQUIRE(sent.size() == 2);
    CHECK(sent[1][0].command == "take.comp");
    REQUIRE(sent[1][0].args.find("crossfade"));
    CHECK(sent[1][0].args.find("crossfade")->asDouble() == doctest::Approx(0.5).epsilon(0.02));
    pieces = piecesOf(f, track);
    REQUIRE(pieces.size() == 3);
    CHECK(pieces[0]->fadeOut.length == doctest::Approx(0.5).epsilon(0.02));
    CHECK(pieces[1]->fadeOut.length == doctest::Approx(0.5).epsilon(0.02));
    CHECK(pieces[2]->fadeIn.length == doctest::Approx(0.5).epsilon(0.02));
    // The fade handles' shape click (Ctrl) toggles equal power and linear.
    f.click({xs, r2.y + 3}, {.mods = ui::kCtrl});
    REQUIRE(sent.size() == 3);
    pieces = piecesOf(f, track);
    CHECK(pieces[0]->fadeOut.shape == model::FadeShape::Linear);
    CHECK(pieces[2]->fadeIn.shape == model::FadeShape::Linear);
    CHECK(pieces[1]->fadeOut.length == doctest::Approx(0.5).epsilon(0.02));
    f.click({xs, r2.y + 3}, {.mods = ui::kCtrl});
    CHECK(piecesOf(f, track)[0]->fadeOut.shape == model::FadeShape::Cos);
    // A plain click there changes nothing.
    f.click({xs, r2.y + 3});
    CHECK(sent.size() == 4);
    // Dragged far past the next seam, it stops short of it (1/64 beat): the
    // comp keeps its three pieces, and the seam has moved there.
    const auto beforeFar = f.view->lanes().compSeams(row);
    const float x2 = f.view->lanes().xAt(beforeFar[0].seconds);
    const auto farSteps = f.steps();
    f.drag({x2, y}, {x2 + 2000, y}, {.mods = ui::kShift});
    REQUIRE(sent.size() == 5);
    CHECK_FALSE(sent[4][0].args.find("crossfade"));
    CHECK(f.steps() == farSteps + 1);  // not refused
    CHECK(piecesOf(f, track).size() == 3);
    const auto far = f.view->lanes().compSeams(row);
    REQUIRE(far.size() == 2);
    CHECK(far[0].seconds > beforeFar[0].seconds);
    CHECK(far[0].seconds < far[1].seconds);
    // The middle piece is now short, and its clamped seams can make its
    // neighbours meet: the comp is still one comp, asked from any piece (the
    // seam drag, the Crossfade field and the take badge ask the piece they are
    // on), and a second drag on the moved seam is still a seam drag.
    std::vector<model::Id> ids;
    for (const auto& e : f.app->head().items)
        if (e.value->track == track && e.value->takes.size() == 2) ids.push_back(e.id);
    REQUIRE(ids.size() == 3);
    for (model::Id id : ids) {
        CAPTURE(id.str());
        const auto comp = views::compOf(f.app->head(), id);
        REQUIRE(comp);
        CHECK(comp->pieces.size() == 3);
        CHECK(comp->seams.size() == 2);
    }
    const ui::Rect farRight = f.rectOf(far[0].right);
    const auto again =
        g.hit({f.view->lanes().xAt(far[0].seconds) + 1, farRight.y + farRight.h / 2});
    REQUIRE(again);
    CHECK(again->zone == views::ItemGestures::Zone::Seam);
}

// A seam dragged all the way to the next one leaves the piece between them
// 1/64 beat long, its two seams clamped to meet in it: at 125 BPM that core is
// an even 360 samples, and the pieces either side of it then meet at one
// sample. It is still one comp from every piece (the lanes, the seam drag, the
// Crossfade field and the take badge ask the piece they are on), so both seams
// stay drawn and draggable.
TEST_CASE("a seam dragged against the next one: the comp is still one comp from every piece") {
    Fixture f;
    if (!f.ok) return;
    REQUIRE(f.dispatcher->execute(
        {"tempo.set", json::parse(R"({"points":[{"beat":0,"bpm":125}]})").value(), kUser}));
    f.sync();
    auto [it, heard] = twoTakeItem(f);
    const model::Id track = f.item(it).track;
    const double start = f.item(it).position, length = f.item(it).length;
    auto args = json::Value::object({{"item", it.str()}, {"crossfade", 0.5}});
    auto span = json::Value::object({{"from", start + length / 3},
                                     {"to", start + 2 * length / 3},
                                     {"index", static_cast<std::int64_t>(1 - heard)}});
    args["spans"] = json::Value::array();
    args["spans"].push_back(span);
    REQUIRE(f.dispatcher->execute({"take.comp", args, kUser}));
    f.sync();
    const std::size_t row = *f.view->trackLayout().indexOf(track);
    const auto seams = f.view->lanes().compSeams(row);
    REQUIRE(seams.size() == 2);
    const ui::Rect right = f.rectOf(seams[0].right);
    const float x = f.view->lanes().xAt(seams[0].seconds), y = right.y + right.h / 2;
    const auto steps = f.steps();
    f.drag({x, y}, {x + 2000, y}, {.mods = ui::kShift});
    REQUIRE(f.steps() == steps + 1);
    const model::Session& s = f.app->head();
    std::vector<model::Id> ids;
    for (const auto& e : s.items)
        if (e.value->track == track && e.value->takes.size() == 2) ids.push_back(e.id);
    REQUIRE(ids.size() == 3);
    for (model::Id id : ids) {
        CAPTURE(id.str());
        const auto comp = views::compOf(s, id);
        REQUIRE(comp);
        CHECK(comp->pieces.size() == 3);
        CHECK(comp->seams.size() == 2);
    }
    const auto after = f.view->lanes().compSeams(row);
    REQUIRE(after.size() == 2);
    CHECK((after[1].seconds - after[0].seconds) * s.project->sampleRate ==
          doctest::Approx(360).epsilon(0.01));
    // Close enough to tell the two seams apart (150 px), each is a seam drag.
    auto viewport = f.view->viewport();
    viewport.pixelsPerSecond = 20000;
    viewport.startSeconds = after[0].seconds - 0.02;
    f.view->setViewport(viewport);
    f.sync();
    auto& g = f.view->gestures();
    for (std::size_t k = 0; k < 2; ++k) {
        CAPTURE(k);
        const auto seam = f.view->lanes().compSeams(row)[k];
        const ui::Rect r = f.rectOf(seam.right);
        const auto h = g.hit({f.view->lanes().xAt(seam.seconds) + 1, r.y + r.h / 2});
        REQUIRE(h);
        CHECK(h->zone == views::ItemGestures::Zone::Seam);
        CHECK(h->seamLeft == seam.left);
    }
    if (const char* out = std::getenv("SUPPLE_SCREENSHOT_DIR")) {
        viewport.pixelsPerSecond = 1500;
        viewport.startSeconds = after[0].seconds - 0.45;
        f.view->setViewport(viewport);
        f.sync();
        REQUIRE(gui::writePng(std::filesystem::path(out) / "comp-clamped-seams.png",
                              f.root->readBack()));
    }
}

// comp-seams: a seam drag and a lane click send take.comp with no crossfade,
// so a seam set by hand elsewhere (an agent's item.set on the two pieces
// beside it) stays as stored, byte for byte. Only the crossfade handle sends a
// crossfade, which rebuilds every seam.
TEST_CASE("a hand-set seam elsewhere survives a seam drag and a lane click") {
    Fixture f;
    if (!f.ok) return;
    auto [it, heard] = twoTakeItem(f);
    const std::size_t other = 1 - heard;
    const model::Id track = f.item(it).track;
    const double start = f.item(it).position, length = f.item(it).length;
    // Four pieces by an agent, heard, other, heard, other; seams 20 ms equal power.
    auto args = json::Value::object({{"item", it.str()},
                                     {"crossfade", 0.02},
                                     {"crossfade_shape", "cos"},
                                     {"spans", json::Value::array()}});
    for (int k = 0; k < 4; ++k) {
        auto span =
            json::Value::object({{"from", start + length * k / 4},
                                 {"to", start + length * (k + 1) / 4},
                                 {"index", static_cast<std::int64_t>(k % 2 == 0 ? heard : other)}});
        args["spans"].push_back(span);
    }
    REQUIRE(f.dispatcher->execute({"take.comp", args, kUser}));
    f.sync();
    auto ids = [&] {
        std::vector<model::Id> out;
        for (const model::Item* p : piecesOf(f, track))
            for (const auto& e : f.app->head().items)
                if (e.value.get() == p) out.push_back(e.id);
        return out;
    };
    std::vector<model::Id> pieces = ids();
    REQUIRE(pieces.size() == 4);
    // The first seam set by hand: 10 ms, linear, on both pieces beside it.
    REQUIRE(f.dispatcher->execute({"item.set",
                                   json::parse(R"({"item":")" + pieces[0].str() +
                                               R"(","fade_out":0.01,"fade_out_shape":"linear"})")
                                       .value(),
                                   kUser}));
    REQUIRE(f.dispatcher->execute({"item.set",
                                   json::parse(R"({"item":")" + pieces[1].str() +
                                               R"(","fade_in":0.01,"fade_in_shape":"linear"})")
                                       .value(),
                                   kUser}));
    f.sync();
    // The two pieces beside it, item and takes, as stored.
    auto stored = [&](model::Id id) {
        const model::Session& s = f.app->head();
        const model::Item* item = s.items.find(id);
        REQUIRE(item);
        std::string out = json::writeCanonical(model::toJson(*item));
        for (const auto& take : item->takes)
            out += json::writeCanonical(model::toJson(*s.takes.find(take)));
        return out;
    };
    const std::string a = stored(pieces[0]), b = stored(pieces[1]);
    auto handSet = [&] {
        auto got = requireValue(f.dispatcher->execute(
            {"take.comp.get", json::parse(R"({"item":")" + pieces[0].str() + R"("})").value(),
             kUser}));
        CHECK_FALSE(got.find("uniform")->asBool());
        const json::Value* differing = got.find("differing_seams");
        REQUIRE(differing);
        REQUIRE(differing->size() == 1);
        const json::Value& seam = differing->asArray()[0];
        CHECK(seam.find("seam")->asInt() == 0);
        CHECK(seam.find("crossfade")->asDouble() == doctest::Approx(0.01));
        CHECK(seam.find("crossfade_shape")->asString() == "linear");
    };
    handSet();
    auto& sent = recordSteps(f);
    // The last seam dragged left by 12 px (free): no crossfade; the hand-set
    // seam and the piece beside it are as stored.
    const std::size_t row = *f.view->trackLayout().indexOf(track);
    const auto seams = f.view->lanes().compSeams(row);
    REQUIRE(seams.size() == 3);
    const float x = f.view->lanes().xAt(seams[2].seconds);
    const ui::Rect right = f.rectOf(seams[2].right);
    const float y = right.y + right.h / 2;
    REQUIRE(f.view->gestures().hit({x + 2, y})->zone == views::ItemGestures::Zone::Seam);
    auto steps = f.steps();
    f.drag({x, y}, {x - 12, y}, {.mods = ui::kShift});
    REQUIRE(sent.size() == 1);
    CHECK(sent[0][0].command == "take.comp");
    CHECK_FALSE(sent[0][0].args.find("crossfade"));
    CHECK_FALSE(sent[0][0].args.find("crossfade_shape"));
    CHECK(f.steps() == steps + 1);
    REQUIRE(f.view->lanes().compSeams(row).size() == 3);
    CHECK(f.view->lanes().compSeams(row)[2].seconds < seams[2].seconds);
    CHECK(stored(pieces[0]) == a);
    CHECK(stored(pieces[1]) == b);
    handSet();
    // A click on the last piece's other lane: it takes the third piece's take
    // and joins it, no crossfade; the hand-set seam is as stored.
    pieces = ids();
    REQUIRE(pieces.size() == 4);
    const ui::Rect last = f.rectOf(pieces[3]);
    steps = f.steps();
    f.click(laneAt(last, 2, heard, last.x + last.w * 0.5f));
    REQUIRE(sent.size() == 2);
    CHECK(sent[1][0].command == "take.comp");
    CHECK_FALSE(sent[1][0].args.find("crossfade"));
    CHECK(f.steps() == steps + 1);
    CHECK(piecesOf(f, track).size() == 3);
    CHECK(f.view->lanes().compSeams(row).size() == 2);
    CHECK(stored(pieces[0]) == a);
    CHECK(stored(pieces[1]) == b);
    handSet();
    // The crossfade handle still sends one, and rebuilds every seam with it.
    const auto now = f.view->lanes().compSeams(row);
    const float xs = f.view->lanes().xAt(now[1].seconds);
    const ui::Rect r2 = f.rectOf(now[1].right);
    REQUIRE(f.view->gestures().hit({xs, r2.y + 3})->zone == views::ItemGestures::Zone::CompFade);
    f.drag({xs, r2.y + 3}, {xs + 8, r2.y + 3}, {.mods = ui::kShift});
    REQUIRE(sent.size() == 3);
    REQUIRE(sent[2][0].args.find("crossfade"));
    const auto got = requireValue(f.dispatcher->execute(
        {"take.comp.get", json::parse(R"({"item":")" + pieces[0].str() + R"("})").value(), kUser}));
    CHECK(got.find("uniform")->asBool());
    CHECK(f.item(pieces[0]).fadeOut.shape == model::FadeShape::Cos);
}

// The badge switches a comp piece as a lane click does, with take.comp;
// take.activate would leave its seam fades over one source.
TEST_CASE("a comp piece's take badge switches it with take.comp, joining its neighbours") {
    Fixture f;
    if (!f.ok) return;
    auto [it, heard] = twoTakeItem(f);
    const model::Id track = f.item(it).track;
    const double start = f.item(it).position, length = f.item(it).length;
    auto args = json::Value::object({{"item", it.str()}});
    auto span = json::Value::object({{"from", start + length / 3},
                                     {"to", start + 2 * length / 3},
                                     {"index", static_cast<std::int64_t>(1 - heard)}});
    args["spans"] = json::Value::array();
    args["spans"].push_back(span);
    REQUIRE(f.dispatcher->execute({"take.comp", args, kUser}));
    f.sync();
    auto pieces = piecesOf(f, track);
    REQUIRE(pieces.size() == 3);
    model::Id middle{};
    for (const auto& e : f.app->head().items)
        if (e.value.get() == pieces[1]) middle = e.id;
    auto& sent = recordSteps(f);
    // The middle piece's badge, at the right of its name bar: its next take
    // is the one either side plays, so the three join into one item.
    const ui::Rect r = f.rectOf(middle);
    f.click({r.right() - 16, r.y + 8});
    REQUIRE(sent.size() == 1);
    CHECK(sent[0][0].command == "take.comp");
    pieces = piecesOf(f, track);
    REQUIRE(pieces.size() == 1);
    CHECK(heardOf(*pieces[0]) == heard);
    CHECK(f.view->lanes().compSeams(*f.view->trackLayout().indexOf(track)).empty());
    // A lone item's badge still switches its take with take.activate.
    model::Id whole{};
    for (const auto& e : f.app->head().items)
        if (e.value.get() == pieces[0]) whole = e.id;
    const ui::Rect w = f.rectOf(whole);
    f.click({w.right() - 16, w.y + 8});
    REQUIRE(sent.size() == 2);
    CHECK(sent[1][0].command == "take.activate");
    CHECK(heardOf(f.item(whole)) == 1 - heard);
}

// take.comp refuses a looped item, so a swipe on one splits it and hears the
// take there, with hard cuts, as before take.comp.
TEST_CASE("a swipe on a looped item splits it and switches the middle, with hard cuts") {
    Fixture f;
    if (!f.ok) return;
    auto [it, heard] = twoTakeItem(f);
    const model::Id track = f.item(it).track;
    auto loop = json::Value::object({{"item", it.str()}, {"loop", true}});
    REQUIRE(f.dispatcher->execute({"item.set", loop, kUser}));
    f.sync();
    auto& sent = recordSteps(f);
    const auto steps = f.steps();
    const ui::Rect r = f.rectOf(it);
    f.drag(laneAt(r, 2, 1 - heard, r.x + r.w * 0.3f), laneAt(r, 2, 1 - heard, r.x + r.w * 0.6f));
    REQUIRE(sent.size() == 1);
    REQUIRE(sent[0].size() == 3);
    CHECK(sent[0][0].command == "item.split");
    CHECK(sent[0][1].command == "item.split");
    CHECK(sent[0][2].command == "take.activate");
    CHECK(f.steps() == steps + 1);
    const auto pieces = piecesOf(f, track);
    REQUIRE(pieces.size() == 3);
    CHECK(heardOf(*pieces[0]) == heard);
    CHECK(heardOf(*pieces[1]) == 1 - heard);
    CHECK(heardOf(*pieces[2]) == heard);
    CHECK(pieces[0]->fadeOut.length == 0);  // hard cuts
    CHECK(pieces[1]->fadeIn.length == 0);
    CHECK(pieces[1]->loop);
    // No comp there either: no seams, and the boundary trims.
    CHECK(f.view->lanes().compSeams(*f.view->trackLayout().indexOf(track)).empty());
    model::Id second{};
    for (const auto& e : f.app->head().items)
        if (e.value.get() == pieces[1]) second = e.id;
    const ui::Rect b = f.rectOf(second);
    const auto edge = f.view->gestures().hit({b.x + 2, b.y + b.h / 2});
    REQUIRE(edge);
    CHECK(edge->zone == views::ItemGestures::Zone::TrimLeft);
}

namespace {

// The lanes' read-back (the shell gives the app's): take.comp.get on the bus.
void wireCompQuery(Fixture& f) {
    f.view->lanes().compQuery = [&f](const json::Value& args) -> std::optional<json::Value> {
        auto r = f.dispatcher->execute({"take.comp.get", args, kUser});
        if (!r) return std::nullopt;
        return std::move(*r);
    };
}

model::Id idOf(Fixture& f, const model::Item* item) {
    for (const auto& e : f.app->head().items)
        if (e.value.get() == item) return e.id;
    return {};
}

}  // namespace

// take.comp on an edit group comps every member (docs/specs/session-model.md#comps): the grouped
// swipe, click and badge send it as for a lone track, and a member whose comp no longer reads like
// the group's breaks its seams.
TEST_CASE("an edit-grouped track comps every member with take.comp; a member that differs shows") {
    Fixture f;
    if (!f.ok) return;
    wireCompQuery(f);
    auto [it, heard] = twoTakeItem(f);
    const model::Id track = f.item(it).track;
    const double position = f.item(it).position, length = f.item(it).length;
    // A track grouped with it for edits (made after it, so its id is later:
    // the lead's track is the group's reference), holding a copy of the item
    // over the same span (the same takes, so take.comp gives both the same
    // crossfades).
    const auto other = requireValue(
        f.dispatcher->execute({"track.add", json::parse(R"({"name":"Room"})").value(), kUser}));
    const model::Id room = *model::Id::parse(other.find("track")->asString());
    auto copy = json::Value::object({{"item", it.str()}, {"to", position + length + 8}});
    const auto copied = requireValue(f.dispatcher->execute({"item.duplicate", copy, kUser}));
    json::Value move = json::Value::object();
    REQUIRE(copied.find("id"));
    move["item"] = copied.find("id")->asString();
    move["track"] = room.str();
    move["position"] = position;
    REQUIRE(f.dispatcher->execute({"item.move", move, kUser}));
    auto group = json::Value::object({{"name", "Kit"}, {"members", json::Value::array()}});
    group["members"].push_back(track.str());
    group["members"].push_back(room.str());
    auto made = requireValue(f.dispatcher->execute({"group.add", group, kUser}));
    auto links = json::Value::object(
        {{"group", made.find("group")->asString()}, {"links", json::Value::array()}});
    links["links"].push_back("edit");
    REQUIRE(f.dispatcher->execute({"group.set", links, kUser}));
    f.sync();
    REQUIRE(model::linkedItems(f.app->head(), it).size() == 2);
    auto& sent = recordSteps(f);
    // A click on the whole item: take.comp over it (take.activate would switch
    // it alone), so the member follows.
    {
        const ui::Rect r = f.rectOf(it);
        f.click(laneAt(r, 2, 1 - heard, r.x + r.w * 0.5f));
        REQUIRE(sent.size() == 1);
        REQUIRE(sent[0].size() == 1);
        CHECK(sent[0][0].command == "take.comp");
        CHECK_FALSE(sent[0][0].args.find("bypass_groups"));
        CHECK(heardOf(f.item(it)) == 1 - heard);
        const auto roomPieces = piecesOf(f, room);
        REQUIRE(roomPieces.size() == 1);
        CHECK(heardOf(*roomPieces[0]) == 1 - heard);
        REQUIRE(f.dispatcher->execute({"history.undo", json::Value::object(), kUser}));
        f.sync();
    }
    // A swipe: one take.comp, which comps both tracks alike.
    const ui::Rect r = f.rectOf(it);
    f.drag(laneAt(r, 2, 1 - heard, r.x + r.w * 0.3f), laneAt(r, 2, 1 - heard, r.x + r.w * 0.6f));
    REQUIRE(sent.size() == 2);
    REQUIRE(sent[1].size() == 1);
    CHECK(sent[1][0].command == "take.comp");
    const auto pieces = piecesOf(f, track);
    REQUIRE(pieces.size() == 3);
    CHECK(heardOf(*pieces[1]) == 1 - heard);
    const auto roomPieces = piecesOf(f, room);
    REQUIRE(roomPieces.size() == 3);
    CHECK(heardOf(*roomPieces[1]) == 1 - heard);
    // Both are comps: seams on both rows, none differing yet; the boundary
    // is the seam's, not a trim edge.
    const std::size_t leadRow = *f.view->trackLayout().indexOf(track);
    const std::size_t roomRow = *f.view->trackLayout().indexOf(room);
    {
        const auto leadSeams = f.view->lanes().compSeams(leadRow);
        const auto roomSeams = f.view->lanes().compSeams(roomRow);
        REQUIRE(leadSeams.size() == 2);
        REQUIRE(roomSeams.size() == 2);
        for (const auto& seam : leadSeams) CHECK_FALSE(seam.differs);
        for (const auto& seam : roomSeams) CHECK_FALSE(seam.differs);
        const ui::Rect b = f.rectOf(idOf(f, pieces[1]));
        const auto edge = f.view->gestures().hit({b.x + 2, b.y + b.h * 0.6f});
        REQUIRE(edge);
        CHECK(edge->zone == views::ItemGestures::Zone::Seam);
    }
    // A fade of the member's middle piece set for it alone (bypass_groups, as
    // an agent can): its comp no longer reads like the group's (take.comp.get
    // lists it in differing_members), and its seams, only its, are broken.
    auto fade = json::Value::object(
        {{"item", idOf(f, roomPieces[1]).str()}, {"fade_in", 0.3}, {"bypass_groups", true}});
    REQUIRE(f.dispatcher->execute({"item.set", fade, kUser}));
    f.sync();
    {
        auto ask = json::Value::object({{"item", it.str()}});
        const auto back = requireValue(f.dispatcher->execute({"take.comp.get", ask, kUser}));
        const json::Value* differing = back.find("differing_members");
        REQUIRE(differing);
        REQUIRE(differing->asArray().size() == 1);
        CHECK(differing->asArray()[0].asString() == room.str());
        const auto leadSeams = f.view->lanes().compSeams(leadRow);
        const auto roomSeams = f.view->lanes().compSeams(roomRow);
        REQUIRE(roomSeams.size() == 2);
        for (const auto& seam : leadSeams) CHECK_FALSE(seam.differs);
        for (const auto& seam : roomSeams) CHECK(seam.differs);
    }
    auto differing = [&] {
        auto ask = json::Value::object({{"item", it.str()}});
        const auto back = requireValue(f.dispatcher->execute({"take.comp.get", ask, kUser}));
        std::vector<std::string> out;
        for (const auto& t : back.find("differing_members")->asArray()) out.push_back(t.asString());
        return out;
    };
    // An ordinary gesture on the lead sends no crossfade, so each member
    // keeps the seams its spans do not touch: a lane click on the lead's last
    // piece (it joins the middle one) leaves the member's first seam, faded
    // for it alone, as it is. The member still differs, its line still broken.
    {
        const ui::Rect p = f.rectOf(idOf(f, pieces[2]));
        f.click(laneAt(p, 2, 1 - heard, p.x + p.w * 0.5f));
        REQUIRE(sent.size() == 3);
        CHECK(sent[2][0].command == "take.comp");
        CHECK_FALSE(sent[2][0].args.find("crossfade"));
        const auto leadSeams = f.view->lanes().compSeams(leadRow);
        const auto roomSeams = f.view->lanes().compSeams(roomRow);
        REQUIRE(leadSeams.size() == 1);
        REQUIRE(roomSeams.size() == 1);
        CHECK_FALSE(leadSeams[0].differs);
        CHECK(roomSeams[0].differs);
        REQUIRE(piecesOf(f, room).size() == 2);
        CHECK(piecesOf(f, room)[1]->fadeIn.length == doctest::Approx(0.3));
        CHECK(differing() == std::vector<std::string>{room.str()});
    }
    // The crossfade handle on the lead sends the comp's crossfade, which
    // remakes every seam of every member: the member is in step again.
    const double pps = f.view->viewport().pixelsPerSecond;
    auto dragHandle = [&](std::size_t row, double seconds, unsigned mods) {
        const auto seam = f.view->lanes().compSeams(row).at(0);
        const ui::Rect hr = f.rectOf(seam.right);
        const float x = f.view->lanes().xAt(seam.seconds);
        REQUIRE(f.view->gestures().hit({x, hr.y + 3}));
        REQUIRE(f.view->gestures().hit({x, hr.y + 3})->zone == views::ItemGestures::Zone::CompFade);
        f.drag({x, hr.y + 3}, {x + static_cast<float>(seconds / 2 * pps), hr.y + 3},
               {.mods = mods});
    };
    dragHandle(leadRow, 0.5, ui::kShift);
    REQUIRE(sent.size() == 4);
    REQUIRE(sent[3][0].args.find("crossfade"));
    CHECK_FALSE(sent[3][0].args.find("bypass_groups"));
    for (const auto& seam : f.view->lanes().compSeams(roomRow)) CHECK_FALSE(seam.differs);
    CHECK(differing().empty());
    // Held with Alt, the member's handle sets its crossfade alone (1 s): it
    // differs again. A seam drag on the lead, without Alt, moves the seam on
    // both; the member's moved seam takes its own crossfade, not the lead's,
    // and it still differs until the lead's crossfade is set again.
    dragHandle(roomRow, 1.0, ui::kShift | ui::kAlt);
    REQUIRE(sent.size() == 5);
    CHECK(sent[4][0].args.find("bypass_groups"));
    CHECK(piecesOf(f, room)[1]->fadeIn.length == doctest::Approx(1.0).epsilon(0.02));
    CHECK(piecesOf(f, track)[1]->fadeIn.length == doctest::Approx(0.5).epsilon(0.02));
    CHECK(differing() == std::vector<std::string>{room.str()});
    {
        const auto seam = f.view->lanes().compSeams(leadRow).at(0);
        const ui::Rect sr = f.rectOf(seam.right);
        const float x = f.view->lanes().xAt(seam.seconds), y = sr.y + sr.h / 2;
        f.drag({x, y}, {x + 12, y}, {.mods = ui::kShift});
        REQUIRE(sent.size() == 6);
        CHECK_FALSE(sent[5][0].args.find("crossfade"));
        CHECK_FALSE(sent[5][0].args.find("bypass_groups"));
        CHECK(f.view->lanes().compSeams(roomRow).at(0).seconds ==
              doctest::Approx(f.view->lanes().compSeams(leadRow).at(0).seconds));
        CHECK(f.view->lanes().compSeams(leadRow).at(0).seconds > seam.seconds);
        CHECK(piecesOf(f, room)[1]->fadeIn.length == doctest::Approx(1.0).epsilon(0.02));
        CHECK(piecesOf(f, track)[1]->fadeIn.length == doctest::Approx(0.5).epsilon(0.02));
        CHECK(f.view->lanes().compSeams(roomRow).at(0).differs);
        CHECK(differing() == std::vector<std::string>{room.str()});
    }
}

namespace {

struct Band {
    model::Id it, track, other, otherItem;
    std::size_t heard = 0;
};

Band bandOf(Fixture& f, bool locked) {
    Band b;
    auto [it, heard] = twoTakeItem(f);
    b.it = it;
    b.heard = heard;
    b.track = f.item(it).track;
    const double position = f.item(it).position, length = f.item(it).length;
    const auto other = requireValue(f.dispatcher->execute(
        {"track.add", json::parse(locked ? R"({"name":"Room"})" : R"({"name":"Bass"})").value(),
         kUser}));
    b.other = *model::Id::parse(other.find("track")->asString());
    if (locked) {
        auto copy = json::Value::object({{"item", it.str()}, {"to", position + length + 8}});
        const auto copied = requireValue(f.dispatcher->execute({"item.duplicate", copy, kUser}));
        b.otherItem = *model::Id::parse(copied.find("id")->asString());
        auto move = json::Value::object(
            {{"item", b.otherItem.str()}, {"track", b.other.str()}, {"position", position}});
        REQUIRE(f.dispatcher->execute({"item.move", move, kUser}));
        auto lock = json::Value::object({{"item", b.otherItem.str()}, {"locked", true}});
        REQUIRE(f.dispatcher->execute({"item.set", lock, kUser}));
    } else {
        auto add = json::Value::object(
            {{"track", b.other.str()}, {"position", position}, {"notation", "1: C2:q r:*"}});
        auto bass = requireValue(f.dispatcher->execute({"item.add", add, kUser}));
        b.otherItem = *model::Id::parse(bass.find("item")->asString());
        auto len = json::Value::object({{"item", b.otherItem.str()}, {"length", length}});
        REQUIRE(f.dispatcher->execute({"item.set", len, kUser}));
    }
    auto group = json::Value::object({{"name", "Band"}, {"members", json::Value::array()}});
    group["members"].push_back(b.track.str());
    group["members"].push_back(b.other.str());
    auto made = requireValue(f.dispatcher->execute({"group.add", group, kUser}));
    auto links = json::Value::object(
        {{"group", made.find("group")->asString()}, {"links", json::Value::array()}});
    links["links"].push_back("edit");
    REQUIRE(f.dispatcher->execute({"group.set", links, kUser}));
    f.sync();
    return b;
}

std::size_t itemsOn(Fixture& f, model::Id track) {
    std::size_t n = 0;
    for (const auto& e : f.app->head().items)
        if (e.value->track == track) ++n;
    return n;
}

}  // namespace

// A one-take member (a bass beside drum takes) is passed over by the group's
// take.comp (skipped_tracks, one_take), so the drums comp without Alt and the
// bass is left as it was.
TEST_CASE("a grouped comp passes over a one-take member: the drums comp without Alt") {
    Fixture f;
    if (!f.ok) return;
    wireCompQuery(f);
    const Band b = bandOf(f, false);
    std::vector<Error> errors;
    f.view->gestures().onError = [&](const Error& e) { errors.push_back(e); };
    auto& sent = recordSteps(f);
    const model::Item bassBefore = f.item(b.otherItem);
    const std::size_t row = *f.view->trackLayout().indexOf(b.track);
    const ui::Rect r = f.rectOf(b.it);
    f.drag(laneAt(r, 2, 1 - b.heard, r.x + r.w * 0.3f),
           laneAt(r, 2, 1 - b.heard, r.x + r.w * 0.6f));
    REQUIRE(sent.size() == 1);
    CHECK(sent[0][0].command == "take.comp");
    CHECK_FALSE(sent[0][0].args.find("bypass_groups"));
    CHECK(errors.empty());
    const auto pieces = piecesOf(f, b.track);
    REQUIRE(pieces.size() == 3);
    CHECK(heardOf(*pieces[1]) == 1 - b.heard);
    CHECK(f.view->lanes().compSeams(row).size() == 2);
    // The bass: one item, where and as long as it was, with its one take.
    REQUIRE(itemsOn(f, b.other) == 1);
    const model::Item& bass = f.item(b.otherItem);
    CHECK(bass.position == bassBefore.position);
    CHECK(bass.length == bassBefore.length);
    CHECK(bass.takes == bassBefore.takes);
    // A member passed over does not read as differing.
    CHECK(f.view->lanes().compSeams(*f.view->trackLayout().indexOf(b.other)).empty());
    for (const auto& seam : f.view->lanes().compSeams(row)) CHECK_FALSE(seam.differs);
}

// A group track that cannot follow (here a locked copy of the item) refuses the
// group's take.comp before anything is written; the refusal in the status line
// says to hold Alt, and nothing changes. With
// Alt the gesture comps this track alone (bypass_groups), as Alt moves a fader
// alone.
TEST_CASE("a grouped comp a track cannot follow is refused and names Alt; Alt comps alone") {
    Fixture f;
    if (!f.ok) return;
    wireCompQuery(f);
    const Band b = bandOf(f, true);
    std::vector<Error> errors;
    f.view->gestures().onError = [&](const Error& e) { errors.push_back(e); };
    auto& sent = recordSteps(f);
    const std::uint64_t version = f.app->head().version;
    const std::size_t row = *f.view->trackLayout().indexOf(b.track);
    const ui::Rect r = f.rectOf(b.it);
    // The swipe: one take.comp for the group, refused before anything is written.
    f.drag(laneAt(r, 2, 1 - b.heard, r.x + r.w * 0.3f),
           laneAt(r, 2, 1 - b.heard, r.x + r.w * 0.6f));
    REQUIRE(sent.size() == 1);
    CHECK(sent[0][0].command == "take.comp");
    CHECK_FALSE(sent[0][0].args.find("bypass_groups"));
    REQUIRE(errors.size() == 1);
    CHECK(errors[0].code == "item.locked");
    // The engine names the member in the path, which is what the words key on.
    CHECK(errors[0].path == "/args/members/" + b.other.str() + "/items/" + b.otherItem.str());
    CHECK(errors[0].message.ends_with(": unlock it, or hold Alt to comp this track alone"));
    // Nothing changed: the same version, one whole item, no seams.
    CHECK(f.app->head().version == version);
    CHECK(piecesOf(f, b.track).size() == 1);
    CHECK(heardOf(f.item(b.it)) == b.heard);
    CHECK(f.view->lanes().compSeams(row).empty());
    // A lane click on the whole item is refused the same way.
    f.click(laneAt(r, 2, 1 - b.heard, r.x + r.w * 0.5f));
    REQUIRE(errors.size() == 2);
    CHECK(errors[1].code == "item.locked");
    CHECK(f.app->head().version == version);
    // With Alt the swipe comps this track alone; the locked copy is untouched.
    f.drag(laneAt(r, 2, 1 - b.heard, r.x + r.w * 0.3f), laneAt(r, 2, 1 - b.heard, r.x + r.w * 0.6f),
           {.mods = ui::kAlt});
    REQUIRE(sent.size() == 3);
    const json::Value* bypass = sent[2][0].args.find("bypass_groups");
    REQUIRE(bypass);
    CHECK(bypass->asBool());
    CHECK(errors.size() == 2);
    const auto pieces = piecesOf(f, b.track);
    REQUIRE(pieces.size() == 3);
    CHECK(heardOf(*pieces[1]) == 1 - b.heard);
    CHECK(itemsOn(f, b.other) == 1);
    CHECK(f.item(b.otherItem).locked);
    CHECK(f.view->lanes().compSeams(row).size() == 2);
}

// take.comp's warnings reach the status line's note, and the left piece's take
// badge keeps its press when a long crossfade brings it within the seam's
// reach.
TEST_CASE("a comp's warnings go to the status note; the badge wins over a seam beside it") {
    Fixture f;
    if (!f.ok) return;
    auto [it, heard] = twoTakeItem(f);
    const model::Id track = f.item(it).track;
    const double start = f.item(it).position, length = f.item(it).length;
    // A comp with a 2 s crossfade: at 16 px a second, each seam's crossfade
    // is 32 px wide, so the left piece's badge reaches the seam's zone.
    auto args = json::Value::object({{"item", it.str()}});
    auto span = json::Value::object({{"from", start + length / 3},
                                     {"to", start + 2 * length / 3},
                                     {"index", static_cast<std::int64_t>(1 - heard)}});
    args["spans"] = json::Value::array();
    args["spans"].push_back(span);
    args["crossfade"] = 2.0;
    REQUIRE(f.dispatcher->execute({"take.comp", args, kUser}));
    f.sync();
    const std::size_t row = *f.view->trackLayout().indexOf(track);
    const auto seams = f.view->lanes().compSeams(row);
    REQUIRE(seams.size() == 2);
    auto& g = f.view->gestures();
    const float x = f.view->lanes().xAt(seams[0].seconds);
    const ui::Rect left = f.rectOf(seams[0].left);
    REQUIRE(left.right() - x > 12);  // the crossfade's half reaches past the zone
    const auto onBadge = g.hit({x, left.y + 8});
    REQUIRE(onBadge);
    CHECK(onBadge->takeBadge);
    CHECK(onBadge->item == seams[0].left);
    // Below the name bar the seam keeps its press.
    CHECK(g.hit({x, left.y + left.h / 2})->zone == views::ItemGestures::Zone::Seam);
    // A swipe of a narrow stretch keeps the 2 s crossfade, which the short
    // piece clamps: take.comp's warning goes to the note.
    std::vector<std::string> notices;
    g.onNotice = [&](const std::string& n) { notices.push_back(n); };
    const ui::Rect first = f.rectOf(seams[0].left);
    const float mid = first.x + first.w * 0.4f;
    f.drag(laneAt(first, 2, 1 - heard, mid), laneAt(first, 2, 1 - heard, mid + 8),
           {.mods = ui::kShift});
    REQUIRE(notices.size() == 1);
    CHECK(notices[0].find("shorter") != std::string::npos);
}

namespace {

// The generated item with two takes, given two more: four in all.
model::Id fourTakeItem(Fixture& f) {
    std::optional<model::Id> it;
    for (const auto& e : f.app->head().items)
        if (e.value->takes.size() == 2) it = e.id;
    REQUIRE(it);
    for (int k = 0; k < 2; ++k) {
        auto add = json::Value::object({{"item", it->str()}, {"from", f.item(*it).takes[0].str()}});
        REQUIRE(f.dispatcher->execute({"take.add", std::move(add), kUser}));
    }
    f.sync();
    REQUIRE(f.item(*it).takes.size() == 4);
    return *it;
}

ui::Point laneAt(Fixture& f, model::Id it, std::size_t lane) {
    const ui::Rect r = f.rectOf(it);
    const ui::Rect l = views::Lanes::takeLaneRect(r, f.item(it).takes.size(), lane);
    return onItem(f, it, l.y + l.h / 2);
}

}  // namespace

TEST_CASE("takes: show all takes spreads them out; a lane is heard, deleted from the Item menu") {
    Fixture f;
    if (!f.ok) return;
    const model::Id it = fourTakeItem(f);
    const double bar = static_cast<double>(views::TrackLayout::kTakeBar),
                 base = static_cast<double>(views::TrackLayout::kDefaultHeight);
    const ui::Rect compact = f.rectOf(it);
    CHECK_FALSE(views::Lanes::showsTakeLanes(compact, 4));  // too many for the row
    barMenu(f, it);
    const auto steps = f.steps();
    pick(f, "Show all takes");
    CHECK(f.view->trackLayout().takesExpanded(it));
    CHECK(f.steps() == steps);  // a view, not an edit
    const auto row = *f.view->trackLayout().indexOf(f.item(it).track);
    views::Viewport vp = f.view->viewport();  // the tall row in sight
    vp.scrollY = f.view->trackLayout().yOf(row);
    f.view->setViewport(vp);
    f.sync();
    const ui::Rect r = f.rectOf(it);
    REQUIRE(views::Lanes::showsTakeLanes(r, 4));
    REQUIRE(f.view->lanesRect().contains(laneAt(f, it, 3)));
    gui::test::snapshot(*f.root, "takes-expanded.png");
    CHECK(f.view->trackLayout().heightOf(row) == doctest::Approx(bar + 4 * base));
    // A click on the third lane hears the third take.
    f.click(laneAt(f, it, 2));
    CHECK(*f.item(it).activeTake == f.item(it).takes[2]);
    // Heard, the second take is deleted from the Item menu.
    const model::Id second = f.item(it).takes[1];
    f.click(laneAt(f, it, 1));
    barMenu(f, it);
    pick(f, "Delete take ");
    REQUIRE(f.item(it).takes.size() == 3);
    CHECK(std::find(f.item(it).takes.begin(), f.item(it).takes.end(), second) ==
          f.item(it).takes.end());
    CHECK(f.view->trackLayout().heightOf(row) == doctest::Approx(bar + 3 * base));
    // Shown again: the menu entry is checked and hides them.
    barMenu(f, it);
    pick(f, "Show all takes");
    CHECK_FALSE(f.view->trackLayout().takesExpanded(it));
    CHECK(f.view->trackLayout().heightOf(row) == doctest::Approx(base));
    // Keep only the selected take: the heard one stays, in one undo step.
    const model::Id heard = *f.item(it).activeTake;
    const auto before = f.steps();
    barMenu(f, it);
    pick(f, "Keep only the selected take");
    CHECK(f.item(it).takes == std::vector<model::Id>{heard});
    CHECK(f.steps() == before + 1);
}

TEST_CASE("takes: Ctrl-drag takes one out to another track; explode spreads the rest") {
    Fixture f;
    if (!f.ok) return;
    const model::Id it = fourTakeItem(f);
    const model::Id heard = *f.item(it).activeTake;
    const model::Id home = f.item(it).track;
    const auto row = *f.view->trackLayout().indexOf(home);
    std::optional<std::size_t> other;
    for (std::size_t k = 0; k < f.view->trackLayout().rowCount(); ++k)
        if (k != row && f.view->trackLayout().rows()[k].type == model::StripType::Channel &&
            !f.view->trackLayout().rows()[k].lane())
            other = k;
    REQUIRE(other);
    const ui::Rect r = f.rectOf(it);
    const ui::Rect target = f.view->rowRect(*other);
    const std::size_t items = f.app->head().items.size();
    const auto steps = f.steps();
    // Compact (no lanes): the heard take comes out.
    const ui::Point from = onItem(f, it, r.y + r.h - 8);
    f.drag(from, {from.x + 2 * f.beatPx(), target.y + 10}, {.mods = ui::kCtrl});
    CHECK(f.steps() == steps + 1);
    REQUIRE(f.app->head().items.size() == items + 1);
    CHECK(f.item(it).takes.size() == 3);
    const auto sel = f.view->gestures().selection();
    REQUIRE(sel.size() == 1);
    CHECK(f.item(sel[0]).takes == std::vector<model::Id>{heard});
    CHECK(f.item(sel[0]).track == f.view->trackLayout().rows()[*other].track);
    // Explode the remaining three along the track, in recording order.
    const auto takes = f.item(it).takes;
    barMenu(f, it);
    pick(f, "Explode takes in sequence");
    CHECK(f.item(it).takes == std::vector<model::Id>{takes[0]});
    std::vector<const model::Item*> along;
    for (const auto& e : f.app->head().items)
        if (e.value->track == home && e.value->takes.size() == 1 &&
            std::find(takes.begin(), takes.end(), e.value->takes[0]) != takes.end())
            along.push_back(e.value.get());
    REQUIRE(along.size() == 3);
    std::sort(along.begin(), along.end(),
              [](auto* a, auto* b) { return a->position < b->position; });
    for (std::size_t k = 0; k < 3; ++k) CHECK(along[k]->takes[0] == takes[k]);
}

namespace {
void renderThrough(Fixture& f, gui::AudioEdit& edits) {
    f.view->gestures().onRenderFx = [&edits](const auto& items, auto take, const auto& mode,
                                             bool deleteFx) {
        edits.renderFx(items, take, mode, deleteFx);
    };
}
}  // namespace

TEST_CASE("takes: explode onto new tracks; render an item with FX as a new take") {
    Fixture f;
    if (!f.ok) return;
    const model::Id it = fourTakeItem(f);
    const std::size_t tracks = f.app->head().tracks.size();
    barMenu(f, it);
    pick(f, "Explode takes onto new tracks");
    CHECK(f.app->head().tracks.size() == tracks + 3);
    CHECK(f.item(it).takes.size() == 1);
    // An audio item with one take: the renders are the last two rows.
    const model::Id audio = f.itemOnRow(0);
    REQUIRE(f.item(audio).takes.size() == 1);
    const ui::Rect ra = f.rectOf(audio);
    rightClick(f, onItem(f, audio, ra.y + ra.h / 2));
    gui::AudioEdit edits(*f.commands);
    renderThrough(f, edits);
    pick(f, "Render with FX as a new take");
    CHECK(f.item(audio).takes.size() == 1);  // it goes on in the background
    f.finish(edits);
    REQUIRE(f.item(audio).takes.size() == 2);
    const model::Take& made = *f.app->head().takes.find(*f.item(audio).activeTake);
    CHECK(made.name.ends_with("(FX)"));
}

TEST_CASE("the renders act on every selected item; deleting FX empties their tracks' chains") {
    Fixture f;
    if (!f.ok) return;
    const model::Id audio = f.itemOnRow(0), midi = f.itemOnRow(1, true);
    const model::Id track = f.item(audio).track;
    auto listed =
        requireValue(f.dispatcher->execute({"plugin.list", json::Value::object(), kUser}));
    for (const json::Value& p : listed["plugins"].asArray())  // an effect, where there is one
        if (!(p.find("instrument") && p.find("instrument")->asBool()) &&
            f.dispatcher->execute({"fx.add",
                                   json::parse(R"({"track":")" + track.str() + R"(","plugin":")" +
                                               p.find("id")->asString() + R"("})")
                                       .value(),
                                   kUser}))
            break;
    f.sync();
    f.view->gestures().select({audio, midi});
    const auto steps = f.steps();
    const ui::Rect r = f.rectOf(audio);
    rightClick(f, onItem(f, audio, r.y + r.h / 2));
    gui::AudioEdit edits(*f.commands);
    renderThrough(f, edits);
    std::string said;
    f.notices.onSay = f.notices.onError = [&](const auto& text) { said = text; };
    pick(f, "Render with FX, deleting FX");
    f.finish(edits);
    CHECK(said.starts_with("Rendered with FX"));
    CHECK(f.steps() == steps + 1);
    for (model::Id id : {audio, midi}) {
        const model::Take& tk = *f.app->head().takes.find(*f.item(id).activeTake);
        CHECK(tk.name.ends_with("(FX)"));
        CHECK(tk.source->kind != model::Kind::Midi);
    }
    CHECK(f.app->head().tracks.find(track)->chain.empty());
    CHECK(f.app->head().tracks.find(f.item(midi).track)->chain.empty());
}
