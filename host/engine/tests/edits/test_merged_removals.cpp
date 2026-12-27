// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// What a branch removed takes along what was on it, but nothing that main has put there since.
#include <string>
#include <vector>

#include "edits/branched_host.h"
#include "engine_fixture.h"

using engine_fixture::EngineRegistry;
using namespace warp_test;

namespace {

struct Call {
    const char* command;
    const char* args;
};
struct Case {
    std::vector<Call> both, main;
    Call removal;
    const char* lost;  // what main put there
};

const std::vector<Case> kCases = {
    {{},
     {{"item.add", R"({"track":"tr_1","position":8,"length":4})"}},
     {"track.remove", R"({"track":"tr_1"})"},
     "it_2"},
    {{{"item.move", R"({"item":"it_1","track":"tr_2"})"}},
     {{"item.move", R"({"item":"it_1","track":"tr_1"})"}},
     {"track.remove", R"({"track":"tr_1"})"},
     "it_1"},
    {{{"track.add", R"({"type":"buss"})"}},
     {{"route.add", R"({"from":"tr_1","to":"tr_3"})"}},
     {"track.remove", R"({"track":"tr_3"})"},
     "sd_1"},
    {{}, {{"rack.add", R"({"track":"tr_1"})"}}, {"track.remove", R"({"track":"tr_1"})"}, "tr_1"},
    {{},
     {{"env.add", R"({"track":"tr_1","param":"volume","points":[{"beat":0,"value":-6}]})"}},
     {"track.remove", R"({"track":"tr_1"})"},
     "en_1"},
    {{{"scene.add", "{}"}},
     {{"clip.add", R"({"track":"tr_1","scene":"sc_1"})"}},
     {"track.remove", R"({"track":"tr_1"})"},
     "cl_1"},
    {{{"scene.add", "{}"}},
     {{"clip.add", R"({"track":"tr_1","scene":"sc_1"})"}},
     {"scene.remove", R"({"scene":"sc_1"})"},
     "cl_1"},
    {{{"fx.add", R"({"track":"tr_1","plugin":"com.suppleaudio.test.gain"})"}},
     {{"env.add", R"({"fx":"fx_1","param":"gain","points":[{"beat":0,"value":-6}]})"}},
     {"fx.remove", R"({"fx":"fx_1"})"},
     "en_1"},
    {{},
     {{"fx.add", R"({"take":"tk_1","plugin":"com.suppleaudio.test.gain"})"}},
     {"item.remove", R"({"item":"it_1"})"},
     "tk_1"},
    {{{"rack.add", R"({"track":"tr_1"})"}, {"module.add", R"({"rack":"rk_1","type":"in"})"}},
     {{"cable.add", R"({"from":"mo_2.l","to":"mo_1.l"})"}},
     {"module.remove", R"({"module":"mo_2"})"},
     "cb_1"},
    {{{"rack.add", R"({"track":"tr_1"})"}},
     {{"module.add", R"({"rack":"rk_1","type":"in"})"}},
     {"rack.remove", R"({"rack":"rk_1"})"},
     "mo_2"},
};

struct Song : Branched {
    void on(const char* branch) {
        run("branch.switch", std::string(R"({"name":")") + branch + "\"}");
    }
};

}  // namespace

TEST_CASE("a removal on a branch does not take away what main has put on it since") {
    for (std::size_t k = 0; k < kCases.size(); ++k)
        for (const bool turned : {false, true}) {
            const Case& c = kCases[k];
            CAPTURE(k);
            CAPTURE(turned);
            Song h;
            h.run("track.add");
            for (const auto& [command, args] : c.both) h.run(command, args);
            h.run("branch.create", R"({"name":"idea"})");
            h.run(c.removal.command, c.removal.args);
            h.on("main");
            for (const auto& [command, args] : c.main) h.run(command, args);
            const auto before = h.app->versions().headVersion("main");
            // The other way it is refused as well: there it has nothing to be on.
            const auto refused = h.bus->execute(
                {"branch.merge",
                 json::parse(turned ? R"({"from":"main","into":"idea"})" : R"({"from":"idea"})")
                     .value(),
                 {cmd::Origin::Type::Test, "warp", {}}});
            REQUIRE_FALSE(refused);
            CAPTURE(refused.error().toString());
            CHECK(refused.error().code == "branch.conflict");
            if (turned) continue;
            REQUIRE(refused.error().details.size() == 1);
            const auto& why = refused.error().details[0];
            CHECK(why.code == "merge.concurrent_edit");
            CHECK(why.message.starts_with(std::string(c.lost) + " "));
            CHECK(h.app->versions().headVersion("main") == before);
        }
}
