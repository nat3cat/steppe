// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Recording over an item makes a take of it (ADR-0014).
#include <doctest/doctest.h>
#include <supple/test/result.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <numbers>
#include <regex>
#include <set>
#include <string>
#include <tuple>

#include "../../../../tests/file_platform.h"
#include "commands/command_helpers.h"
#include "engine_fixture.h"
#include "realtime/realtime_common.h"
#include "recording/recording_files.h"
#include "supple/audio/audio_file.h"
#include "supple/base/files.h"
#include "supple/engine/app.h"
#include "supple/json/json.h"
#include "supple/json/parse.h"
#include "supple/model/audio_warp.h"
#include "supple/model/comp.h"
#include "supple/model/project_file.h"
#include "supple/model/schemas.h"

using namespace supple;
using namespace supple::engine;
using namespace engine_fixture;
namespace fs = std::filesystem;

namespace {
const cmd::Origin origin{cmd::Origin::Type::Test, "take-stack", {}};
constexpr double kRate = 48000.0;

// Unique to this process and call (ctest runs the tests in parallel).
fs::path uniqueDir(const std::string& prefix) {
    static std::atomic<unsigned> next{0};
    return fs::temp_directory_path() /
           (prefix + std::to_string(test::processId()) + "-" + std::to_string(next.fetch_add(1)));
}

struct StackFixture {
    fs::path dir = uniqueDir("take-stack-");
    EngineRegistry registry;
    std::unique_ptr<EngineApp> app;
    std::unique_ptr<cmd::Dispatcher> bus;

    // tr_1 "Audio" with one item (it_1, one take) of two seconds from position 0: four beats at
    // 120 bpm.
    // `failingComp`: a take.comp version 2 that writes something and refuses, found before the real
    // one (the registry answers the highest version), to see how a commit survives a refusal.
    explicit StackFixture(double baseSeconds = 2.0, bool failingComp = false) {
        AppOptions options;
        options.workdir = dir;
        options.pluginPath = {FIXTURE_CLAP_PATH};
        app = createApp(options, model::Project::linear());
        if (failingComp) {
            cmd::Command<cmd::NoArgs, cmd::NoArgs> fail;
            fail.name = "take.comp";
            fail.version = 2;
            fail.kind = cmd::Kind::Edit;
            fail.exposure = cmd::Exposure::Internal;
            fail.args = schema::object<cmd::NoArgs>("test_comp_args").build();
            fail.result = schema::object<cmd::NoArgs>("test_comp_result").build();
            fail.run = [](const cmd::NoArgs&, cmd::Context& ctx) -> Result<cmd::NoArgs> {
                ctx.service<EngineApp>().txn().modify<model::Track>(
                    model::kMaster, [](auto& tr) { tr.name = "half done"; });
                return Error("comp.span", "deliberate refusal after a write");
            };
            registry.add(std::move(fail));
        }
        bus = std::make_unique<cmd::Dispatcher>(registry, *app);
        run("track.add", R"({"name":"Audio"})");
        const auto file = writeTone("base.wav", baseSeconds, 220.0);
        auto add = *json::parse(R"({"track":"tr_1","position":0})");
        add["audio_file"] = file.string();
        run("item.add", json::writeCompact(add));
    }
    ~StackFixture() {
        bus.reset();
        app.reset();
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    fs::path writeTone(const std::string& name, double seconds, double hz) const {
        audio::AudioData data;
        data.sampleRate = kRate;
        data.channels.assign(2, std::vector<float>(static_cast<std::size_t>(seconds * kRate)));
        for (std::size_t n = 0; n < data.channels[0].size(); ++n)
            data.channels[0][n] = data.channels[1][n] = static_cast<float>(
                0.5 * std::sin(2 * std::numbers::pi * hz * static_cast<double>(n) / kRate));
        const auto file = app->mediaDir() / name;
        fs::create_directories(file.parent_path());
        REQUIRE(audio::writeWav(file, data));
        return file;
    }
    // A pass as the recorder leaves it: in the recordings folder with its sidecar, so that
    // project.recover can place it. `loopSeconds` > 0: passes of that loop over `seconds` of
    // audio, the loop starting at `from`.
    RecordedTake onDisk(const std::string& name, double from, double seconds, model::Id track,
                        double loopSeconds = 0) {
        RecordedTake r = pass("rec/" + name, from, seconds, 440.0, track);
        engine::detail::RecordingInfo side{track, r.startSample, kRate, {}, 0, 0};
        if (loopSeconds > 0) {
            r.loop.start = r.startSample;
            r.loop.end = r.startSample + static_cast<std::int64_t>(loopSeconds * kRate);
            const auto per = static_cast<std::int64_t>(loopSeconds * kRate);
            for (std::int64_t at = 0; at < r.frames; at += per)
                r.segments.push_back({at, r.startSample});
            r.segments.erase(r.segments.begin());  // pass() put one in already
            side.loopStart = r.loop.start;
            side.loopEnd = r.loop.end;
        }
        side.segments = r.segments;
        REQUIRE(engine::detail::writeSidecar(r.file, side));
        return r;
    }
    Result<json::Value> call(const char* command, std::string_view args = "{}") {
        auto parsed = json::parse(args);
        REQUIRE_MESSAGE(parsed, "arguments of " << std::string(command) << " are not JSON");
        return bus->execute({command, *parsed, origin});
    }
    json::Value run(const char* command, std::string_view args = "{}") {
        return requireValue(call(command, args));
    }
    // A pass of `seconds` heard from `from` seconds on, one run.
    RecordedTake pass(const std::string& name, double from, double seconds, double hz = 440.0,
                      model::Id track = model::Id{model::Kind::Track, 1}) {
        RecordedTake r;
        r.track = track;
        r.file = writeTone(name, seconds, hz);
        r.sampleRate = kRate;
        r.frames = static_cast<std::int64_t>(seconds * kRate);
        r.startSample = static_cast<std::int64_t>(from * kRate);
        r.segments = {{0, r.startSample}};
        return r;
    }
    // The items of tr_1 on its main lane, in time order.
    std::vector<model::Id> pieces(model::Id track = model::Id{model::Kind::Track, 1}) const {
        const model::Session s = app->head();
        std::vector<model::Id> out;
        for (const auto& e : s.items)
            if (e.value->track == track && !e.value->lane) out.push_back(e.id);
        std::sort(out.begin(), out.end(), [&](model::Id a, model::Id b) {
            const double pa = s.items.find(a)->position, pb = s.items.find(b)->position;
            return pa == pb ? a < b : pa < pb;
        });
        return out;
    }
    // The master, left channel, from 0 to `seconds`, offline.
    std::vector<float> render(const model::Session& session, double seconds) const {
        auto pool = makePool();
        auto out = requireValue(renderOffline(
            session, pool, {.startSeconds = 0, .endSeconds = seconds, .projectDir = dir}));
        return out.audio.channels[0];
    }
    const model::Item& item(unsigned n) const {
        return *app->head().items.find(model::Id{model::Kind::Item, n});
    }
    const model::Take& take(model::Id id) const { return *app->head().takes.find(id); }
    static bool warned(const RecordedInfo& info, std::string_view code) {
        return std::any_of(info.warnings.begin(), info.warnings.end(),
                           [&](const RecordingWarning& w) { return w.code == code; });
    }
};
}  // namespace

TEST_CASE("a pass inside an item is heard where it was recorded, the rest plays what it did") {
    StackFixture f;
    // 0.5 s long, heard from 0.5 s: inside the item's two seconds.
    auto done = requireValue(f.app->commitTakes({f.pass("inside.wav", 0.5, 0.5)}));
    REQUIRE(done.size() == 1);
    // One comp of three pieces (before, the pass, after), no layered item over it.
    const auto pieces = f.pieces();
    REQUIRE(pieces.size() == 3);
    for (const auto id : pieces) {
        const model::Item& it = *f.app->head().items.find(id);
        REQUIRE(it.takes.size() == 2);  // every piece keeps the original and has the new pass
        CHECK(f.take(it.takes[1]).name == "inside");
    }
    const auto activeIndex = [&](model::Id id) {
        const model::Item& it = *f.app->head().items.find(id);
        return std::find(it.takes.begin(), it.takes.end(), *it.activeTake) - it.takes.begin();
    };
    CHECK(activeIndex(pieces[0]) == 0);  // before the pass: what played
    CHECK(activeIndex(pieces[1]) == 1);  // the pass
    CHECK(activeIndex(pieces[2]) == 0);  // after it
    // The first piece begins where the item did; the last ends where it ended.
    const auto& head = *f.app->head().items.find(pieces[0]);
    const auto& tail = *f.app->head().items.find(pieces[2]);
    CHECK(head.position == doctest::Approx(0.0));
    CHECK(tail.position + tail.length == doctest::Approx(4.0));  // beats
    // The new take reads the recording by the timeline: the middle piece starts 5 ms before the
    // pass (its crossfade), so the take starts 5 ms before the file does.
    const auto& middle = *f.app->head().items.find(pieces[1]);
    CHECK(f.take(middle.takes[1]).startOffset == doctest::Approx(-0.005).epsilon(0.01));
    CHECK(done[0].stacked);
    CHECK(done[0].item == pieces[0].str());
    CHECK_FALSE(StackFixture::warned(done[0], "record.stack_skipped"));
}

TEST_CASE("a pass that covers the item is a take of it as long as the item") {
    StackFixture f;
    auto done = requireValue(f.app->commitTakes({f.pass("cover.wav", 0.0, 3.0)}));
    CHECK(f.app->head().items.size() == 1);
    const model::Item& item = f.item(1);
    CHECK(item.length == doctest::Approx(4.0));  // beats: unchanged
    REQUIRE(item.takes.size() == 2);
    CHECK(f.take(item.takes[1]).startOffset == doctest::Approx(0.0));
    // The last second of the pass lies past the item and stays in the file, hidden.
    CHECK(StackFixture::warned(done[0], "record.take_beyond_item"));
}

TEST_CASE("a pass that starts before an item and runs into it is a new item, and says so") {
    StackFixture f;
    f.run("item.move", R"({"item":"it_1","position":2})");            // the item is beats 2 to 6
    auto done = f.app->commitTakes({f.pass("early.wav", 0.5, 2.0)});  // 0.5 s to 2.5 s
    REQUIRE(done);
    CHECK(f.app->head().items.size() == 2);  // layered, as before
    CHECK(f.item(1).takes.size() == 1);
    REQUIRE_FALSE((*done)[0].warnings.empty());
    CHECK(StackFixture::warned((*done)[0], "record.stack_skipped"));
    const auto& w = (*done)[0].warnings.front();
    CHECK(w.message.find("it_1") != std::string::npos);
    CHECK_FALSE(w.hint.empty());
    CHECK_FALSE((*done)[0].stacked);
}

TEST_CASE("a pass that starts clear of every item is a new item without a warning") {
    StackFixture f;
    auto done = requireValue(f.app->commitTakes({f.pass("later.wav", 5.0, 1.0)}));
    CHECK(f.app->head().items.size() == 2);
    CHECK(done[0].warnings.empty());
}

TEST_CASE("a locked or looped item is not stacked into, and the pass says why") {
    SUBCASE("locked") {
        StackFixture f;
        f.run("item.set", R"({"item":"it_1","locked":true})");
        auto done = requireValue(f.app->commitTakes({f.pass("p.wav", 0.5, 0.5)}));
        CHECK(f.app->head().items.size() == 2);
        REQUIRE(StackFixture::warned(done[0], "record.stack_skipped"));
        CHECK(done[0].warnings.front().message.find("locked") != std::string::npos);
    }
    SUBCASE("looped") {
        StackFixture f;
        f.run("item.set", R"({"item":"it_1","loop":true})");
        auto done = requireValue(f.app->commitTakes({f.pass("p.wav", 0.5, 0.5)}));
        CHECK(f.app->head().items.size() == 2);
        CHECK(StackFixture::warned(done[0], "record.stack_skipped"));
    }
}

TEST_CASE("record.set {stack_takes: false} lays every pass as an item again") {
    StackFixture f;
    CHECK(f.run("record.get").find("stack_takes")->asBool());  // the default
    CHECK_FALSE(f.run("record.set", R"({"stack_takes":false})").find("stack_takes")->asBool());
    CHECK_FALSE(f.run("record.get").find("stack_takes")->asBool());
    auto done = requireValue(f.app->commitTakes({f.pass("inside.wav", 0.5, 0.5)}));
    CHECK(f.app->head().items.size() == 2);
    CHECK(done[0].warnings.empty());
    CHECK_FALSE(done[0].stacked);
    // Back on: the next pass stacks.
    f.run("record.set", R"({"stack_takes":true})");
    auto again = requireValue(f.app->commitTakes({f.pass("again.wav", 0.25, 0.25)}));
    CHECK(again[0].stacked);
}

TEST_CASE("a recovery never stacks") {
    StackFixture f;
    auto done =
        requireValue(f.app->commitTakes({f.pass("inside.wav", 0.5, 0.5)}, "recover", false));
    CHECK(f.app->head().items.size() == 2);
    CHECK_FALSE(done[0].stacked);
}

TEST_CASE("the decision is stored: a replay does not read the setting") {
    // record.commit as history stores it: `stack` true makes a take, false or absent lays items,
    // whatever the setting is at replay time.
    auto commit = [](StackFixture& f, std::string_view stack) {
        const auto file = f.writeTone("replay.wav", 0.5, 440.0);
        auto args = *json::parse(R"({"takes":[{"track":"tr_1","hash":"","start_sample":24000,
            "frames":24000,"loop_start":0,"loop_end":0,"overflow_frames":0,"midi":false,
            "events":[],"sample_rate":48000,"segments":[{"file_frame":0,"timeline":24000}]}],
            "punch":{"enabled":false,"start":0,"end":0}})");
        args["takes"].asArray()[0]["file"] = file.string();
        if (!stack.empty()) args["stack"] = stack == "true";
        auto done = f.bus->execute({"record.commit", args, origin});
        REQUIRE(done);
    };
    for (const bool setting : {true, false}) {
        CAPTURE(setting);
        {
            StackFixture f;
            f.app->setStackRecordedTakes(setting);
            commit(f, "true");
            CHECK(f.pieces().size() == 3);  // heard where it was recorded: three pieces of one comp
            CHECK(f.item(1).takes.size() == 2);
        }
        {
            StackFixture f;
            f.app->setStackRecordedTakes(setting);
            commit(f, "false");
            CHECK(f.app->head().items.size() == 2);
        }
        {
            StackFixture f;  // an older history: no `stack`
            f.app->setStackRecordedTakes(setting);
            commit(f, "");
            CHECK(f.app->head().items.size() == 2);
        }
    }
}

TEST_CASE("a pass recorded at another speed is heard where it was played, in every piece") {
    // Half a second of file played from 0.5 s on, at a steady speed or at one that changes: the
    // song's frames against the file's.
    struct Case {
        std::vector<RecordedAnchor> anchors;
        std::size_t markers;
    };
    const auto c = GENERATE(Case{{{0, 24000}, {23999, 28799}}, 0},
                            Case{{{0, 24000}, {12000, 38400}, {23999, 47999}}, 3});
    StackFixture f;
    RecordedTake r = f.pass("chased.wav", 0.5, 0.5);
    r.segments.front().loop = RecordedLoop{};
    r.anchors = c.anchors;
    const model::Session before = f.app->head();
    const auto done = requireValue(f.app->commitTakes({r}));
    CHECK(done[0].stacked);
    CHECK_FALSE(StackFixture::warned(done[0], "comp.crossfade_skipped"));
    const auto map = engine::detail::songMap(r.segments, r.anchors, 0, kRate);
    const double heardTo = map.songAt(24000) / kRate;
    const auto check = [&](const model::Session& s) {
        std::vector<model::Id> pieces;
        for (const auto& e : s.items) pieces.push_back(e.id);
        REQUIRE(pieces.size() == 3);  // before the pass, the pass, after it
        for (const model::Id id : pieces) {
            const model::Item& item = *s.items.find(id);
            REQUIRE(item.takes.size() == 2);
            const model::Take& take = *s.takes.find(item.takes[1]);
            CHECK(take.stretchMarkers.size() == c.markers);
            CHECK(model::activeWarp(take) == (c.markers > 0));
            const auto span = model::itemSpan(s, item);
            const bool heard = item.activeTake == item.takes[1];
            CHECK(heard == (span.startSec > 0.4 && span.endSec < heardTo + 0.1));
            if (heard) {  // with half a crossfade
                const double fade = 0.005;
                CHECK(std::abs(span.startSec - (0.5 - fade)) < 0.0001);
                CHECK(std::abs(span.endSec - (heardTo + fade)) < 0.0001);
            }
            for (const double frame : {0., 6000., 12000., 18000., 24000.}) {
                CAPTURE(frame);
                CHECK(std::abs(span.startSec + model::audioItemAt(take, frame / kRate) -
                               map.songAt(frame) / kRate) < 0.0001);
            }
        }
    };
    check(f.app->head());
    // As the history has it, on another branch.
    const auto* version = f.app->versions().version(f.app->head().version);
    REQUIRE(version);
    const auto invocations = version->txn.invocations;
    check(requireValue(
              f.app->history().replay(f.registry, before, invocations, f.app->head().version + 1))
              .session);
}

TEST_CASE("passes of a loop at another speed cover it, though their files are shorter") {
    StackFixture f;
    f.app->setStackRecordedTakes(false);
    // The loop is a second long; at 1.25 a pass of it takes 38400 frames. Two whole ones and half
    // of a third.
    const RecordedLoop loop{0, 48000};
    RecordedTake r = f.pass("chased-loop.wav", 0, 2.0);
    r.loop = loop;
    r.segments = {{0, 0, RecordedLoop{}}, {38400, 0, loop}, {76800, 0, loop}};
    for (std::int64_t at = 0; at < 96000; at += 4800) {
        const std::int64_t into = at % 38400;
        if (into || at == 0) r.anchors.push_back({at, double(into) * 5 / 4});
    }
    const auto done = requireValue(f.app->commitTakes({r}));
    REQUIRE(done.size() == 1);
    CHECK(done[0].seconds == doctest::Approx(1));
    const auto s = f.app->head();
    const model::Item& item = *s.items.find(*model::Id::parse(done[0].item));
    REQUIRE(item.takes.size() == 3);
    CHECK(item.activeTake == item.takes[1]);  // the newest whole one
    for (std::size_t k = 0; k < 3; ++k) {
        const model::Take& take = *s.takes.find(item.takes[k]);
        CHECK(take.playrate == doctest::Approx(0.8));
        CHECK(take.preservePitch);
        CHECK(take.startOffset == doctest::Approx(0.8 * double(k)));
        CHECK(take.stretchMarkers.empty());
    }
}

TEST_CASE("loop passes over an item are takes of it, in order, the newest heard over the loop") {
    StackFixture f;
    // Two passes of the loop [0, 1 s): over the first half of the item.
    RecordedTake r = f.pass("loop.wav", 0.0, 2.0);
    r.loop.start = 0;
    r.loop.end = static_cast<std::int64_t>(kRate);
    r.segments = {{0, 0}, {static_cast<std::int64_t>(kRate), 0}};
    auto done = requireValue(f.app->commitTakes({r}));
    const auto pieces = f.pieces();
    REQUIRE(pieces.size() == 2);  // the loop range, and what is after it
    const model::Item& first = *f.app->head().items.find(pieces[0]);
    const model::Item& second = *f.app->head().items.find(pieces[1]);
    REQUIRE(first.takes.size() == 3);  // the original and two passes
    CHECK(f.take(first.takes[1]).name == "loop pass 1");
    CHECK(f.take(first.takes[2]).name == "loop pass 2");
    CHECK(*first.activeTake == first.takes[2]);    // the newest pass over the loop range
    CHECK(*second.activeTake == second.takes[0]);  // after it: what played
    REQUIRE(done[0].takes.size() == 2);
}

TEST_CASE("a pass over a comp's pieces is a take of every piece, and the comp stays a comp") {
    StackFixture f;
    f.run("take.add", R"({"item":"it_1","from":"tk_1"})");   // a second take: it is comp material
    f.run("item.split", R"({"item":"it_1","at":2})");        // it_1 and it_2: one run of two
    f.run("take.activate", R"({"item":"it_2","index":1})");  // it_2 plays the second take
    // The pass lies inside the first piece (beats 0 to 2, 0 to 1 s) only.
    auto done = f.app->commitTakes({f.pass("run.wav", 0.25, 0.5)});
    REQUIRE(done);
    // The comp keeps its pieces outside the pass: before (take 0), the pass, after (take 0), and
    // the second piece (take 1).
    const auto pieces = f.pieces();
    REQUIRE(pieces.size() == 4);
    std::vector<std::int64_t> heard;
    for (const auto id : pieces) {
        const model::Item& it = *f.app->head().items.find(id);
        REQUIRE(it.takes.size() == 3);  // every piece has the new take: the run stays one comp
        heard.push_back(std::find(it.takes.begin(), it.takes.end(), *it.activeTake) -
                        it.takes.begin());
    }
    CHECK(heard == std::vector<std::int64_t>{0, 2, 0, 1});
    // take.comp.get still reads the four as one comp, and the seam to the second piece is kept.
    const auto got = f.run("take.comp.get", R"({"item":"it_1"})");
    CHECK(got.find("pieces")->asArray().size() == 4);
}

namespace {
// The take index each piece of tr_1 plays, in time order.
std::vector<std::int64_t> heardIndices(const StackFixture& f) {
    const model::Session s = f.app->head();
    std::vector<std::int64_t> out;
    for (const auto id : f.pieces()) {
        const model::Item& it = *s.items.find(id);
        out.push_back(std::find(it.takes.begin(), it.takes.end(), *it.activeTake) -
                      it.takes.begin());
    }
    return out;
}
// The items and takes of a session as canonical JSON (undo keeps id counters, so not the file).
std::string objectsOf(const model::Session& s) {
    std::string out;
    for (const auto& e : s.items) out += json::writeCanonical(model::toJson(*e.value));
    for (const auto& e : s.takes) out += json::writeCanonical(model::toJson(*e.value));
    return out;
}
}  // namespace

TEST_CASE("a punch into bar 5 of an eight-bar item: the old take around it, the new one in it") {
    StackFixture f(16.0);  // 120 bpm, 4/4: eight bars of two seconds
    REQUIRE(f.app->transport().setPunch({true, 8.0, 10.0}));
    const model::Session before = f.app->head();
    const auto old = f.render(before, 16.0);
    // Recorded from 7 s to 11 s (a second of pre-roll and tail); the punch keeps [8, 10) of it.
    auto done = requireValue(f.app->commitTakes({f.pass("bar5.wav", 7.0, 4.0)}));
    CHECK(done[0].stacked);
    REQUIRE(f.pieces().size() == 3);
    CHECK(heardIndices(f) == std::vector<std::int64_t>{0, 1, 0});
    const model::Session session = f.app->head();
    const auto mixed = f.render(session, 16.0);
    // The new take alone: every piece plays it (it is silent outside the punch).
    for (const auto id : f.pieces())
        f.run("take.activate", R"({"item":")" + id.str() + R"(","index":1})");
    const auto recorded = f.render(f.app->head(), 16.0);
    // Away from the two seams (a 10 ms crossfade each), bars 1-4 and 6-8 are the old take, bar 5
    // the new one, sample for sample.
    const auto at = [&](double seconds) { return static_cast<std::size_t>(seconds * kRate); };
    const std::size_t guard = at(0.012);
    CHECK(maxDiff(mixed, 0, old, at(8.0) - guard) == 0.0);
    const auto slice = [](const std::vector<float>& v, std::size_t from) {
        return std::vector<float>(v.begin() + static_cast<std::ptrdiff_t>(from), v.end());
    };
    CHECK(maxDiff(mixed, at(8.0) + guard, slice(recorded, at(8.0) + guard), at(2.0) - 2 * guard) ==
          0.0);  // bar 5
    CHECK(maxDiff(mixed, at(10.0) + guard, slice(old, at(10.0) + guard), at(6.0) - guard) == 0.0);
    // The recording really is in bar 5 (nothing but the old tone played it before).
    double bar5 = 0;
    for (std::size_t n = at(8.1); n < at(9.9); ++n)
        bar5 = std::max(bar5, double(std::fabs(recorded[n])));
    CHECK(bar5 > 0.1);
    // Real time renders as offline, in both executors.
    for (const EngineOptions& options :
         {kInCallback, EngineOptions{.workers = 0}, EngineOptions{.workers = 2}}) {
        INFO("anticipative " << options.anticipative << ", workers " << options.workers);
        auto rtPool = makePool();
        MediaCache media;
        const std::int64_t frames = at(16.0);
        DummyBackend backend({.mode = DummyBackend::Mode::Manual, .captureFrames = frames + 4096});
        Engine engine(rtPool, media, options);
        REQUIRE(engine.start(backend, {.sampleRate = 48000, .blockSize = 128}));
        REQUIRE(engine.load(session, f.dir));
        engine.play();
        const std::int64_t cycles = (frames + 4096) / 128;
        if (options.anticipative)
            runAhead(engine, backend, cycles, 128);
        else
            backend.run(cycles);
        engine.stop();
        CHECK(engine.processErrors() == 0);
        CHECK(maxDiff(backend.capture().channels[0], engine.outputLatency(), mixed,
                      static_cast<std::size_t>(frames)) == 0.0);
    }
}

TEST_CASE("a pass under a master pitch-keeping rate goes through the stretch converter, in step") {
    StackFixture f(4.0);
    // Half speed with the pitch kept: every take, the new one too, is read through the stretcher.
    f.run("transport.playrate.set", R"({"rate":0.5,"preserve_pitch":true})");
    const model::Session before = f.app->head();
    const auto old = f.render(before, 4.0);
    auto done = f.app->commitTakes({f.pass("rate.wav", 1.0, 1.0)});  // timeline 1 s to 2 s
    REQUIRE(done);
    REQUIRE(f.pieces().size() == 3);
    const model::Session session = f.app->head();
    const auto mixed = f.render(session, 4.0);
    const auto at = [&](double seconds) { return static_cast<std::size_t>(seconds * kRate); };
    // Output time is twice the timeline's: the pass is heard from 2 s to 4 s of output. Before it
    // the old take plays as it did; in it the new one does (another tone, so another signal).
    CHECK(maxDiff(mixed, 0, old, at(1.5)) == 0.0);
    double peak = 0, differs = 0;
    for (std::size_t n = at(2.2); n < at(3.8); ++n) {
        peak = std::max(peak, double(std::fabs(mixed[n])));
        differs = std::max(differs, double(std::fabs(mixed[n] - old[n])));
    }
    CHECK(peak > 0.1);
    CHECK(differs > 0.1);
    // Real time renders as offline, in both executors, through the stretcher.
    for (const EngineOptions& options :
         {kInCallback, EngineOptions{.workers = 0}, EngineOptions{.workers = 2}}) {
        INFO("anticipative " << options.anticipative << ", workers " << options.workers);
        auto rtPool = makePool();
        MediaCache media;
        const std::int64_t frames = static_cast<std::int64_t>(at(4.0));
        DummyBackend backend({.mode = DummyBackend::Mode::Manual, .captureFrames = frames + 4096});
        Engine engine(rtPool, media, options);
        REQUIRE(engine.start(backend, {.sampleRate = 48000, .blockSize = 128}));
        REQUIRE(engine.load(session, f.dir));
        engine.play();
        const std::int64_t cycles = (frames + 4096) / 128;
        if (options.anticipative)
            runAhead(engine, backend, cycles, 128);
        else
            backend.run(cycles);
        engine.stop();
        CHECK(engine.processErrors() == 0);
        CHECK(maxDiff(backend.capture().channels[0], engine.outputLatency(), mixed,
                      static_cast<std::size_t>(frames)) == 0.0);
    }
}

TEST_CASE("a partial pass over a comp leaves its other seams as they were") {
    StackFixture f;
    f.run("take.add", R"({"item":"it_1","from":"tk_1"})");
    // A user's comp: 40 ms linear crossfades, two seams (beats 1 and 3: 0.5 s and 1.5 s).
    f.run("take.comp",
          R"({"item":"it_1","crossfade":0.04,"crossfade_shape":"linear","spans":[
              {"from":0,"to":1,"index":0},{"from":1,"to":3,"index":1},{"from":3,"to":4,"index":0}]})");
    // A piece's place and fades, as the pass must leave them where it did not come.
    const auto shape = [&](const model::Session& s, model::Id id) {
        const model::Item& it = *s.items.find(id);
        return std::tuple(it.position, it.length, it.fadeIn.length, it.fadeIn.shape,
                          it.fadeOut.length, it.fadeOut.shape);
    };
    const auto ids0 = f.pieces();
    REQUIRE(ids0.size() == 3);
    const model::Session beforeAll = f.app->head();
    // A pass inside the middle piece only (0.75 s to 1.25 s), far from both seams.
    auto done = f.app->commitTakes({f.pass("mid.wav", 0.75, 0.5)});
    REQUIRE(done);
    const model::Session after = f.app->head();
    REQUIRE(f.pieces().size() == 5);
    // The first and the last piece, whose seams are 0.25 s from the pass, keep their place and
    // their 40 ms linear fades exactly.
    const auto ids = f.pieces();
    CHECK(shape(after, ids.front()) == shape(beforeAll, ids0.front()));
    CHECK(shape(after, ids.back()) == shape(beforeAll, ids0.back()));
    for (const auto id : {ids.front(), ids.back()}) {
        const model::Item& it = *after.items.find(id);
        CHECK(std::max(it.fadeIn.length, it.fadeOut.length) == doctest::Approx(0.04));
        CHECK((it.fadeIn.length > 0 ? it.fadeIn.shape : it.fadeOut.shape) ==
              model::FadeShape::Linear);
    }
    // And the read-back is still the user's crossfade, uniform.
    const auto got = f.run("take.comp.get", R"({"item":")" + ids.front().str() + R"("})");
    CHECK(got.find("crossfade")->asDouble() == doctest::Approx(0.04));
    CHECK(got.find("crossfade_shape")->asString() == "linear");
    CHECK(got.find("uniform")->asBool());
}

TEST_CASE("a pass over a whole comp joins the pieces: flat across the old seams") {
    StackFixture f;
    f.run("take.add", R"({"item":"it_1","from":"tk_1"})");
    f.run("take.comp",
          R"({"item":"it_1","spans":[{"from":0,"to":2,"index":0},{"from":2,"to":4,"index":1}]})");
    REQUIRE(f.pieces().size() == 2);
    auto done = f.app->commitTakes({f.pass("whole.wav", 0.0, 3.0)});  // covers the item
    REQUIRE(done);
    REQUIRE(f.pieces().size() == 1);  // the neighbours that now play one take are one item
    const auto out = f.render(f.app->head(), 2.0);
    const auto at = [&](double seconds) { return static_cast<std::size_t>(seconds * kRate); };
    double around = 0, elsewhere = 0;
    for (std::size_t n = at(0.1); n < at(1.9); ++n) {
        const bool seam = n > at(0.98) && n < at(1.02);  // the old seam, at 1 s
        (seam ? around : elsewhere) =
            std::max(seam ? around : elsewhere, double(std::fabs(out[n])));
    }
    CHECK(elsewhere > 0.1);
    CHECK(around <= elsewhere * 1.001);  // no 3 dB swell where the pieces meet
}

TEST_CASE("a refused commit leaves the session editable and the project as it was") {
    StackFixture f(2.0, true);
    const std::string before = model::serializeProject(f.app->view());
    auto done = requireError(f.app->commitTakes({f.pass("refused.wav", 0.5, 0.5)}));
    CHECK_FALSE(done.code.empty());
    // The error says the recording is kept and how to get it back.
    CHECK(done.message.find("kept") != std::string::npos);
    CHECK(done.message.find("project.recover") != std::string::npos);
    // Nothing of it is in the project, not even as a preview, and the next edit works.
    CHECK(model::serializeProject(f.app->view()) == before);
    CHECK(model::serializeProject(f.app->head()) == before);
    auto next = f.call("track.add", R"({"name":"After"})");
    CHECK(next);
}

TEST_CASE("a recording that is refused takes nothing with it that was written meanwhile") {
    StackFixture f(2.0, true);
    f.run("track.set",
          R"({"track": "tr_1", "armed": true, "record_input": [1], "volume_db": -20})");
    f.run("env.add", R"({"track": "tr_1", "param": "volume",
                         "points": [{"beat": 0, "value": -6}, {"beat": 8, "value": -6}]})");
    f.run("env.set", R"({"env": "en_1", "mode": "write"})");
    struct Device : DummyBackend {
        EngineApp& app;
        explicit Device(EngineApp& a) : DummyBackend({.mode = Mode::Manual}), app(a) {}
        ~Device() { app.stopEngine(); }
    } backend(*f.app);
    REQUIRE(f.app->startEngine(backend, {.sampleRate = kRate, .blockSize = 480, .inputs = 1},
                               {.anticipative = false}));
    f.run("transport.record");
    backend.run(50);
    // The places a tempo moves wait for the recording's end.
    f.run("transport.loop", R"({"start_beat": 4, "end_beat": 6})");
    f.run("tempo.set", R"({"points": [{"beat": 0, "bpm": 240}]})");
    backend.run(40);  // short of the item's end, so that take.comp is asked
    const auto stopped = requireError(f.call("transport.stop"));
    backend.run(1);
    CHECK(stopped.message.find("project.recover") != std::string::npos);
    CHECK_FALSE(f.app->engine()->recording());
    CHECK_FALSE(f.app->engine()->transport().playing);
    const auto& written = f.app->head().envelopes.find(model::Id{model::Kind::Envelope, 1})->points;
    REQUIRE(written.size() == 4);
    CHECK(written[0].value == -20);
    CHECK(written[1].value == -20);
    CHECK(written[1].pos == doctest::Approx(3.6));
    CHECK(written[2].value == -6);
    CHECK(f.app->transport().loop().start == doctest::Approx(1));
    CHECK(f.app->transport().loop().end == doctest::Approx(1.5));
}

TEST_CASE("a recording that the followed machine ends is reported if it is refused") {
    StackFixture f(2.0, true);
    f.run("track.set", R"({"track": "tr_1", "armed": true, "record_input": [1]})");
    struct Device : DummyBackend {
        EngineApp& app;
        explicit Device(EngineApp& a) : DummyBackend({.mode = Mode::Manual}), app(a) {}
        ~Device() { app.stopEngine(); }
    } backend(*f.app);
    REQUIRE(f.app->startEngine(backend, {.sampleRate = kRate, .blockSize = 480, .inputs = 1},
                               {.anticipative = false}));
    f.run("transport.record");
    backend.run(50);
    (void)f.app->takeEvents();
    f.app->transport().pauseWithMaster();
    CHECK_FALSE(f.app->engine()->recording());
    int errors = 0;
    for (const auto& [topic, payload] : f.app->takeEvents()) errors += topic == "record.error";
    CHECK(errors == 1);
}

namespace {
// Three channels with an item each (tr_2 and tr_3 beside the fixture's tr_1), tr_2 frozen.
void threeTracksMiddleFrozen(StackFixture& f) {
    for (const char* name : {"Room", "Bass"}) {
        f.run("track.add", std::string(R"({"name":")") + name + R"("})");
    }
    for (const char* track : {"tr_2", "tr_3"}) {
        auto add = *json::parse(std::string(R"({"position":0,"track":")") + track + R"("})");
        add["audio_file"] = (f.app->mediaDir() / "base.wav").string();
        f.run("item.add", json::writeCompact(add));
    }
    f.run("track.freeze", R"({"track":"tr_2"})");
}
}  // namespace

TEST_CASE("a recording on a frozen track is kept out, and every other track's is placed") {
    StackFixture f;
    threeTracksMiddleFrozen(f);
    const model::Id tr2{model::Kind::Track, 2}, tr3{model::Kind::Track, 3};
    const auto frozenBefore = f.pieces(tr2).size();
    std::vector<RecordedInfo> infos;
    SUBCASE("stacking") {
        auto done = requireValue(f.app->commitTakes({f.pass("one.wav", 0.5, 0.5),
                                                     f.pass("two.wav", 0.5, 0.5, 440.0, tr2),
                                                     f.pass("three.wav", 0.5, 0.5, 440.0, tr3)}));
        infos = done;
        CHECK(f.pieces().size() == 3);  // a punch-in: before, the pass, after
        CHECK(f.pieces(tr3).size() == 3);
        CHECK(f.pieces(tr2).size() == frozenBefore);  // nothing placed on the frozen track
    }
    SUBCASE("recovery lays items, and follows the same rule") {
        auto done = requireValue(f.app->commitTakes(
            {f.pass("one.wav", 0.5, 0.5), f.pass("two.wav", 0.5, 0.5, 440.0, tr2),
             f.pass("three.wav", 0.5, 0.5, 440.0, tr3)},
            "recover", false));
        infos = done;
        CHECK(f.pieces().size() == 2);  // laid as new items
        CHECK(f.pieces(tr3).size() == 2);
        CHECK(f.pieces(tr2).size() == frozenBefore);
    }
    REQUIRE(infos.size() == 3);
    // The frozen track's file is named by a warning and kept, as a recording still to recover: not
    // a source of the project, so that project.recover places it.
    REQUIRE(StackFixture::warned(infos[1], "record.frozen_skipped"));
    const RecordingWarning& w = infos[1].warnings.back();
    CHECK(w.track == "tr_2");
    CHECK(w.message.find("two.wav") != std::string::npos);
    CHECK(w.hint.find("project.recover") != std::string::npos);
    CHECK(fs::exists(w.file));
    CHECK(fs::path(w.file).filename() == "two.wav");
    const model::Session after = f.app->head();
    CHECK_FALSE(std::any_of(after.media.begin(), after.media.end(), [&](const auto& e) {
        return fs::path(e.value->path).filename() == "two.wav";
    }));
    CHECK_FALSE(StackFixture::warned(infos[0], "record.frozen_skipped"));
    CHECK_FALSE(StackFixture::warned(infos[2], "record.frozen_skipped"));
}

TEST_CASE("a MIDI recording that is not placed says so when no file holds it") {
    StackFixture f;
    threeTracksMiddleFrozen(f);
    RecordedTake notes;
    notes.isMidi = true;
    notes.sampleRate = 48000;
    notes.frames = 48000;
    const char* code = "record.frozen_skipped";
    notes.track = {model::Kind::Track, 2};
    SUBCASE("on a frozen track") {}
    SUBCASE("on a track removed since") {
        notes.track = {model::Kind::Track, 99};
        code = "record.track_removed";
    }
    const auto done = requireValue(f.app->commitTakes({notes}));
    REQUIRE(done.size() == 1);
    REQUIRE(StackFixture::warned(done[0], code));
    const RecordingWarning& w = done[0].warnings.back();
    CHECK(w.file.empty());
    CHECK(w.message.find("no file holds it") != std::string::npos);
    CHECK(w.message.find("kept") == std::string::npos);
    CHECK(w.hint.find("project.recover") == std::string::npos);
    CHECK(w.hint.find("record again") != std::string::npos);
}

TEST_CASE("a refusal's note about the recording is true of the refusal") {
    SUBCASE("a pass whose placement is out of bounds: kept, nothing more promised") {
        StackFixture f;
        RecordedTake r = f.pass("far.wav", 0.5, 0.5);
        r.startSample = std::numeric_limits<std::int64_t>::max();
        r.segments = {{0, r.startSample}};
        auto done = requireError(f.app->commitTakes({r}));
        CHECK(done.message.find("recordings are kept") != std::string::npos);
        CHECK(done.message.find("project.recover") == std::string::npos);
    }
    SUBCASE("a refusal of project.recover's own commit does not point at project.recover") {
        StackFixture f;
        f.run("track.add", R"({"name":"Bus","type":"buss"})");
        auto done = requireError(f.app->commitTakes(
            {f.pass("onbus.wav", 0.5, 0.5, 440.0, model::Id{model::Kind::Track, 2})}, "recover",
            false));
        CHECK(done.message.find("project.recover") == std::string::npos);
    }
}

TEST_CASE(
    "a frozen track's recording is recovered exactly after unfreezing, loop passes included") {
    StackFixture f;
    threeTracksMiddleFrozen(f);
    const model::Id tr2{model::Kind::Track, 2};
    const auto before = f.pieces(tr2).size();
    // Two passes of a half-second loop starting at 0.5 s, on the frozen track.
    const RecordedTake loop = f.onDisk("frozen-loop.wav", 0.5, 1.0, tr2, 0.5);
    REQUIRE(loop.segments.size() == 2);
    auto done = requireValue(f.app->commitTakes({loop}));
    REQUIRE(StackFixture::warned(done[0], "record.frozen_skipped"));
    CHECK(f.pieces(tr2).size() == before);
    f.run("track.unfreeze", R"({"track":"tr_2"})");
    json::Value listed = f.run("project.recoverable");
    REQUIRE(listed["recordings"].size() == 1);
    auto recovered = f.call("project.recover", R"({"files":["rec/frozen-loop.wav"]})");
    REQUIRE(recovered);
    // One item on the loop range, a take per pass: where it was played.
    const auto pieces = f.pieces(tr2);
    REQUIRE(pieces.size() == before + 1);
    const model::Session s = f.app->head();
    const model::Item* laid = nullptr;
    for (const auto id : pieces)
        if (s.items.find(id)->takes.size() == 2) laid = s.items.find(id);
    REQUIRE(laid != nullptr);
    // In beats, at 120 bpm: 0.5 s is one beat.
    CHECK(laid->position == doctest::Approx(1.0));
    CHECK(laid->length == doctest::Approx(1.0));
}

TEST_CASE("a commit of a frozen track's recording alone leaves its items as they were") {
    StackFixture f;
    threeTracksMiddleFrozen(f);
    const model::Id tr2{model::Kind::Track, 2};
    const auto items = f.app->head().items.size();
    auto done = requireValue(f.app->commitTakes({f.pass("only.wav", 0.5, 0.5, 440.0, tr2)}));
    REQUIRE(done.size() == 1);
    CHECK(StackFixture::warned(done[0], "record.frozen_skipped"));
    CHECK(f.app->head().items.size() == items);
    CHECK(f.call("track.add", R"({"name":"After"})"));  // the session stays editable
}

TEST_CASE("a frozen track cannot be armed, and an armed track cannot be frozen") {
    StackFixture f;
    SUBCASE("arming a frozen track") {
        f.run("track.freeze", R"({"track":"tr_1"})");
        auto armed = requireError(f.call("track.set", R"({"track":"tr_1","armed":true})"));
        CHECK(armed.code == "track.frozen");
        CHECK_FALSE(armed.hint.empty());
        CHECK_FALSE(f.app->head().tracks.find(model::Id{model::Kind::Track, 1})->record.armed);
    }
    SUBCASE("freezing an armed track") {
        f.run("track.set", R"({"track":"tr_1","armed":true})");
        auto frozen = requireError(f.call("track.freeze", R"({"track":"tr_1"})"));
        CHECK(frozen.code == "freeze.unsupported");
        CHECK_FALSE(f.app->head().tracks.find(model::Id{model::Kind::Track, 1})->freeze);
    }
    SUBCASE("a frozen member is left out when its group is armed") {
        f.run("track.add", R"({"name":"Room"})");
        auto add = *json::parse(R"({"track":"tr_2","position":0})");
        add["audio_file"] = (f.app->mediaDir() / "base.wav").string();
        f.run("item.add", json::writeCompact(add));
        f.run("group.add", R"({"name":"Pair","members":["tr_1","tr_2"],"links":["armed"]})");
        f.run("track.freeze", R"({"track":"tr_2"})");
        auto armed = f.call("track.set", R"({"track":"tr_1","armed":true})");
        REQUIRE(armed);
        const model::Session s = f.app->head();
        CHECK(s.tracks.find(model::Id{model::Kind::Track, 1})->record.armed);
        CHECK_FALSE(s.tracks.find(model::Id{model::Kind::Track, 2})->record.armed);
    }
}

TEST_CASE("a partial pass leaves a hand-set seam as it was, and says nothing about it") {
    StackFixture f;
    f.run("take.add", R"({"item":"it_1","from":"tk_1"})");
    // A comp whose seams differ: a piece's fade-in set by hand after the comp was made.
    f.run("take.comp",
          R"({"item":"it_1","crossfade":0.04,"crossfade_shape":"linear","spans":[
              {"from":0,"to":1,"index":0},{"from":1,"to":3,"index":1},{"from":3,"to":4,"index":0}]})");
    const auto ids = f.pieces();
    REQUIRE(ids.size() == 3);
    f.run("item.set", R"({"item":")" + ids[1].str() + R"(","fade_in":0.02})");
    REQUIRE_FALSE(
        f.run("take.comp.get", R"({"item":")" + ids[0].str() + R"("})").find("uniform")->asBool());
    const auto stored = [&](model::Id id) {
        const model::Item& it = *f.app->head().items.find(id);
        return std::tuple(it.position, it.length, it.fadeIn.length, it.fadeIn.shape,
                          it.fadeOut.length, it.fadeOut.shape);
    };
    const auto first = stored(ids[0]);
    const auto second = stored(ids[1]);
    // A pass inside the middle piece, away from the hand-set seam at 0.5 s.
    auto done = requireValue(f.app->commitTakes({f.pass("mid.wav", 0.75, 0.5)}));
    CHECK_FALSE(StackFixture::warned(done[0], "record.comp_uniform"));  // retired: nothing changed
    REQUIRE(f.pieces().size() == 5);
    // The piece before the hand-set seam is as it was, and so is the start of the one after it
    // (its fade-in, 0.02, and its place); only its end moved, to the new seam.
    CHECK(stored(ids[0]) == first);
    const auto after = stored(ids[1]);
    CHECK(std::get<0>(after) == std::get<0>(second));
    CHECK(std::get<2>(after) == std::get<2>(second));
    CHECK(std::get<3>(after) == std::get<3>(second));
    // It still reads as a comp with a hand-set seam.
    CHECK_FALSE(
        f.run("take.comp.get", R"({"item":")" + ids[0].str() + R"("})").find("uniform")->asBool());
}

TEST_CASE("an audio pass over a MIDI item is not stacked into, and says why") {
    StackFixture f;
    f.run("track.add", R"({"name":"Keys"})");
    f.run("item.add", R"({"track":"tr_2","bar":1,"notation":"voice v; 1: C4:w"})");
    const std::string midiBefore = json::writeCompact(model::toJson(f.item(2)));
    RecordedTake r = f.pass("over-midi.wav", 0.25, 0.5);
    r.track = model::Id{model::Kind::Track, 2};
    auto done = requireValue(f.app->commitTakes({r}));
    CHECK_FALSE(done[0].stacked);
    REQUIRE(StackFixture::warned(done[0], "record.stack_skipped"));
    CHECK(done[0].warnings.front().message.find("MIDI") != std::string::npos);
    CHECK(f.pieces(model::Id{model::Kind::Track, 2}).size() == 2);  // the MIDI item and the pass
    CHECK(json::writeCompact(model::toJson(f.item(2))) == midiBefore);
}

TEST_CASE("an item on another lane is not the target of a pass over it") {
    StackFixture f;
    // Fixed lanes are stored and not played: put the item on one by editing
    // the saved file, as a project made elsewhere would have it, and open that.
    auto doc = *json::parse(model::serializeProject(f.app->head()));
    doc["items"]["it_1"]["lane"] = "ln_1";
    const auto file = f.dir / "lane.supple";
    {
        std::ofstream out(file, std::ios::binary);
        out << json::writeCanonical(doc);
    }
    auto where = json::Value::object({{"path", file.string()}});
    auto opened = f.call("project.open", json::writeCompact(where));
    REQUIRE(opened);
    REQUIRE(f.item(1).lane.has_value());
    const std::string before = json::writeCompact(model::toJson(f.item(1)));
    auto done = requireValue(f.app->commitTakes({f.pass("lane.wav", 0.5, 0.5)}));
    CHECK_FALSE(done[0].stacked);  // the item is not played: the pass is a new item
    CHECK_FALSE(StackFixture::warned(done[0], "record.stack_skipped"));
    CHECK(f.app->head().items.size() == 2);
    CHECK(json::writeCompact(model::toJson(f.item(1))) == before);
}

TEST_CASE("a pass that runs across two items is a take of the first, and the second is untouched") {
    StackFixture f;
    f.run("item.split", R"({"item":"it_1","at":2})");  // it_1: 0 to 1 s, it_2: 1 to 2 s
    const std::string second = json::writeCompact(model::toJson(f.item(2)));
    // 0.5 s to 1.5 s: starts in it_1, runs into it_2.
    auto done = requireValue(f.app->commitTakes({f.pass("across.wav", 0.5, 1.0)}));
    CHECK(done[0].stacked);
    CHECK(done[0].item == "it_1");
    CHECK(StackFixture::warned(done[0], "record.take_beyond_item"));
    CHECK(json::writeCompact(model::toJson(f.item(2))) == second);
    // it_1 is now comped: its first half as it was, its second half the pass.
    const auto pieces = f.pieces();
    REQUIRE(pieces.size() == 3);  // it_1's two pieces and it_2
    CHECK(heardIndices(f) == std::vector<std::int64_t>{0, 1, 0});
}

TEST_CASE("recording some tracks of an edit group says the others are left behind") {
    StackFixture f;
    f.run("track.add", R"({"name":"Room"})");
    const auto file = f.writeTone("room.wav", 2.0, 330.0);
    auto add = *json::parse(R"({"track":"tr_2","position":0})");
    add["audio_file"] = file.string();
    f.run("item.add", json::writeCompact(add));
    // Both already hold two takes (a track whose items have one take is skipped by a group comp).
    f.run("take.add", R"({"item":"it_1","from":"tk_1"})");
    f.run("take.add", R"({"item":"it_2","from":"tk_2"})");
    f.run("group.add", R"({"name":"Drums","members":["tr_1","tr_2"],"links":["edit"]})");
    SUBCASE("one track of the two") {
        auto done = requireValue(f.app->commitTakes({f.pass("close.wav", 0.5, 0.5)}));
        REQUIRE(StackFixture::warned(done[0], "record.stack_group"));
        const auto& w = done[0].warnings.front();
        CHECK(w.message.find("tr_2") != std::string::npos);
        CHECK(w.message.find("Room") != std::string::npos);
        CHECK_FALSE(w.hint.empty());
        // tr_2's item is as it was: two takes, so a group comp of the new index (2) is refused.
        CHECK(f.pieces(model::Id{model::Kind::Track, 2}).size() == 1);
        CHECK(f.item(2).takes.size() == 2);
        auto comp = requireError(
            f.call("take.comp", R"({"item":"it_1","spans":[{"from":1,"to":2,"index":2}]})"));
        CHECK(comp.code == "comp.group_takes");
    }
    SUBCASE("both tracks, together: in step, no warning") {
        RecordedTake close = f.pass("close.wav", 0.5, 0.5);
        RecordedTake room = f.pass("room-pass.wav", 0.5, 0.5, 330.0);
        room.track = model::Id{model::Kind::Track, 2};
        auto done = requireValue(f.app->commitTakes({close, room}));
        REQUIRE(done.size() == 2);
        for (const auto& info : done) {
            CHECK(info.stacked);
            CHECK_FALSE(StackFixture::warned(info, "record.stack_group"));
        }
        CHECK(f.pieces().size() == 3);
        CHECK(f.pieces(model::Id{model::Kind::Track, 2}).size() == 3);
        // The group's take counts are level: a group comp of the new index works.
        f.run("take.comp",
              R"({"item":")" + f.pieces()[0].str() + R"(","spans":[{"from":1,"to":2,"index":2}]})");
    }
}

TEST_CASE("stacking is one undo step that comes back byte for byte, and survives save and reopen") {
    StackFixture f;
    const model::Session before = f.app->head();
    const auto history = f.app->versions().history().size();
    auto done = f.app->commitTakes({f.pass("undo.wav", 0.5, 0.5)});
    REQUIRE(done);
    CHECK(f.app->versions().history().size() == history + 1);  // one step, three pieces and all
    const model::Session after = f.app->head();
    REQUIRE(f.pieces().size() == 3);
    f.run("history.undo");
    CHECK(objectsOf(f.app->head()) == objectsOf(before));
    CHECK(f.pieces().size() == 1);
    f.run("history.redo");
    CHECK(objectsOf(f.app->head()) == objectsOf(after));
    // Save, reopen, compare.
    auto where = json::Value::object({{"path", (f.dir / "stacked.supple").string()}});
    auto saved = f.call("project.save", json::writeCompact(where));
    REQUIRE(saved);
    REQUIRE(f.call("project.open", json::writeCompact(where)));
    CHECK(objectsOf(f.app->head()) == objectsOf(after));
    CHECK(heardIndices(f) == std::vector<std::int64_t>{0, 1, 0});
}

// --- a loop that moves while recording --------------------------------------------------------

namespace {
std::int64_t at(double seconds) { return static_cast<std::int64_t>(seconds * kRate); }

struct PlayedRun {
    double from = 0, seconds = 0;     // of the timeline
    double loopFrom = 0, loopTo = 0;  // the loop whose wrap began it; 0 to 0: none
};
// The runs, one after the other in the file, as the recorder names them.
void playRuns(RecordedTake& r, const std::vector<PlayedRun>& runs, RecordedLoop startLoop = {}) {
    r.segments.clear();
    r.frames = 0;
    for (const PlayedRun& run : runs) {
        r.segments.push_back(
            {r.frames, at(run.from), RecordedLoop{at(run.loopFrom), at(run.loopTo)}});
        r.frames += at(run.seconds);
    }
    r.startSample = r.segments.front().timeline;
    r.loop = startLoop;
}
double secondsOf(const std::vector<PlayedRun>& runs) {
    double sum = 0;
    for (const auto& run : runs) sum += run.seconds;
    return sum;
}

// Three passes of [4, 5) s, the loop moved to [5, 6) during the third, and two passes of that.
const std::vector<PlayedRun> kMovedOn = {
    {4, 1}, {4, 1, 4, 5}, {4, 2, 4, 5}, {5, 1, 5, 6}, {5, 0.5, 5, 6}};

struct LaidItem {
    double from, to;            // seconds
    std::vector<double> takes;  // where each take reads the file at the item's start, in seconds
    std::size_t active;
    bool operator==(const LaidItem&) const = default;
};
std::ostream& operator<<(std::ostream& out, const LaidItem& item) {
    out << "[" << item.from << ", " << item.to << ") {";
    for (const double t : item.takes) out << " " << t;
    return out << " } " << item.active;
}
std::vector<LaidItem> laidItems(const model::Session& s, const std::vector<model::Id>& items) {
    std::vector<LaidItem> out;
    for (const auto id : items) {
        const model::Item& it = *s.items.find(id);
        const auto span = model::itemSpan(s, it);
        LaidItem laid{
            std::round(span.startSec * 1000) / 1000, std::round(span.endSec * 1000) / 1000, {}, 0};
        for (const auto take : it.takes) {
            if (take == *it.activeTake) laid.active = laid.takes.size();
            laid.takes.push_back(std::round(s.takes.find(take)->startOffset * 1000) / 1000);
        }
        out.push_back(std::move(laid));
    }
    return out;
}
}  // namespace

TEST_CASE("a loop moved while recording: each range is an item with its own passes") {
    StackFixture f;
    RecordedTake r = f.pass("moved.wav", 4, secondsOf(kMovedOn));
    playRuns(r, kMovedOn, {at(4), at(5)});
    const model::Session before = f.app->head();
    const auto done = requireValue(f.app->commitTakes({r}));
    auto items = f.pieces();
    REQUIRE(items.size() == 3);
    items.erase(items.begin());  // the fixture's own
    // The pass on which the loop moved belongs to both, and the last whole pass is heard.
    const std::vector<LaidItem> want{{4, 5, {0, 1, 2}, 2}, {5, 6, {3, 4, 5}, 1}};
    CHECK(laidItems(f.app->head(), items) == want);
    CHECK(done.size() == 2);

    // The step comes back, by redo and by replaying it on the version it was made on.
    const model::Session after = f.app->head();
    const auto invocations = f.app->versions().version(after.version)->txn.invocations;
    f.run("history.undo");
    CHECK(objectsOf(f.app->head()) == objectsOf(before));
    f.run("history.redo");
    CHECK(objectsOf(f.app->head()) == objectsOf(after));
    const auto replayed =
        requireValue(f.app->history().replay(f.registry, before, invocations, after.version + 1));
    CHECK(objectsOf(replayed.session) == objectsOf(after));
}

TEST_CASE("a loop left behind while recording: what was played on is an item after the passes") {
    StackFixture f;
    RecordedTake r = f.pass("left.wav", 4, 4.5);
    SUBCASE("switched off during the second pass") {
        playRuns(r, {{4, 1}, {4, 3.5, 4, 5}}, {at(4), at(5)});
        requireValue(f.app->commitTakes({r}));
        auto items = f.pieces();
        items.erase(items.begin());
        CHECK(laidItems(f.app->head(), items) ==
              std::vector<LaidItem>{{4, 5, {0, 1}, 1}, {5, 7.5, {2}, 0}});
    }
    SUBCASE("the next one lies further on") {
        playRuns(r, {{4, 1}, {4, 3, 4, 5}, {6, 0.5, 6, 7}}, {at(4), at(5)});
        requireValue(f.app->commitTakes({r}));
        auto items = f.pieces();
        items.erase(items.begin());
        CHECK(laidItems(f.app->head(), items) ==
              std::vector<LaidItem>{{4, 5, {0, 1}, 1}, {5, 6, {2}, 0}, {6, 7, {3, 4}, 0}});
    }
    SUBCASE("set during a first run without one: what came before it stays") {
        playRuns(r, {{4, 3}, {6, 1, 6, 7}, {6, 0.5, 6, 7}});
        requireValue(f.app->commitTakes({r}));
        auto items = f.pieces();
        items.erase(items.begin());
        CHECK(laidItems(f.app->head(), items) ==
              std::vector<LaidItem>{{4, 6, {0}, 0}, {6, 7, {2, 3, 4}, 1}});
    }
    SUBCASE("a seek away from it: a run of its own") {
        playRuns(r, {{4, 1}, {4, 0.5, 4, 5}, {8, 1}}, {at(4), at(5)});
        requireValue(f.app->commitTakes({r}));
        auto items = f.pieces();
        items.erase(items.begin());
        CHECK(laidItems(f.app->head(), items) ==
              std::vector<LaidItem>{{4, 5, {0, 1}, 0}, {8, 9, {1.5}, 0}});
    }
}

TEST_CASE("two loops over one another make items side by side: nothing sounds twice") {
    StackFixture f;
    RecordedTake r = f.pass("over.wav", 4, 8);
    const auto lay = [&](const std::vector<PlayedRun>& runs, RecordedLoop first) {
        playRuns(r, runs, first);
        requireValue(f.app->commitTakes({r}));
        auto items = f.pieces();
        items.erase(items.begin());
        return laidItems(f.app->head(), items);
    };
    SUBCASE("moved by half its length") {
        // The common part has the passes of both, and plays the newest whole one of the later.
        CHECK(lay({{4, 2}, {4, 3, 4, 6}, {5, 2, 5, 7}}, {at(4), at(6)}) ==
              std::vector<LaidItem>{{4, 5, {0, 2}, 1}, {5, 7, {1, 3, 5}, 2}});
    }
    SUBCASE("made shorter") {
        CHECK(lay({{4, 3}, {4, 1, 4, 7}, {4, 1, 4, 5}}, {at(4), at(7)}) ==
              std::vector<LaidItem>{{4, 5, {0, 3, 4}, 2}, {5, 7, {1}, 0}});
    }
    SUBCASE("made longer, and the first one never again") {
        CHECK(lay({{4, 1}, {4, 2, 4, 5}, {4, 1, 4, 6}}, {at(4), at(5)}) ==
              std::vector<LaidItem>{{4, 6, {0, 1, 3}, 1}});
    }
}

TEST_CASE("an unchanged loop, and a step from before runs named theirs, are laid as they were") {
    StackFixture f;
    // From 3.5 s into the loop [4, 5): the way in stays in the file.
    const std::vector<PlayedRun> runs{{3.5, 1.5}, {4, 1, 4, 5}, {4, 0.5, 4, 5}};
    const std::vector<LaidItem> want{{4, 5, {0.5, 1.5, 2.5}, 1}};
    RecordedTake r = f.pass("plain.wav", 3.5, secondsOf(runs));
    playRuns(r, runs, {at(4), at(5)});
    SUBCASE("unchanged") {}
    SUBCASE("an older step") {
        for (auto& run : r.segments) run.loop.reset();
    }
    requireValue(f.app->commitTakes({r}));
    auto items = f.pieces();
    items.erase(items.begin());
    CHECK(laidItems(f.app->head(), items) == want);
    // An older step whose loop had moved keeps placing what it placed: ids of later steps count
    // on it.
    playRuns(r, kMovedOn, {at(4), at(5)});
    for (auto& run : r.segments) run.loop.reset();
    f.run("history.undo");
    requireValue(f.app->commitTakes({r}));
    CHECK(f.pieces().size() == 2);
}

TEST_CASE("passes of two loops over one item are its takes together, each heard where it was") {
    StackFixture f(8.0);  // it_1 is [0, 8) s
    RecordedTake r = f.pass("both.wav", 2, 4.5);
    SUBCASE("a loop moved on, then switched off") {
        // [2, 3) twice, on through [3, 5) with the loop off.
        playRuns(r, {{2, 1}, {2, 3, 2, 3}}, {at(2), at(3)});
        const auto done = requireValue(f.app->commitTakes({r}));
        CHECK(done.size() == 1);
        CHECK(done[0].takes.size() == 2);
        // The last pass went on: one stretch, without a seam where the loop ended.
        CHECK(heardIndices(f) == std::vector<std::int64_t>{0, 2, 0});
    }
    SUBCASE("a seek while recording") {
        playRuns(r, {{2, 1}, {5, 1}});
        const auto done = requireValue(f.app->commitTakes({r}));
        CHECK(done.size() == 1);
        CHECK(heardIndices(f) == std::vector<std::int64_t>{0, 1, 0, 2, 0});
    }
    for (const auto id : f.pieces()) CHECK(f.app->head().items.find(id)->takes.size() == 3);
}

// --- MIDI -----------------------------------------------------------------------------------

namespace {
struct MidiFixture {
    fs::path dir = uniqueDir("take-stack-midi-");
    EngineRegistry registry;
    std::unique_ptr<EngineApp> app;
    std::unique_ptr<cmd::Dispatcher> bus;
    // tr_1 "Keys" with a one-bar item (it_1: C4 whole note) and the default record mode.
    MidiFixture() {
        AppOptions options;
        options.workdir = dir;
        options.pluginPath = {FIXTURE_CLAP_PATH};
        app = createApp(options, model::Project::linear());
        bus = std::make_unique<cmd::Dispatcher>(registry, *app);
        run("track.add", R"({"name":"Keys"})");
        run("item.add", R"({"track":"tr_1","bar":1,"notation":"voice v; 1: C4:w"})");
    }
    ~MidiFixture() {
        bus.reset();
        app.reset();
        std::error_code ec;
        fs::remove_all(dir, ec);
    }
    json::Value run(const char* command, std::string_view args = "{}") {
        auto parsed = requireValue(json::parse(args));
        return requireValue(bus->execute({command, parsed, origin}));
    }
    // A note E4 (key 64) from `on` to `off` seconds.
    RecordedTake played(double on, double off) const {
        RecordedTake r;
        r.track = model::Id{model::Kind::Track, 1};
        r.isMidi = true;
        r.sampleRate = kRate;
        r.frames = static_cast<std::int64_t>(2.0 * kRate);
        r.segments = {{0, 0}};
        r.midi = {{static_cast<std::int64_t>(on * kRate), 0, {0x90, 64, 100}},
                  {static_cast<std::int64_t>(off * kRate), 0, {0x80, 64, 0}}};
        return r;
    }
    const midi::Sequence& notes(model::Id take) const {
        const auto& s = app->head();
        return s.midi.find(*s.takes.find(take)->source)->sequence;
    }
};
}  // namespace

TEST_CASE("a MIDI pass over an item is a heard take of it with the played notes only") {
    MidiFixture f;
    const model::Item before = *f.app->head().items.find(model::Id{model::Kind::Item, 1});
    auto done = requireValue(f.app->commitTakes({f.played(0.5, 1.0)}));
    REQUIRE(f.app->head().items.size() == 1);
    const model::Item& item = *f.app->head().items.find(model::Id{model::Kind::Item, 1});
    CHECK(item.position == before.position);
    CHECK(item.length == before.length);
    REQUIRE(item.takes.size() == 2);
    CHECK(*item.activeTake == item.takes[1]);
    const midi::Sequence& seq = f.notes(item.takes[1]);
    REQUIRE(seq.notes.size() == 1);  // the played E4 only, not the C4 beneath
    CHECK(seq.notes[0].pitch == 64);
    CHECK(seq.notes[0].start == 960);  // 0.5 s at 120 bpm is beat 1: one quarter at 960 PPQ
    CHECK(done[0].stacked);
    CHECK(done[0].item == "it_1");
}

TEST_CASE(
    "a MIDI pass over part of an item is heard where it was played, the rest keeps its notes") {
    MidiFixture f;
    // A pass heard from 0.5 s to 1.0 s with an E4 from 0.6 s to 0.9 s, inside the one-bar item.
    RecordedTake r;
    r.track = model::Id{model::Kind::Track, 1};
    r.isMidi = true;
    r.sampleRate = kRate;
    r.frames = static_cast<std::int64_t>(0.5 * kRate);
    r.startSample = static_cast<std::int64_t>(0.5 * kRate);
    r.segments = {{0, r.startSample}};
    r.midi = {{static_cast<std::int64_t>(0.6 * kRate), 0, {0x90, 64, 100}},
              {static_cast<std::int64_t>(0.9 * kRate), 0, {0x80, 64, 0}}};
    auto done = requireValue(f.app->commitTakes({r}));
    CHECK(done[0].stacked);
    const model::Session s = f.app->head();
    std::vector<const model::Item*> pieces;
    for (const auto& e : s.items) pieces.push_back(e.value.get());
    std::sort(pieces.begin(), pieces.end(),
              [](const model::Item* a, const model::Item* b) { return a->position < b->position; });
    REQUIRE(pieces.size() == 3);  // before, the pass, after
    std::vector<std::int64_t> heard;
    for (const model::Item* it : pieces) {
        REQUIRE(it->takes.size() == 2);
        heard.push_back(std::find(it->takes.begin(), it->takes.end(), *it->activeTake) -
                        it->takes.begin());
    }
    CHECK(heard == std::vector<std::int64_t>{0, 1, 0});
    // Hard cuts between MIDI pieces: no crossfade, and no warning about one.
    for (const model::Item* it : pieces) {
        CHECK(it->fadeIn.length == 0.0);
        CHECK(it->fadeOut.length == 0.0);
    }
    CHECK_FALSE(StackFixture::warned(done[0], "comp.crossfade_skipped"));
}

TEST_CASE(
    "a MIDI pass over an item whose take follows is the heard take; the following one stays") {
    MidiFixture f;
    f.run("key.set", R"({"at":0,"tonic":"Eb","scale":"major"})");
    f.run("take.set", R"({"take":"tk_1","context":"1: key C major ~:w","follow":"key"})");
    const model::Take followed = *f.app->head().takes.find(model::Id{model::Kind::Take, 1});
    auto done = requireValue(f.app->commitTakes({f.played(0.5, 1.0)}));
    CHECK(f.app->head().items.size() == 1);
    const model::Item& item = *f.app->head().items.find(model::Id{model::Kind::Item, 1});
    REQUIRE(item.takes.size() == 2);
    CHECK(*item.activeTake == item.takes[1]);  // the newest pass is what you hear
    const model::Take& fresh = *f.app->head().takes.find(item.takes[1]);
    CHECK(fresh.follow == model::ClipFollow::None);
    CHECK(fresh.context.empty());
    // The following take is untouched.
    const model::Take& old = *f.app->head().takes.find(item.takes[0]);
    CHECK(old.follow == model::ClipFollow::Key);
    CHECK(old.context == followed.context);
    CHECK(f.notes(item.takes[0]) == f.notes(model::Id{model::Kind::Take, 1}));
    REQUIRE(StackFixture::warned(done[0], "record.follow_kept"));
    CHECK(done[0].warnings.front().message.find("another take") != std::string::npos);
}

TEST_CASE(
    "the route warnings' reason words are one list: the code's, the schema's and the spec's") {
    // Every emitter writes a model::RouteWarningReason, as its word
    // (reasonWord); the recording warning's schema exports the same words;
    // and docs/specs/automation.md lists exactly these in its table of reasons,
    // each word once.
    std::vector<std::string> code;
    for (const auto& [reason, word] : model::kRouteWarningReasons) {
        CHECK(model::reasonWord(reason) == word);
        code.emplace_back(word);
    }
    CHECK(std::set<std::string>(code.begin(), code.end()).size() == code.size());
    std::vector<std::string> exported;
    const json::Value schema = routeWarningReasonSchema().jsonSchema();
    REQUIRE(schema.find("enum"));
    for (const json::Value& w : schema.find("enum")->asArray()) exported.push_back(w.asString());
    CHECK(exported == code);
    // The spec's table: | `word`, `word` | what happened |
    const fs::path spec = fs::path(REPOSITORY_DIR) / "docs/specs/automation.md";
    std::ifstream in(spec);
    REQUIRE(in);
    std::string line, text;
    bool inTable = false;
    while (std::getline(in, line)) {
        if (line.starts_with("| `reason` of a warning |")) {
            inTable = true;
            continue;
        }
        if (inTable && !line.starts_with("|")) break;
        if (inTable) text += line.substr(0, line.find('|', 1)) + "\n";
    }
    REQUIRE_FALSE(text.empty());
    std::vector<std::string> documented;
    static const std::regex word("`([a-z_]+)`");
    for (std::sregex_iterator i(text.begin(), text.end(), word), e; i != e; ++i)
        documented.push_back((*i)[1]);
    const std::set<std::string> inCode(code.begin(), code.end()),
        inSpec(documented.begin(), documented.end());
    CHECK(inSpec.size() == documented.size());  // each once
    for (const std::string& w : code) CHECK_MESSAGE(inSpec.count(w), "not in the spec: " << w);
    for (const std::string& w : documented)
        CHECK_MESSAGE(inCode.count(w), "not in the code: " << w);
}

TEST_CASE("an overdub past the route limit says why in its record.warning event") {
    // The item's take has a gain modulated from the rack's Mod Out; the
    // project holds the most routes it may. The overdub's copy of the take
    // copies the route, which the commit drops (a recording is never
    // refused): the record.warning event carries it as data, its code,
    // path and reason, as the commit's reply does.
    MidiFixture f;
    f.run("track.set", R"({"track":"tr_1","record_mode":"midi_overdub"})");
    f.run("rack.add", R"({"track":"tr_1"})");  // rk_1, mo_1 its Out
    f.run("module.add", R"({"rack":"rk_1","type":"mod_out","x":300,"y":40})");  // mo_2
    auto fx = json::Value::object(
        {{"take", f.app->head().items.find(model::Id{model::Kind::Item, 1})->takes.at(0).str()},
         {"plugin", "com.suppleaudio.test.gain"}});
    auto gain = requireValue(f.bus->execute({"fx.add", fx, origin}));
    json::Value add =
        json::parse(R"({"source":{"module":"mo_2","input":"in_1"},"depth":0.25})").value();
    add["target"] = json::Value::object();
    add["target"]["fx"] = gain.find("fx")->asString();
    add["target"]["param"] = "gain";
    auto routed = requireValue(f.bus->execute({"modulation.add", add, origin}));
    const std::string original = routed.find("modulation")->asString();
    // The rest of the routes go into a gain on the track's chain, which the
    // overdub does not copy.
    auto onTrack = requireValue(f.bus->execute(
        {"fx.add", json::parse(R"({"track":"tr_1","plugin":"com.suppleaudio.test.gain"})").value(),
         origin}));
    {
        const model::Session& head = f.app->head();
        model::EditTxn t(head, head.version + 1);
        const model::Id modOut{model::Kind::Module, 2};
        const model::Id target = *model::Id::parse(onTrack.find("fx")->asString());
        for (std::size_t i = head.modulations.size(); i < model::kMaxModulations; ++i)
            t.create(model::Modulation{{modOut, "in_1"}, {target, "p" + std::to_string(i)}, 0.1});
        auto full = requireValue(t.commit());
        REQUIRE(writeFileAtomic(f.dir / "full.json", model::serializeProject(full)));
    }
    f.run("project.open", R"({"path":"full.json"})");
    REQUIRE(f.app->head().modulations.size() == model::kMaxModulations);
    (void)f.app->takeEvents();
    auto done = requireValue(f.app->commitTakes({f.played(0.5, 1.0)}));
    std::vector<json::Value> warnings;
    for (auto& [topic, payload] : f.app->takeEvents())
        if (topic == "record.warning") warnings.push_back(payload);
    std::string seen;
    for (const json::Value& w : warnings) seen += json::writeCompact(w) + "\n";
    INFO(seen);
    REQUIRE(warnings.size() == 1);
    CHECK(warnings[0].find("code")->asString() == "modulation.not_copied");
    CHECK(warnings[0].find("path")->asString() == "/modulations/" + original);
    REQUIRE(warnings[0].find("reason"));
    CHECK(warnings[0].find("reason")->asString() == "limit");
    CHECK(warnings[0].find("track")->asString() == "tr_1");
    // The commit's own reply says the same.
    REQUIRE_FALSE(done[0].warnings.empty());
    CHECK(done[0].warnings.front().reason == model::RouteWarningReason::Limit);
    CHECK(f.app->head().modulations.size() == model::kMaxModulations);
}

TEST_CASE("midi_overdub under a loop that moves: each pass goes into the item under it") {
    MidiFixture f;  // it_1 is bar 1, [0, 2) s
    f.run("item.add", R"({"track":"tr_1","bar":2,"notation":"voice v; 1: C3:w"})");
    f.run("track.set", R"({"track":"tr_1","record_mode":"midi_overdub"})");
    // Two passes over bar 1, the loop moved on to bar 2 on the second, one more there, and out.
    RecordedTake r = f.played(0, 0);
    playRuns(r, {{0, 2}, {0, 4, 0, 2}, {2, 3, 2, 4}}, {0, at(2)});
    r.midi.clear();
    const auto note = [&](std::uint32_t run, double on, std::uint8_t key) {
        r.midi.push_back({at(on), run, {0x90, key, 100}});
        r.midi.push_back({at(on + 0.25), run, {0x80, key, 0}});
    };
    note(0, 0.5, 60);
    note(1, 1.0, 62);
    note(1, 2.5, 64);
    note(2, 3.0, 65);
    note(2, 4.5, 67);
    const auto done = requireValue(f.app->commitTakes({r}));
    CHECK(done.size() == 3);
    const auto played = [&](unsigned item) {
        const model::Item& it = *f.app->head().items.find(model::Id{model::Kind::Item, item});
        std::vector<int> keys;
        for (const auto& n : f.notes(*it.activeTake).notes) keys.push_back(n.pitch);
        std::sort(keys.begin(), keys.end());
        return std::pair{it.takes.size(), keys};
    };
    CHECK(played(1) == std::pair{std::size_t{2}, std::vector<int>{60, 60, 62}});
    CHECK(played(2) == std::pair{std::size_t{2}, std::vector<int>{48, 64, 65}});
    CHECK(played(3) == std::pair{std::size_t{1}, std::vector<int>{67}});  // no item under it
}

// Keys, and from when to when in seconds, of a pass of `seconds` from the song's start.
struct Key {
    int pitch;
    double on, off;
    bool operator==(const Key&) const = default;
};
RecordedTake played(double seconds, const std::vector<Key>& keys) {
    RecordedTake r;
    r.track = model::Id{model::Kind::Track, 1};
    r.isMidi = true;
    r.sampleRate = kRate;
    playRuns(r, {{0, seconds}});
    for (const Key& key : keys) {
        r.midi.push_back({at(key.on), 0, {0x90, static_cast<std::uint8_t>(key.pitch), 100}});
        r.midi.push_back({at(key.off), 0, {0x80, static_cast<std::uint8_t>(key.pitch), 0}});
    }
    std::stable_sort(r.midi.begin(), r.midi.end(),
                     [](const auto& a, const auto& b) { return a.timeline < b.timeline; });
    return r;
}
// What the items that don't loop sound, at 120 BPM.
std::vector<Key> sounding(const MidiFixture& f) {
    std::vector<Key> out;
    for (const auto& e : f.app->head().items) {
        const model::Item& it = *e.value;
        const auto span = model::itemSpan(f.app->head(), it);
        const model::Take& take = *f.app->head().takes.find(*it.activeTake);
        for (const auto& n : f.notes(*it.activeTake).notes) {
            const auto second = [&](std::int64_t tick) {
                return span.startSec + (double(tick) / 960 - take.startOffset) / take.playrate / 2;
            };
            const double on = std::max(second(n.start), span.startSec);
            const double off = std::min(second(n.start + n.length), span.endSec);
            if (off > on) out.push_back({n.pitch, on, off});
        }
    }
    std::sort(out.begin(), out.end(), [](const Key& a, const Key& b) {
        return std::tie(a.on, a.pitch) < std::tie(b.on, b.pitch);
    });
    return out;
}

TEST_CASE("midi_overdub keeps what is played before, between and past the items") {
    MidiFixture f;
    f.run("item.set", R"({"item":"it_1","position":4})");  // C4 in bar 2, [2, 4) s
    f.run("item.add", R"({"track":"tr_1","bar":4,"notation":"voice v; 1: C3:w"})");
    f.run("track.set", R"({"track":"tr_1","record_mode":"midi_overdub"})");
    const model::Session before = f.app->head();
    // 65 is let go in the next item, 67 past the end of its own, and 71 is held to the stop.
    const auto done = requireValue(f.app->commitTakes({played(10, {{62, 0.5, 1},
                                                                   {64, 2.5, 3},
                                                                   {67, 3.5, 4.25},
                                                                   {65, 5.5, 6.5},
                                                                   {69, 7, 7.5},
                                                                   {71, 9, 11}})}));
    const model::Session after = f.app->head();
    CHECK(sounding(f) == std::vector<Key>{{62, 0.5, 1},
                                          {60, 2, 4},
                                          {64, 2.5, 3},
                                          {67, 3.5, 4},
                                          {65, 5.5, 6.5},
                                          {48, 6, 8},
                                          {69, 7, 7.5},
                                          {71, 9, 10}});
    CHECK(after.items.size() == 5);
    CHECK(done.size() == 5);
    for (const unsigned item : {1u, 2u})
        CHECK(after.items.find(model::Id{model::Kind::Item, item})->takes.size() == 2);

    // One step, that comes back.
    const auto invocations = f.app->versions().version(after.version)->txn.invocations;
    f.run("history.undo");
    CHECK(objectsOf(f.app->head()) == objectsOf(before));
    const auto replayed =
        requireValue(f.app->history().replay(f.registry, before, invocations, after.version + 1));
    CHECK(objectsOf(replayed.session) == objectsOf(after));
}

TEST_CASE("midi_overdub makes no item of what the hands did after the last note") {
    MidiFixture f;  // it_1 is bar 1, [0, 2) s
    f.run("track.set", R"({"track":"tr_1","record_mode":"midi_overdub"})");
    RecordedTake r = played(4, {{62, 0.5, 2.5}});
    r.midi.push_back({at(1), 0, {0xb0, 1, 90}});
    r.midi.push_back({at(3), 0, {0xb0, 1, 0}});
    SUBCASE("but keeps controllers that are all there is") {
        r.midi.erase(r.midi.begin(), r.midi.begin() + 2);
        CHECK(requireValue(f.app->commitTakes({r})).size() == 2);
        CHECK(f.app->head().items.size() == 2);
        return;
    }
    CHECK(requireValue(f.app->commitTakes({r})).size() == 1);
    CHECK(f.app->head().items.size() == 1);
}

TEST_CASE("midi_overdub keeps the controllers that a note beside them was played with") {
    MidiFixture f;
    f.run("item.set", R"({"item":"it_1","position":4})");                            // [2, 4) s
    f.run("item.add", R"({"track":"tr_1","bar":4,"notation":"voice v; 1: C3:w"})");  // [6, 8) s
    f.run("track.set", R"({"track":"tr_1","record_mode":"midi_overdub"})");
    using Moved = std::array<double, 3>;  // seconds, number, value
    const auto moved = [&](unsigned item) {
        const model::Session& s = f.app->head();
        const model::Item* it = s.items.find(model::Id{model::Kind::Item, item});
        std::vector<Moved> out;
        if (!it) return out;
        for (const auto& c : f.notes(*it->activeTake).controls)
            out.push_back({model::itemSpan(s, *it).startSec + double(c.tick) / 960 / 2,
                           double(c.number), double(c.value)});
        return out;
    };
    const auto cc = [&](RecordedTake& r, double on, std::uint8_t number, std::uint8_t value) {
        r.midi.push_back({at(on), 0, {0xb0, number, value}});
        std::stable_sort(r.midi.begin(), r.midi.end(),
                         [](const auto& a, const auto& b) { return a.timeline < b.timeline; });
    };
    SUBCASE("before the first item") {
        RecordedTake r = played(4, {{64, 2.5, 3}});
        cc(r, 1.5, 1, 90);
        CHECK(requireValue(f.app->commitTakes({r})).size() == 2);
        CHECK(moved(1).empty());
        CHECK(moved(3) == std::vector<Moved>{{1.5, 1, 90}});
    }
    SUBCASE("between two items") {
        RecordedTake r = played(8, {{64, 2.5, 3}, {65, 6.5, 7}});
        cc(r, 3.5, 64, 127);
        cc(r, 5, 64, 0);
        cc(r, 5.5, 7, 80);
        CHECK(requireValue(f.app->commitTakes({r})).size() == 3);
        CHECK(moved(1) == std::vector<Moved>{{3.5, 64, 127}});
        CHECK(moved(3) == std::vector<Moved>{{5, 64, 0}, {5.5, 7, 80}});
        CHECK(moved(2).empty());
    }
    SUBCASE("and the pedal that comes up after the last note") {
        RecordedTake r = played(5.5, {{64, 2.5, 3}});
        cc(r, 3.5, 64, 127);
        cc(r, 4.5, 64, 0);
        cc(r, 5, 64, 127);  // nothing is played with it
        cc(r, 5.25, 64, 0);
        CHECK(requireValue(f.app->commitTakes({r})).size() == 2);
        REQUIRE(moved(3).size() == 3);
        CHECK(moved(3).front() == Moved{4.5, 64, 0});
    }
    SUBCASE("but not a pedal that was up as the last item ended") {
        RecordedTake r = played(5.5, {{64, 2.5, 3}});
        cc(r, 5, 64, 127);
        cc(r, 5.25, 64, 0);
        CHECK(requireValue(f.app->commitTakes({r})).size() == 1);
        CHECK(f.app->head().items.size() == 2);
    }
}

TEST_CASE("midi_overdub into an item that begins before its notes") {
    MidiFixture f;                                                    // C4 for a bar
    f.run("item.set", R"({"item":"it_1","position":0,"length":8})");  // [0, 4) s
    f.run("track.set", R"({"track":"tr_1","record_mode":"midi_overdub"})");
    const bool code = GENERATE(false, true);  // notes that code made, and may make again
    CAPTURE(code);
    const double rate = GENERATE(1.0, 2.0);
    CAPTURE(rate);
    {
        // Its left edge dragged a bar and a beat to the left of the notes.
        auto txn = requireValue(f.app->beginTransaction(origin, "drag"));
        f.app->txn().modify<model::Take>(model::Id{model::Kind::Take, 1}, [&](model::Take& take) {
            take.startOffset = -5 * rate;
            take.playrate = rate;
            take.context = {{}};
            if (!code) return;
            take.music.emplace().source = "x";
            take.music->outputHash = "sha256:" + std::string(64, '0');
        });
        REQUIRE(f.app->commitTransaction(txn));
    }
    std::vector<Key> want = sounding(f);
    want.push_back({62, 0.5, 1});
    want.push_back({64, 3.5, 3.75});
    std::sort(want.begin(), want.end(), [](const Key& a, const Key& b) {
        return std::tie(a.on, a.pitch) < std::tie(b.on, b.pitch);
    });
    RecordedTake r = played(4, {{62, 0.5, 1}, {64, 3.5, 3.75}});
    r.midi.insert(r.midi.begin(), {at(0.25), 0, {0xb0, 1, 90}});
    const auto done = requireValue(f.app->commitTakes({r}));
    CHECK(done.size() == (code ? 2 : 1));
    CHECK(f.app->head().items.size() == (code ? 2 : 1));
    CHECK(sounding(f) == want);
    const model::Item& item = *f.app->head().items.find(model::Id{model::Kind::Item, 1});
    REQUIRE(item.takes.size() == 2);
    const model::Take& old = *f.app->head().takes.find(item.takes[0]);
    const model::Take& take = *f.app->head().takes.find(item.takes[1]);
    // Its notes and its key stay where they were in the song.
    const auto& notes = f.notes(item.takes[1]).notes;
    const auto held =
        std::find_if(notes.begin(), notes.end(), [](const auto& n) { return n.pitch == 60; });
    REQUIRE(held != notes.end());
    CHECK(double(held->start) / 960 - take.startOffset == -old.startOffset);
    CHECK(take.contextPhase + take.startOffset == old.contextPhase + old.startOffset);
    if (code) CHECK(take.startOffset == old.startOffset);
}

TEST_CASE("midi_overdub into a looping item adds to its loop, whichever repeat it is played in") {
    MidiFixture f;
    f.run("item.set", R"({"item":"it_1","loop":true,"length":12})");  // three times, [0, 6) s
    f.run("track.set", R"({"track":"tr_1","record_mode":"midi_overdub"})");
    // 67 is held from the second repeat into the third.
    (void)requireValue(f.app->commitTakes(
        {played(8, {{62, 0.5, 1}, {64, 3, 3.25}, {67, 3.5, 4.5}, {65, 5.5, 5.75}, {69, 7, 7.5}})}));
    REQUIRE(f.app->head().items.size() == 2);  // 69 is past its end
    const model::Item& item = *f.app->head().items.find(model::Id{model::Kind::Item, 1});
    const midi::Sequence& seq = f.notes(*item.activeTake);
    CHECK(seq.length == 3840);
    std::vector<std::array<std::int64_t, 3>> notes;
    for (const auto& n : seq.notes) notes.push_back({n.pitch, n.start, n.length});
    std::sort(notes.begin(), notes.end());
    CHECK(notes ==
          std::vector<std::array<std::int64_t, 3>>{
              {60, 0, 3840}, {62, 960, 960}, {64, 1920, 480}, {65, 2880, 480}, {67, 2880, 1920}});
}

TEST_CASE("midi_overdub into a comp gives every piece the take, and it stays a comp") {
    MidiFixture f;
    f.run("item.set", R"({"item":"it_1","length":8})");  // [0, 4) s
    (void)requireValue(f.app->commitTakes({played(4, {{72, 1, 1.5}, {74, 3, 3.5}})}));
    const bool same = GENERATE(false, true);  // the pieces play one take
    CAPTURE(same);
    f.run("item.split", R"({"item":"it_1","at":4})");
    if (!same) f.run("take.comp", R"({"item":"it_1","spans":[{"from":0,"to":4,"index":0}]})");
    f.run("track.set", R"({"track":"tr_1","record_mode":"midi_overdub"})");
    const auto pieces = [&] {
        return f.run("take.comp.get", R"({"item":"it_1"})").find("pieces")->asArray().size();
    };
    REQUIRE(pieces() == 2);
    // 64 is held over the seam: one note while the pieces play one take.
    const bool both = GENERATE(false, true);
    CAPTURE(both);
    std::vector<Key> keys{{62, 0.5, 1}};
    if (both) keys = {{62, 0.5, 1}, {64, 1.5, 2.5}, {65, 3, 3.5}};
    const auto was = sounding(f);
    const auto done = requireValue(f.app->commitTakes({played(both ? 4 : 2, keys)}));
    CHECK(done.size() == (both ? 2 : 1));
    CHECK(pieces() == 2);
    CHECK(f.app->head().items.size() == 2);
    std::vector<Key> want = was;
    for (const Key& key : keys)
        if (key.pitch != 64)
            want.push_back(key);
        else if (same)
            want.insert(want.end(), {{64, 1.5, 2}, {64, 2, 2.5}});  // each piece its part of it
        else
            want.push_back({64, 1.5, 2});
    std::sort(want.begin(), want.end(), [](const Key& a, const Key& b) {
        return std::tie(a.on, a.pitch) < std::tie(b.on, b.pitch);
    });
    CHECK(sounding(f) == want);
    // The old takes are there, and any can be chosen again.
    f.run("take.comp", R"({"item":"it_1","spans":[{"from":0,"to":8,"index":1}]})");
    CHECK(sounding(f) == std::vector<Key>{{72, 1, 1.5}, {74, 3, 3.5}});
}

TEST_CASE("midi_overdub over a loop layers the passes, over an item or beside it") {
    MidiFixture f;  // it_1 is bar 1, [0, 2) s
    f.run("track.set", R"({"track":"tr_1","record_mode":"midi_overdub"})");
    RecordedTake r = played(4, {});
    playRuns(r, {{0, 4}, {0, 4, 0, 4}, {0, 1, 0, 4}}, {0, at(4)});
    const auto note = [&](std::uint32_t run, double on, std::uint8_t key) {
        r.midi.push_back({at(on), run, {0x90, key, 100}});
        r.midi.push_back({at(on + 0.25), run, {0x80, key, 0}});
    };
    note(0, 1, 62);
    note(0, 3, 64);
    note(1, 3.5, 65);
    note(2, 0.5, 67);
    CHECK(requireValue(f.app->commitTakes({r})).size() == 2);
    CHECK(sounding(f) ==
          std::vector<Key>{
              {60, 0, 2}, {67, 0.5, 0.75}, {62, 1, 1.25}, {64, 3, 3.25}, {65, 3.5, 3.75}});
    CHECK(f.app->head().items.find(model::Id{model::Kind::Item, 2})->takes.size() == 1);
}

TEST_CASE("midi_overdub leaves a locked item alone and lays the notes beside it") {
    MidiFixture f;
    f.run("item.set", R"({"item":"it_1","locked":true})");
    f.run("track.set", R"({"track":"tr_1","record_mode":"midi_overdub"})");
    const auto done = requireValue(f.app->commitTakes({played(2, {{62, 0.5, 1}})}));
    CHECK(f.app->head().items.find(model::Id{model::Kind::Item, 1})->takes.size() == 1);
    CHECK(sounding(f) == std::vector<Key>{{60, 0, 2}, {62, 0.5, 1}});
    REQUIRE(done.size() == 1);
    REQUIRE(done[0].warnings.size() == 1);
    CHECK(done[0].warnings[0].code == "record.stack_skipped");
}

TEST_CASE("midi_overdub of an older history merges into the first item alone, as it did") {
    MidiFixture f;
    f.run("track.set", R"({"track":"tr_1","record_mode":"midi_overdub"})");
    auto args = *json::parse(R"({"takes":[{"track":"tr_1","file":"","hash":"","start_sample":0,
        "frames":192000,"loop_start":0,"loop_end":0,"overflow_frames":0,"midi":true,
        "sample_rate":48000,"segments":[{"file_frame":0,"timeline":0}],"events":[
        {"timeline":24000,"run":0,"bytes":[144,62,100],"voice":-1},
        {"timeline":48000,"run":0,"bytes":[128,62,0],"voice":-1},
        {"timeline":120000,"run":0,"bytes":[144,64,100],"voice":-1},
        {"timeline":144000,"run":0,"bytes":[128,64,0],"voice":-1}]}],
        "punch":{"enabled":false,"start":0,"end":0},"stack":true})");
    const bool now = GENERATE(false, true);
    if (now) args["overdub_all"] = true;
    requireValue(f.bus->execute({"record.commit", args, origin}));
    std::vector<Key> want{{60, 0, 2}, {62, 0.5, 1}};
    if (now) want.push_back({64, 2.5, 3});
    CHECK(sounding(f) == want);
}

TEST_CASE("midi_overdub keeps its own rule: a take with the played notes added") {
    MidiFixture f;
    f.run("track.set", R"({"track":"tr_1","record_mode":"midi_overdub"})");
    auto done = f.app->commitTakes({f.played(0.5, 1.0)});
    REQUIRE(done);
    const model::Item& item = *f.app->head().items.find(model::Id{model::Kind::Item, 1});
    REQUIRE(item.takes.size() == 2);
    // Overdub: the old notes (C4) and the played one (E4) together.
    CHECK(f.notes(item.takes[1]).notes.size() == 2);
}

// A commit's own warnings go out as record.warning events once the takes are in
// the project, so a client that did not stop the recording (the GUI, when an agent, a MIDI
// controller or the engine stopped it) still sees where each take went; once each, and none for a
// commit that adds none.
TEST_CASE("a commit's warnings are record.warning events, once each, after the commit") {
    SUBCASE("a pass into a locked item") {
        StackFixture f;
        f.run("item.set", R"({"item":"it_1","locked":true})");
        (void)f.app->takeEvents();
        auto done = requireValue(f.app->commitTakes({f.pass("p.wav", 0.5, 0.5)}));
        REQUIRE(StackFixture::warned(done[0], "record.stack_skipped"));
        std::vector<json::Value> warnings;
        for (auto& [topic, payload] : f.app->takeEvents())
            if (topic == "record.warning") warnings.push_back(payload);
        REQUIRE(warnings.size() == 1);
        CHECK(warnings[0].find("code")->asString() == "record.stack_skipped");
        CHECK(warnings[0].find("message")->asString() == done[0].warnings.front().message);
        CHECK(warnings[0].find("track")->asString() == "tr_1");
        CHECK_FALSE(warnings[0].find("hint")->asString().empty());
    }
    SUBCASE("a pass into an item that takes it says nothing") {
        StackFixture f;
        (void)f.app->takeEvents();
        auto done = requireValue(f.app->commitTakes({f.pass("p.wav", 0.5, 0.5)}));
        CHECK(done[0].stacked);
        for (auto& [topic, payload] : f.app->takeEvents()) CHECK(topic != "record.warning");
    }
}
