// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What becomes of a branch's steps when a merge runs them again: those of an older build,
// batches, and what was made with a file that was rendered from the branch.
#include <algorithm>
#include <condition_variable>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

#include "edits/warp_host.h"
#include "supple/base/sha256.h"
#include "supple/model/schemas.h"

using namespace warp_test;
using model::Id;
using model::Kind;

namespace {

struct Branched : WarpHost {
    struct Jobs {
        std::mutex mutex;
        std::condition_variable wake;
        bool done = false;
    };
    std::shared_ptr<Jobs> jobs;
    explicit Branched(std::shared_ptr<Jobs> j = std::make_shared<Jobs>())
        : WarpHost([j] {
              std::lock_guard lock(j->mutex);
              j->done = true;
              j->wake.notify_all();
          }),
          jobs(j) {}
    // Runs a command to the end of its job.
    void finish(const char* command, const json::Value& args) {
        jobs->done = false;
        const auto job =
            requireValue(bus->execute({command, args, {cmd::Origin::Type::Test, "warp", {}}}));
        {
            std::unique_lock lock(jobs->mutex);
            jobs->wake.wait(lock, [&] { return jobs->done; });
        }
        bus->flushJobEvents();
        const auto status = requireValue(bus->jobs().status(job.find("job")->asString()));
        REQUIRE_MESSAGE(status.find("status")->asString() == "done", json::writeCompact(status));
    }
    // Saves the song and opens it as an older build's. Main has a step of its own, so that
    // a merge runs those of the branch again.
    void age(const std::function<void(json::Value&)>& edit = {}) {
        run("branch.switch", R"({"name":"main"})");
        run("track.set", R"({"track":"tr_1","name":"Main went on"})");
        run("project.save", R"({"path":"song.json"})");
        std::stringstream text;
        text << std::ifstream(root / "song.json").rdbuf();
        auto song = requireValue(json::parse(text.str()));
        song["schema"] = "supple.project/2.31";
        if (edit) edit(song);
        json::Value main = song;
        for (const char* apart : {"branches", "autosaved_through"}) main.asObject().erase(apart);
        song["branches"]["main_hash"] = "sha256:" + sha256Hex(json::writeCanonical(main));
        std::ofstream(root / "older.json") << json::writeCompact(song);
        const auto opened = json::writeCompact(run("project.open", R"({"path":"older.json"})"));
        CAPTURE(opened);
        REQUIRE(app->versions().branches().size() == 2);
    }
    void merge() {
        if (app->versions().branch() != "main") run("branch.switch", R"({"name":"main"})");
        run("branch.merge", R"({"from":"idea"})");
        CHECK(app->versions().branch() == "main");
    }
    model::Take take(unsigned n, const char* branch = "main") const {
        return *app->versions().head(branch)->takes.find({Kind::Take, n});
    }
    bool loops(const char* branch = "main") const {
        return app->versions().head(branch)->items.find({Kind::Item, 1})->loop;
    }
    void warp() {
        run("take.stretch.add", R"({"take":"tk_1","item_pos":0.2})");
        run("take.stretch.move", R"({"take":"tk_1","index":1,"item_pos":0.25})");
    }
    void loop(bool on) {
        run("item.set", on ? R"({"item":"it_1","loop":true})" : R"({"item":"it_1","loop":false})");
    }
    void branch() { run("branch.create", R"({"name":"idea","switch":true})"); }
};

// Takes the steps of `command` out of the history.
void forget(json::Value& value, std::string_view command) {
    if (value.isArray())
        for (json::Value& one : value.asArray()) forget(one, command);
    if (!value.isObject()) return;
    for (auto& [key, one] : value.asObject())
        if (key == "invocations")
            std::erase_if(one.asArray(), [&](const json::Value& step) {
                return step.find("command")->asString() == command;
            });
        else
            forget(one, command);
}

// For age(): the file is this build's.
void thisBuild(json::Value& song) { song["schema"] = std::string(model::kProjectSchema); }

// Every `expected` of a commit as another build would put it.
void describeOtherwise(json::Value& value) {
    if (value.isArray())
        for (json::Value& one : value.asArray()) describeOtherwise(one);
    if (!value.isObject()) return;
    for (auto& [key, one] : value.asObject())
        if (key == "expected")
            one = "sha256:another";
        else
            describeOtherwise(one);
}

struct Print {
    const char* command;
    const char* args;  // of it_2 on tr_2
};
constexpr Print kPrints[] = {{"item.consolidate", R"({"items":["it_2"]})"},
                             {"item.render-fx", R"({"items":["it_2"]})"},
                             {"item.mix-to-track", R"({"items":["it_2"]})"},
                             {"track.freeze", R"({"track":"tr_2","job":true})"}};

}  // namespace

TEST_CASE("a loop of an older branch is merged as it sounds there") {
    Branched h;
    std::size_t markers = 0;
    SUBCASE("of a take warped before") {
        h.warp();
        h.branch();
        h.loop(true);
        SUBCASE("") {}
        SUBCASE("and named later") { h.run("take.set", R"({"take":"tk_1","name":"Again"})"); }
        SUBCASE("until it doesn't loop any more, and is warped again") {
            h.loop(false);
            markers = 3;
        }
        SUBCASE("and copied") {
            h.run("item.paste", R"({"items":[{"item":"it_1","track":"tr_1","position":8}]})");
        }
    }
    SUBCASE("warped and looped on it") {
        h.branch();
        h.warp();
        h.loop(true);
    }
    SUBCASE("looped, then warped on it") {
        h.branch();
        h.loop(true);
        h.warp();
        SUBCASE("") {}
        SUBCASE("until it doesn't loop any more") {
            h.loop(false);
            markers = 3;
        }
    }
    SUBCASE("warped and looped before, until it doesn't loop on it") {
        h.warp();
        h.loop(true);
        h.branch();
        h.loop(false);
        markers = 3;
    }
    h.age();
    REQUIRE(h.take(1, "idea").stretchMarkers.size() == markers);
    h.merge();
    for (const auto& e : h.app->head().takes) {
        CAPTURE(e.id.str());
        CHECK(e.value->stretchMarkers == h.take(e.id.n, "idea").stretchMarkers);
    }
    CHECK(h.loops() == h.loops("idea"));
    CHECK(model::checkInvariants(h.app->head()));
}

TEST_CASE("a warp that main made is kept by an older branch that loops nothing") {
    Branched h;
    h.branch();
    h.run("take.set", R"({"take":"tk_1","name":"Again"})");
    h.run("branch.switch", R"({"name":"main"})");
    h.warp();
    h.age();
    h.merge();
    CHECK(h.take(1).name == "Again");
    CHECK(h.take(1).stretchMarkers.size() == 3);
}

TEST_CASE("a loop that this build made of a warped take is merged with its warp") {
    Branched h;
    h.warp();
    h.branch();
    h.loop(true);
    h.age(thisBuild);
    h.merge();
    CHECK(h.loops());
    CHECK(h.take(1).stretchMarkers.size() == 3);
}

TEST_CASE("a warped take that a branch cut is merged as it sounds there") {
    Branched h;
    h.warp();
    h.branch();
    h.run("item.split", R"({"item":"it_1","at":1.5})");
    const auto recording = [&](const char* branch) {
        return h.app->versions().head(branch)->media.find({Kind::Media, 1})->recording;
    };
    bool older = true;
    SUBCASE("by an older build, which stretched each part by itself") { h.age(); }
    SUBCASE("by this one") {
        h.age(thisBuild);
        older = false;
    }
    CHECK((recording("idea") == model::kRecordingUnknown) == older);
    CHECK(recording("main").empty());
    h.merge();
    CHECK(recording("main") == recording("idea"));
    // Undone, the file is what it was.
    h.run("history.undo");
    CHECK(recording("main").empty());
}

TEST_CASE("a branch that split a warp bundle is merged") {
    Branched h;
    h.run("take.hits.set", R"({"take":"tk_1","positions":[0.3,0.8]})");
    h.run("track.add");
    h.run("item.paste", R"({"items":[{"item":"it_1","track":"tr_2","position":0}]})");
    h.run("audio.quantize", R"({"items":["it_1","it_2"],"grid":0.25})");
    const auto both = [&] {
        h.run("batch", R"({"steps":[{"command":"item.split","args":{"item":"it_1","at":0.75}},
                                    {"command":"item.split","args":{"item":"it_2","at":0.75}}]})");
    };
    const auto grouped = [&] {
        h.run("group.add", R"({"name":"Both","links":["edit"],"members":["tr_1","tr_2"]})");
        h.branch();
        h.run("item.split", R"({"item":"it_1","at":0.75})");
        h.run("group.set", R"({"group":"gr_1","links":[]})");
    };
    const auto bundled = [&](unsigned a, unsigned b) {
        const std::vector<Id> peers{{Kind::Take, a}, {Kind::Take, b}};
        CHECK(h.take(a).warpPeers == peers);
        CHECK(h.take(b).warpPeers == peers);
    };
    SUBCASE("in one batch") {
        h.branch();
        both();
        h.run("branch.switch", R"({"name":"main"})");
        h.run("track.set", R"({"track":"tr_1","name":"Main went on"})");
        SUBCASE("") {}
        SUBCASE("read from a file") { h.age(thisBuild); }
        h.merge();
        bundled(1, 2);
        bundled(3, 4);
    }
    SUBCASE("in one batch, whose later steps edit what it made") {
        // Main made items of its own: those of the branch are called otherwise there.
        h.branch();
        h.run("batch", R"({"steps":[{"command":"item.split","args":{"item":"it_1","at":0.75}},
                                    {"command":"item.split","args":{"item":"it_2","at":0.75}},
                                    {"command":"item.set","args":{"item":"it_3","position":3}},
                                    {"command":"item.set","args":{"item":"it_4","position":3}}]})");
        h.run("branch.switch", R"({"name":"main"})");
        h.run("track.add");
        h.run("item.paste", R"({"items":[{"item":"it_1","track":"tr_3","position":8}]})");
        h.merge();
        bundled(4, 5);
        CHECK(h.app->head().items.find({Kind::Item, 3})->position == 8);
        for (const unsigned n : {4, 5})
            CHECK(h.app->head().items.find({Kind::Item, n})->position == 3);
    }
    SUBCASE("by an older build, that then moved one half alone") {
        SUBCASE("a batch") {
            h.branch();
            both();
        }
        SUBCASE("an edit group") { grouped(); }
        h.run("audio.warp.detach", R"({"items":["it_3","it_4"]})");
        h.run("item.set", R"({"item":"it_3","position":3})");
        // It had nothing to detach.
        h.age([](json::Value& song) { forget(song, "audio.warp.detach"); });
        REQUIRE(h.take(3, "idea").warpPeers.empty());
        h.merge();
        CHECK(h.app->head().items.find({Kind::Item, 3})->position == 3);
        bundled(1, 2);
        CHECK(h.take(3).warpPeers.empty());
        CHECK(h.take(4).warpPeers.empty());
    }
}

TEST_CASE("a file that a branch rendered is merged with it") {
    enum class Made { OfWhatBothHave, DescribedOtherwise, CalledOtherwise };
    for (const Print& print : kPrints)
        for (const Made made :
             {Made::OfWhatBothHave, Made::DescribedOtherwise, Made::CalledOtherwise}) {
            CAPTURE(print.command);
            CAPTURE(int(made));
            Branched h;
            const auto copy = [&](int position) {
                h.run("track.add");
                h.run("item.paste", R"({"items":[{"item":"it_1","track":"tr_2","position":)" +
                                        std::to_string(position) + "}]}");
            };
            const auto rendered = [&] {
                return std::ranges::count_if(h.app->head().media, [](const auto& e) {
                    return e.id.n > 1;  // the song's own
                });
            };
            if (made == Made::CalledOtherwise) {
                // Main made a track and an item too.
                h.branch();
                h.run("branch.switch", R"({"name":"main"})");
                copy(4);
                h.run("branch.switch", R"({"name":"idea"})");
                copy(8);
            } else {
                copy(8);
                h.branch();
            }
            h.finish(print.command, *json::parse(print.args));
            h.run("branch.switch", R"({"name":"main"})");
            h.run("track.set", R"({"track":"tr_1","volume_db":-3})");
            if (made == Made::DescribedOtherwise) h.age(describeOtherwise);
            CHECK(rendered() == 0);
            const auto merged = h.call("branch.merge", R"({"from":"idea"})");
            CHECK_MESSAGE(merged, (merged ? "" : merged.error().toString()));
            CHECK(rendered() == 1);
            CHECK(model::checkInvariants(h.app->head()));
        }
}

TEST_CASE("a file that a branch rendered is not merged once main changed what it was made of") {
    for (const Print& print : kPrints)
        for (const bool otherwise : {false, true}) {
            CAPTURE(print.command);
            CAPTURE(otherwise);
            Branched h;
            h.run("track.add");
            h.run("item.paste", R"({"items":[{"item":"it_1","track":"tr_2","position":8}]})");
            h.branch();
            h.finish(print.command, *json::parse(print.args));
            h.run("branch.switch", R"({"name":"main"})");
            h.run("tempo.set", R"({"points":[{"beat":0,"bpm":90}]})");
            if (otherwise) h.age(describeOtherwise);
            const auto refused = requireError(h.call("branch.merge", R"({"from":"idea"})"));
            CAPTURE(refused.toString());
            CHECK(refused.code == "branch.conflict");
            CHECK(refused.toString().find("stale") != std::string::npos);
        }
}
