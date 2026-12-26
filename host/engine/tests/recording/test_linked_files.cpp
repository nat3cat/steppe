// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Files that Steppe didn't record: each is a recording by itself.
#include <supple/audio/audio_file.h>
#include <supple/base/files.h>
#include <supple/engine/media_cache.h>
#include <supple/test/result.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <numbers>
#include <optional>
#include <random>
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
    // Every source is one by itself.
    bool apart() const {
        return std::ranges::all_of(app->head().media,
                                   [](const auto& e) { return e.value->recording.empty(); });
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

}  // namespace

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
