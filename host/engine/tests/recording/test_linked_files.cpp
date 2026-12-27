// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Files that Steppe didn't record are linked to a recording by an import that finds the same sound
// in them, or by audio.recording.join. And a file that is linked to none is one by itself.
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
// What another microphone makes of a sound: later, duller, and with a little that only it hears.
Samples heard(const Samples& sound, double level, std::size_t later, unsigned own) {
    Samples out = voice(.03, own, static_cast<double>(sound.size()) / kRate);
    float dull = 0;
    for (std::size_t n = later; n < out.size(); ++n) {
        dull += .4f * (static_cast<float>(level) * sound[n - later] - dull);
        out[n] += dull;
    }
    return out;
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

TEST_CASE_FIXTURE(Files, "microphones imported in one go stay in phase at another speed") {
    // The distant one heard the inverse, and each a little that the other didn't.
    const Samples close = sum(voice(1, 1), voice(.03, 2)),
                  distant = sum(voice(-1, 1), voice(.03, 3));
    const auto made = import({file("close.wav", close), file("distant.wav", distant)});
    CHECK(text(*made.find("recorded_together")) == R"([["it_1","it_2"]])");
    REQUIRE(linked({1, 2}));
    everyTake(R"({"playrate":0.8})");
    const Id away{Kind::Track, 2};
    const Samples both = render(), second = render(away);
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
    CHECK(furthest(render(away), second) < 1e-6);

    for (int i = 0; i < 6; ++i) run("history.undo");  // to the empty song
    CHECK(app->head().media.size() == 0);
    run("history.redo");
    CHECK(linked({1, 2}));
}

TEST_CASE_FIXTURE(Files, "quantized microphones sound the same when one of them is gone") {
    const Samples band = voice(1, 1);
    import({file("close.wav", band), file("room.wav", heard(band, .3, 700, 3))});
    REQUIRE(linked({1, 2}));
    const Id room{Kind::Track, 2};
    const auto quantize = [&] {
        for (const char* take : {"tk_1", "tk_2"})
            run("take.hits.set", Value::object({{"take", take}, {"positions", j("[0.4,1.1]")}}));
        run("audio.quantize", R"({"items":["it_1","it_2"],"grid":1})");
        return render(room);
    };
    SUBCASE("deleted") {
        const Samples with = quantize();
        run("item.remove", R"({"item":"it_1"})");
        CHECK(furthest(render(room), with) < 1e-6);
    }
    SUBCASE("printed") {
        const Samples with = quantize();
        run("track.freeze", R"({"track":"tr_1"})");
        CHECK(furthest(render(room), with) < 1e-6);
    }
}

TEST_CASE_FIXTURE(Files,
                  "files that were quantized together sound the same when one of them is gone") {
    import({file("drums.wav", voice(1, 1)), file("bass.wav", voice(.6, 5))});
    REQUIRE(apart());
    const Id bass{Kind::Track, 2};
    const Samples unwarped = render(bass);
    for (const char* take : {"tk_1", "tk_2"})
        run("take.hits.set", Value::object({{"take", take}, {"positions", j("[0.4,1.1]")}}));
    run("audio.quantize", R"({"items":["it_1","it_2"],"grid":1})");
    const Samples with = render(bass);
    REQUIRE(furthest(with, unwarped) > .1);
    const auto same = [&] { return furthest(render(bass), with) < 1e-6; };
    SUBCASE("deleted") {
        run("item.remove", R"({"item":"it_1"})");
        CHECK(same());
        run("history.undo");
        CHECK(same());
        CHECK(app->head().takes.find({Kind::Take, 1})->warpPeers.size() == 2);
        run("history.redo");
        CHECK(same());
    }
    SUBCASE("with its track") {
        run("track.remove", R"({"track":"tr_1"})");
        CHECK(same());
    }
    SUBCASE("printed") {
        run("track.freeze", R"({"track":"tr_1"})");
        CHECK(same());
    }
    SUBCASE("after both were cut and slipped") {
        run("batch", R"({"steps":[
            {"command":"item.split","args":{"item":"it_1","at":2.9}},
            {"command":"item.split","args":{"item":"it_2","at":2.9}},
            {"command":"take.set","args":{"take":"tk_1","start_offset":0.01}},
            {"command":"take.set","args":{"take":"tk_2","start_offset":0.01}}]})");
        const Samples cut = render(bass);
        REQUIRE(furthest(cut, with) > .01);
        run("track.remove", R"({"track":"tr_1"})");
        CHECK(furthest(render(bass), cut) < 1e-6);
    }
    SUBCASE("after one of them was slipped") {
        const auto slip = [&](unsigned take) {
            const double at = app->head().takes.find({Kind::Take, take})->startOffset;
            run("take.set", Value::object({{"take", "tk_" + std::to_string(take)},
                                           {"start_offset", at + .02}}));
        };
        slip(1);
        const Samples slipped = render(bass);
        REQUIRE(furthest(slipped, with) > .001);
        slip(2);
        const Samples both = render(bass);
        run("history.undo");
        run("item.remove", R"({"item":"it_1"})");
        CHECK(furthest(render(bass), slipped) < 1e-6);
        slip(2);  // no matter which came first
        CHECK(furthest(render(bass), both) < 1e-6);
    }
    SUBCASE("taken out of the bundle, which leaves it alone") {
        run("audio.warp.detach", R"({"items":["it_1"]})");
        CHECK(same());
        run("audio.warp.detach", R"({"items":["it_2"]})");
        CHECK(furthest(render(bass), with) > .01);
    }
    SUBCASE("until it is quantized alone") {
        run("item.remove", R"({"item":"it_1"})");
        run("audio.quantize", R"({"items":["it_2"],"grid":1})");
        CHECK(furthest(render(bass), with) > .01);
    }
    SUBCASE("saved and opened") {
        run("item.remove", R"({"item":"it_1"})");
        run("project.save", Value::object({{"path", (root.path / "song").string()}}));
        run("project.open", Value::object({{"path", (root.path / "song").string()}}));
        CHECK(same());
    }
    SUBCASE("copied without the other") {
        run("track.add");
        run("item.paste", R"({"items":[{"item":"it_2","track":"tr_3","position":0}]})");
        CHECK(furthest(render(Id{Kind::Track, 3}), with) < 1e-6);
    }
}

TEST_CASE_FIXTURE(Files, "an import links the files that hold the same sound, and says so") {
    const Samples band = voice(1, 1);
    const std::string close = file("close.wav", band);
    const auto together = [](const Value& made) {
        const Value* found = made.find("recorded_together");
        return found ? text(*found) : std::string();
    };
    SUBCASE("microphones near and far") {
        CHECK(together(import({close, file("near.wav", heard(band, .5, 60, 2)),
                               file("room.wav", heard(band, -.1, 700, 3))})) ==
              R"([["it_1","it_2","it_3"]])");
        CHECK(linked({1, 2, 3}));
    }
    SUBCASE("in any format") {
        const fs::path flac = root.path / "in" / "room.flac";
        REQUIRE(audio::writeFlac(flac, {kRate, {heard(band, .3, 700, 3)}}));
        import({close, flac.string()});
        CHECK(linked({1, 2}));
    }
    SUBCASE("not the parts of a song, which are as long as each other") {
        CHECK(together(import({close, file("bass.wav", voice(1, 5)), file("keys.wav", voice(.2, 6)),
                               file("silent.wav", Samples(band.size()))})) == "");
        CHECK(apart());
    }
    SUBCASE("two recordings at once") {
        const Samples other = voice(1, 7);
        CHECK(together(
                  import({close, file("other.wav", other),
                          file("room.wav", heard(band, .3, 700, 3)), file("alone.wav", voice(1, 8)),
                          file("other room.wav", heard(other, .3, 500, 4))})) ==
              R"([["it_1","it_3"],["it_2","it_5"]])");
        CHECK(linked({1, 3}));
        CHECK(linked({2, 5}));
        CHECK_FALSE(linked({1, 2}));
        CHECK(source(4).recording.empty());
    }
    SUBCASE("not a file that is hardly longer than one hit") {
        const Samples hit(band.begin(), band.begin() + 12000);
        import({file("hit.wav", hit), file("hit room.wav", heard(hit, .5, 60, 2))});
        CHECK(apart());
    }
    SUBCASE("the same bytes are one file") {
        CHECK(together(import({close, file("again.wav", band)})) == "");
        CHECK(app->head().media.size() == 1);
        CHECK(apart());
    }
    SUBCASE("another length") {
        Samples room = heard(band, .3, 700, 3);
        room.resize(room.size() - 20000);
        SUBCASE("says that they began apart") {
            import({close, file("room.wav", room)});
            CHECK(apart());
        }
        SUBCASE("says nothing if both files tell when they began") {
            import({file("a.wav", band, 48000), file("b.wav", room, 48000)});
            CHECK(linked({1, 2}));
        }
        SUBCASE("and a time of 0 is none") {
            import({file("a.wav", band, 0), file("b.wav", room, 0)});
            CHECK(apart());
        }
    }
    SUBCASE("not files that began at two times") {
        import({file("a.wav", band, 48000), file("b.wav", heard(band, .5, 60, 2), 96000)});
        CHECK(apart());
    }
    SUBCASE("not at another rate") {
        import({close, file("b.wav", band, {}, 44100)});
        CHECK(apart());
    }
}

TEST_CASE_FIXTURE(Files, "an import links a file to one that the project has") {
    const Samples band = voice(1, 1);
    const std::string close = file("close.wav", band),
                      room = file("room.wav", heard(band, .3, 700, 3));
    import({close});
    const auto later = [&](const char* where = "{}") {
        const Value made = import({room}, where);
        const Value* found = made.find("recorded_together");
        CHECK((found ? text(*found) : "") == (linked({1, 2}) ? R"([["it_1","it_2"]])" : ""));
        return linked({1, 2});
    };
    SUBCASE("on another track") { CHECK(later()); }
    SUBCASE("not on the same one, where they are not heard together") {
        CHECK_FALSE(later(R"({"track":"tr_1","position":8})"));
    }
    SUBCASE("not if that changed how it sounds") {
        everyTake(R"({"playrate":0.8})");
        CHECK_FALSE(later());
    }
    SUBCASE("not if it is locked") {
        run("item.set", R"({"item":"it_1","locked":true})");
        CHECK_FALSE(later());
    }
    SUBCASE("not if it is printed") {
        run("track.freeze", R"({"track":"tr_1"})");
        CHECK_FALSE(later());
    }
    SUBCASE("not if its file is gone") {
        fs::remove(close);
        CHECK_FALSE(later());
    }
    SUBCASE("and not again once they were parted") {
        CHECK(later());
        run("audio.recording.detach", R"({"items":["it_1"]})");
        import({close, room});
        CHECK(apart());
    }
}

TEST_CASE_FIXTURE(Files, "clips are linked across tracks, and not down one") {
    run("track.add");
    run("track.add");
    run("scene.add");
    run("scene.add");
    const Samples band = voice(1, 1);
    const std::string a = file("a.wav", band), b = file("b.wav", heard(band, .5, 60, 2)),
                      c = file("c.wav", heard(band, .3, 700, 3));
    const auto down = import({a, b}, R"({"track":"tr_1","scene":"sc_1"})", "clip.import");
    CHECK_FALSE(down.find("recorded_together"));
    CHECK(apart());
    const auto beside = import({c}, R"({"track":"tr_2","scene":"sc_1"})", "clip.import");
    CHECK(text(*beside.find("recorded_together")) == R"([["cl_1","cl_2","cl_3"]])");
    CHECK(linked({1, 2, 3}));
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
    const Samples band = voice(1, 1);
    const Names files{file("a.wav", voice(1, 2)), file("b.wav", band),
                      file("c.wav", heard(band, .3, 700, 3))};
    import({files[0]});
    run("branch.create", R"({"name":"idea","switch":true})");
    import({files[1], files[2]});
    REQUIRE(linked({2, 3}));
    const std::string name = source(2).recording;  // which a merge gives it again
    const auto merge = [&] {
        run("branch.switch", R"({"name":"main"})");
        run("track.set", R"({"track":"tr_1","name":"Main went on"})");
        run("track.add");  // so that the branch's tracks get other ids
        CHECK_FALSE(run("branch.merge", R"({"from":"idea"})")["fast_forward"].asBool());
    };
    SUBCASE("in an import") {
        merge();
        CHECK(linked({2, 3}));
        CHECK(source(1).recording.empty());
        CHECK(source(2).recording == name);
    }
    SUBCASE("by hand") {
        run("audio.recording.join", R"({"items":["it_1","it_2"]})");
        merge();
        CHECK(linked({1, 2, 3}));
    }
    SUBCASE("and parts what it parted") {
        run("audio.recording.detach", R"({"items":["it_2"]})");
        merge();
        CHECK(apart());
    }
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
    run("audio.recording.detach", R"({"items":["it_1"]})");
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
        const Id close{Kind::Track, 1};
        run("audio.recording.join", R"({"items":["it_1","it_3"]})");
        CHECK(source(1).recording.empty());
        CHECK(source(2).recording == model::kRecordingUnknown);
        const Samples cut = render(close);
        run("item.heal", R"({"items":["it_1","it_3"]})");
        CHECK(furthest(render(close), cut) < 1e-5);
    }
}
