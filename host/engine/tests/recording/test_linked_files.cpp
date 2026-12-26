// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Files that Steppe didn't record are linked to a recording by audio.recording.join. And a file
// that is linked to none is one by itself.
#include <supple/audio/audio_file.h>
#include <supple/base/files.h>
#include <supple/engine/media_cache.h>
#include <supple/model/recordings.h>
#include <supple/test/result.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <numbers>
#include <optional>
#include <random>
#include <set>
#include <string>
#include <vector>

#include "app_rig.h"
#include "playback/playback_fixture.h"
#include "render/render_host.h"
#include "supple/model/schemas.h"

namespace {
using namespace app_test;
using json::Value;
using model::Id;
using model::Kind;
using Samples = std::vector<float>;
using Names = std::vector<std::string>;
constexpr double kRate = 48000;

// Tones that come and go, each at its own time.
Samples voice(double level, unsigned seed, double seconds = 3) {
    std::minstd_rand random(seed);
    std::uniform_real_distribution<double> any(0, 1);
    Samples out(static_cast<std::size_t>(seconds * kRate));
    for (int k = 0; k < 40; ++k) {
        const double hz = 80 * std::pow(60., any(random)), phase = 6.28 * any(random);
        const auto from = static_cast<std::size_t>(any(random) * static_cast<double>(out.size()));
        for (std::size_t n = 0; from + n < out.size() && n < 24000; ++n) {
            const double t = static_cast<double>(n) / kRate;
            out[from + n] += static_cast<float>(level * .2 * std::exp(-t * 6) *
                                                std::sin(2 * std::numbers::pi * hz * t + phase));
        }
    }
    return out;
}
Samples sum(Samples a, const Samples& b) {
    for (std::size_t n = 0; n < a.size(); ++n) a[n] += b[n];
    return a;
}
double peak(const Samples& a, double from = 0) {
    double most = 0;
    for (auto n = static_cast<std::size_t>(from * kRate); n < a.size(); ++n)
        most = std::max(most, std::abs(static_cast<double>(a[n])));
    return most;
}
double furthest(const Samples& a, const Samples& b, double from = 0) {
    REQUIRE(a.size() == b.size());
    Samples apart(a.size());
    for (std::size_t n = 0; n < a.size(); ++n) apart[n] = a[n] - b[n];
    return peak(apart, from);
}

struct Files : AppRig {
    std::string file(const std::string& name, Samples samples,
                     std::optional<std::uint64_t> timeReference = {}, double rate = kRate) {
        audio::EncodeExtras extras;
        if (timeReference) {
            extras.metadata.bext.emplace();
            extras.metadata.bext->timeReference = *timeReference;
        }
        const fs::path path = root.path / "in" / name;
        fs::create_directories(path.parent_path());
        REQUIRE(writeFileAtomic(path, requireValue(audio::encodeWav(
                                          {rate, {std::move(samples)}},
                                          {.format = audio::SampleFormat::Float32}, extras))));
        return path.string();
    }
    // A short one that holds `level`.
    std::string level(const std::string& name, float value, std::size_t frames = 480,
                      std::optional<std::uint64_t> timeReference = {}, double rate = kRate) {
        return file(name, Samples(frames, value), timeReference, rate);
    }
    Value import(const Names& files, const char* others = "{}",
                 const char* command = "item.import") {
        auto args = j(others);
        args["files"] = Value::array();
        for (const auto& one : files) args["files"].push_back(one);
        auto job = Value::object({{"timeout_s", 30}});
        job["job"] = run(command, args)["job"];
        auto ended = run("job.wait", job);
        INFO(json::writeCompact(ended));
        REQUIRE(ended["status"].asString() == "done");
        return std::move(ended["result"]);
    }
    Value add(const std::string& file, const char* others) {
        auto args = j(others);
        args["audio_file"] = file;
        return run("item.add", args);
    }
    const model::MediaSource& source(unsigned n) const {
        return *app->head().media.find({Kind::Media, n});
    }
    bool linked(std::set<unsigned> sources) const {
        std::set<Id> ids;
        for (const unsigned n : sources) ids.insert({Kind::Media, n});
        return model::recordedTogether(app->head(), ids);
    }
    // Every source is one by itself.
    bool apart() const {
        return std::ranges::all_of(app->head().media,
                                   [](const auto& e) { return e.value->recording.empty(); });
    }
    void everyTake(const char* others) {
        std::vector<Id> takes;
        for (const auto& e : app->head().takes) takes.push_back(e.id);
        for (const Id id : takes) {
            auto args = j(others);
            args["take"] = id.str();
            run("take.set", args);
        }
    }
    Samples render(std::optional<Id> track = {}, double seconds = 4) const {
        return render(app->head(), track, seconds);
    }
    Samples render(const model::Session& session, std::optional<Id> track = {},
                   double seconds = 4) const {
        auto pool = engine_fixture::makePool();
        OfflineSettings settings{
            .startSeconds = 0, .endSeconds = seconds, .projectDir = app->projectDir()};
        settings.track = track;
        auto out = requireValue(renderOffline(session, pool, settings));
        CHECK(out.warnings.empty());
        return std::move(out.audio.channels[0]);
    }
    // The song as if nothing was known of its files, but that they sounded as they did.
    model::Session older() const {
        model::EditTxn t(app->head(), app->head().version + 1);
        for (const auto& e : app->head().media)
            t.modify<model::MediaSource>(
                e.id, [](model::MediaSource& md) { md.recording = model::kRecordingUnknown; });
        return requireValue(t.commit());
    }
};

std::string text(const Value& value) { return json::writeCompact(value); }
}  // namespace

TEST_CASE_FIXTURE(Files, "microphones that are joined stay in phase at another speed") {
    // The distant one heard the inverse, and each a little that the other didn't.
    const Samples close = sum(voice(1, 1), voice(.03, 2)),
                  distant = sum(voice(-1, 1), voice(.03, 3));
    import({file("close.wav", close)});
    import({file("distant.wav", distant)});
    REQUIRE(apart());
    run("audio.recording.join", R"({"items":["it_1","it_2"]})");
    REQUIRE(linked({1, 2}));
    everyTake(R"({"playrate":0.8})");
    const Id far{Kind::Track, 2};
    const Samples both = render(), second = render(far);
    CHECK(peak(second) > .2);
    CHECK(peak(both) < .06);

    // Parted, they lose each other.
    run("audio.recording.detach", R"({"items":["it_2"]})");
    CHECK(apart());
    CHECK(peak(render()) > .1);
    CHECK(text(run("audio.recording.join", R"({"items":["it_1","it_2"]})")) ==
          R"({"sources":["md_1","md_2"]})");
    CHECK(furthest(render(), both) < 1e-6);
    run("item.remove", R"({"item":"it_1"})");
    CHECK(furthest(render(far), second) < 1e-6);
}

TEST_CASE_FIXTURE(Files, "files are joined and parted by hand") {
    for (const float value : {.1f, .2f, .3f}) import({level(std::to_string(value), value)});
    REQUIRE(apart());
    const auto code = [&](const char* command, const char* args) {
        return refusal(command, args).code;
    };
    CHECK(text(run("audio.recording.join", R"({"items":["it_1","it_2"]})")) ==
          R"({"sources":["md_1","md_2"]})");
    SUBCASE("one is linked to all that the other is") {
        CHECK(text(run("audio.recording.join", R"({"items":["it_3"],"takes":["tk_2"]})")) ==
              R"({"sources":["md_1","md_2","md_3"]})");
        CHECK(text(run("audio.recording.detach", R"({"takes":["tk_1"]})")) ==
              R"({"sources":["md_1"]})");
        CHECK(linked({2, 3}));
        CHECK_FALSE(linked({1, 2}));
        run("history.undo");
        CHECK(linked({1, 2, 3}));
        run("history.undo");
        run("history.undo");
        CHECK(apart());
        run("history.redo");
        CHECK(linked({1, 2}));
    }
    SUBCASE("also as clips") {
        run("scene.add");
        run("clip.add", R"({"track":"tr_1","scene":"sc_1","item":"it_1"})");
        run("clip.add", R"({"track":"tr_3","scene":"sc_1","item":"it_3"})");
        run("audio.recording.join", R"({"items":["cl_1","cl_2"]})");
        CHECK(linked({1, 2, 3}));
        run("audio.recording.detach", R"({"items":["cl_1","cl_2","it_2"]})");
        CHECK(apart());
    }
    SUBCASE("a file of the project is that wherever it is played") {
        run("item.duplicate", R"({"item":"it_3"})");
        CHECK(code("audio.recording.join", R"({"items":["it_3","it_4"]})") == "audio.recording");
        run("audio.recording.join", R"({"items":["it_2","it_4"]})");
        CHECK(linked({1, 2, 3}));
    }
    SUBCASE("what makes no sense is refused") {
        CHECK(code("audio.recording.join", "{}") == "audio.items");
        CHECK(code("audio.recording.join", R"({"items":["it_1"]})") == "audio.recording");
        CHECK(code("audio.recording.detach", R"({"items":["it_3"]})") == "audio.recording");
        CHECK(code("audio.recording.join", R"({"takes":["tk_1","tk_9"]})") == "take.unknown");
        run("item.add", R"({"track":"tr_1","position":8,"notation":"voice v; 1: C4:w"})");
        CHECK(code("audio.recording.join", R"({"items":["it_1","it_4"]})") == "audio.source");
        run("item.set", R"({"item":"it_3","locked":true})");
        CHECK(code("audio.recording.join", R"({"items":["it_1","it_3"]})") == "item.locked");
        run("track.freeze", R"({"track":"tr_1"})");
        CHECK(code("audio.recording.detach", R"({"items":["it_1"]})") == "track.frozen");
        CHECK(linked({1, 2}));
    }
}

TEST_CASE_FIXTURE(Files, "a merge links what the branch linked") {
    const Names files{level("a.wav", .1f), level("b.wav", .2f), level("c.wav", .3f)};
    import({files[0]});
    run("branch.create", R"({"name":"idea","switch":true})");
    std::string name;  // of the recording, which a merge gives it again
    const auto merge = [&] {
        name = source(2).recording;
        run("branch.switch", R"({"name":"main"})");
        run("track.set", R"({"track":"tr_1","name":"Main went on"})");
        CHECK_FALSE(run("branch.merge", R"({"from":"idea"})")["fast_forward"].asBool());
    };
    import({files[1], files[2]});
    run("audio.recording.join", R"({"items":["it_1","it_2"]})");
    SUBCASE("") {
        merge();
        CHECK(linked({1, 2}));
    }
    SUBCASE("and parts what it parted") {
        run("audio.recording.join", R"({"items":["it_1","it_3"]})");
        run("audio.recording.detach", R"({"items":["it_1"]})");
        merge();
        CHECK(linked({2, 3}));
        CHECK(source(1).recording.empty());
    }
    CHECK(source(2).recording == name);
}

TEST_CASE_FIXTURE(Files, "a warped take of an imported file plays on where it is cut") {
    const Names files{file("a.wav", voice(1, 1)), file("b.wav", voice(1, 4))};
    import({files[0]});
    Names whole{"it_1"};
    SUBCASE("alone") {
        run("take.stretch.add", R"({"take":"tk_1","item_pos":1})");
        run("take.stretch.move", R"({"take":"tk_1","index":1,"item_pos":1.3})");
    }
    SUBCASE("in a warp bundle") {
        import({files[1]});
        for (const char* take : {"tk_1", "tk_2"})
            run("take.hits.set", Value::object({{"take", take}, {"positions", j("[0.4,1.1]")}}));
        run("audio.quantize", R"({"items":["it_1","it_2"],"grid":1})");
        REQUIRE(app->head().takes.find({Kind::Take, 1})->warpPeers.size() == 2);
        whole.push_back("it_2");
    }
    REQUIRE(apart());
    const Samples before = render();
    const auto each = [&](const char* command, const char* others) {  // in one batch
        auto steps = Value::array();
        for (const std::string& item : whole) {
            auto args = j(others);
            args["item"] = item;
            steps.push_back(Value::object({{"command", command}, {"args", std::move(args)}}));
        }
        run("batch", Value::object({{"steps", std::move(steps)}}));
    };
    each("item.split", R"({"at":2.9})");
    CHECK(furthest(render(), before) < 1e-5);
    // A project from before that was so starts over at the cut, as it did.
    CHECK(furthest(render(older()), before) > .02);
    // The second part sounds so by itself too.
    each("item.remove", "{}");
    CHECK(furthest(render(), before, 1.5) < 1e-5);
}

TEST_CASE_FIXTURE(Files, "a song from an older project becomes right when its files are joined") {
    // Two microphones of which one heard the inverse, warped alike and cut.
    for (const auto& [name, samples] : {std::pair{"close.wav", sum(voice(1, 1), voice(.03, 2))},
                                        std::pair{"distant.wav", sum(voice(-1, 1), voice(.03, 3))}})
        import({file(name, samples)});
    for (const char* take : {"tk_1", "tk_2"}) {
        run("take.stretch.add", Value::object({{"take", take}, {"item_pos", 1}}));
        run("take.stretch.move", Value::object({{"take", take}, {"index", 1}, {"item_pos", 1.3}}));
    }
    run("item.split", R"({"item":"it_1","at":2.9})");
    run("item.split", R"({"item":"it_2","at":2.9})");
    auto saved = requireValue(json::parse(model::serializeProject(app->head())));
    saved["schema"] = "supple.project/2.31";
    REQUIRE(writeFileAtomic(root.path / "older.json", text(saved)));
    run("project.open", R"({"path":"older.json"})");
    CHECK(source(1).recording == model::kRecordingUnknown);
    CHECK(source(2).recording == model::kRecordingUnknown);
    CHECK(peak(render()) > .1);
    SUBCASE("") {
        run("audio.recording.join", R"({"items":["it_1","it_2","it_3","it_4"]})");
        CHECK(peak(render()) < .06);
        run("history.undo");
        CHECK(peak(render()) > .1);
    }
    SUBCASE("one file is one from then on") {
        const Id near{Kind::Track, 1};
        run("audio.recording.join", R"({"items":["it_1","it_3"]})");
        CHECK(source(1).recording.empty());
        CHECK(source(2).recording == model::kRecordingUnknown);
        const Samples cut = render(near);
        run("item.heal", R"({"items":["it_1","it_3"]})");
        CHECK(furthest(render(near), cut) < 1e-5);
    }
}
