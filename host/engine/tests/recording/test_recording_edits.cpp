// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Edits of a recording whose file is still being hashed.
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include <atomic>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

#include "../../../../tests/file_platform.h"
#include "app/command_fixtures.h"
#include "engine_fixture.h"
#include "job_gate.h"
#include "render/made_from.h"
#include "supple/base/sha256.h"
#include "supple/engine/app.h"

using namespace supple;
using namespace supple::engine;
using namespace engine_fixture;

namespace {

// it_1 on tr_1 plays tk_1, a recording of a second whose hash is not known until hash().
struct Recorded {
    std::filesystem::path dir = supple::test::uniqueTempDir("recording-edits-");
    JobGate hashing, editing;
    std::atomic<bool> held{false};  // the next worker waits for `editing`
    std::atomic<int> finished{0};
    int waitedFor = 0;
    EngineRegistry registry;
    std::unique_ptr<EngineApp> app;
    std::unique_ptr<cmd::Dispatcher> bus;

    Recorded() {
        AppOptions options;
        options.workdir = dir;
        options.pluginPath = {FIXTURE_CLAP_PATH};
        options.hashChunkBytes = 4096;
        options.hashChunkHook = hashing.hook();
        options.jobStartedHook = [this, wait = editing.hook()] {
            if (held.exchange(false)) wait();
        };
        options.jobFinishedHook = [this] {
            ++finished;
            finished.notify_all();
        };
        app = createApp(options, model::Project::linear());
        bus = std::make_unique<cmd::Dispatcher>(registry, *app);
        app_test::setupFixture(*app, *bus, "recording_interrupted");
        waitedFor = finished;
        hashing.close();
        run("project.recover", "{}");
        hashing.awaitHeld();
        REQUIRE(media().hash.empty());
    }
    ~Recorded() {
        hashing.open();
        editing.open();
        bus.reset();
        app.reset();
        std::filesystem::remove_all(dir);
    }
    json::Value run(const char* command, std::string_view args) {
        return requireValue(
            bus->execute({command, *json::parse(args), {cmd::Origin::Type::Test, "", {}}}));
    }
    // Waits for one more worker, and takes in what it made.
    void settle() {
        ++waitedFor;
        for (int now = finished; now < waitedFor; now = finished) finished.wait(now);
        bus->flushJobEvents();
    }
    void hash() {
        hashing.open();
        settle();  // it is known, and goes into the recording's sidecar first
        settle();
        REQUIRE_FALSE(media().hash.empty());
    }
    const model::MediaSource& media() const { return *app->head().media.begin()->value; }
};

}  // namespace

TEST_CASE("an edit of a recording holds when the recording's hash arrives while it renders") {
    struct Case {
        const char *command, *args;
    };
    for (const Case& c : {Case{"item.consolidate", R"({"items":["it_1"]})"},
                          {"item.render-fx", R"({"items":["it_1"]})"},
                          {"item.mix-to-track", R"({"items":["it_1"]})"},
                          {"track.freeze", R"({"track":"tr_1","job":true})"},
                          {"take.hits.detect", R"({"takes":["tk_1"]})"}}) {
        INFO(c.command);
        Recorded r;
        r.editing.close();
        r.held = true;
        const auto job = r.run(c.command, c.args)["job"].asString();
        r.editing.awaitHeld();
        r.hash();
        r.editing.open();
        r.settle();
        const auto status = requireValue(r.bus->jobs().status(job));
        INFO(json::writeCompact(status));
        CHECK(status.find("status")->asString() == "done");
    }
}

TEST_CASE("hits set by hand hold when the recording's hash arrives") {
    Recorded r;
    r.run("take.hits.set", R"({"take":"tk_1","positions":[0.26]})");
    r.hash();
    const auto listed = r.run("take.list", R"({"item":"it_1"})");
    INFO(json::writeCompact(listed));
    CHECK_FALSE(listed.find("takes")->asArray()[0].find("hits_stale")->asBool());
    r.run("audio.quantize", R"({"items":["it_1"],"grid":0.5})");
    const auto& markers = r.app->head().takes.find({model::Kind::Take, 1})->stretchMarkers;
    REQUIRE(markers.size() == 3);
    CHECK(markers[1].sourcePos == .26);
    CHECK(markers[1].itemPos == doctest::Approx(.25));
}

TEST_CASE("what a job read has changed when its media has another hash, and not when it has one") {
    model::MediaSource media;
    media.path = "take.wav";
    const auto with = [&](std::string hash) {
        model::Session s;
        model::IdMap<model::MediaSource>::Builder sources(s.media);
        media.hash = std::move(hash);
        sources.put({model::Kind::Media, 1}, 1, std::make_shared<model::MediaSource>(media));
        s.media = sources.build();
        return s;
    };
    const MadeFrom::Fingerprint print = [](const model::Session& s) {
        const auto& source = *s.media.begin()->value;
        return source.path + " " + source.hash;
    };
    CHECK(MadeFrom(with(""), print).in(with("a")) == "take.wav a");
    CHECK(MadeFrom(with("a"), print).in(with("a")) == "take.wav a");
    CHECK_FALSE(MadeFrom(with("a"), print).in(with("b")));
    const auto unknown = with("");
    media.path = "other.wav";
    CHECK_FALSE(MadeFrom(unknown, print).in(with("a")));
}
