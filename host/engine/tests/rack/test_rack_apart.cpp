// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Signals of one source that meet in a rack at different times: where rack.get, the warnings and
// module.align say so, and what they leave alone.
#include "rack_app.h"

using namespace app_test;

namespace {

constexpr const char* kLate =
    R"({"schema":"supple.test-gain-patch/1.0","params":{"latency":"short"}})";

// rk_1 on tr_1 with its Out mo_1, an In mo_2, and mo_3 and mo_4 (fx_1 and fx_2), whose gains are
// 64 samples late.
struct LateRack : RackApp {
    LateRack() {
        run("track.add", R"({"name": "Keys"})");
        run("rack.add", R"({"track": "tr_1"})");
        run("module.add", R"({"rack": "rk_1", "type": "in"})");
        for (const char* fx : {"fx_1", "fx_2"}) {
            run("module.add", R"({"rack": "rk_1", "plugin": "com.suppleaudio.test.gain"})");
            run("fx.patch.set", std::string(R"({"fx": ")") + fx + R"(", "patch": )" + kLate + "}");
        }
    }
    // The warnings of what a cable from `from` to `to` brings.
    std::vector<std::string> connect(const std::string& from, const std::string& to) {
        const auto made =
            requireValue(call("cable.add", json::Value::object({{"from", from}, {"to", to}})));
        std::vector<std::string> out;
        if (const auto* list = made.find("warnings"))
            for (const auto& w : list->asArray())
                if (w.find("code")->asString() == "rack.apart")
                    out.push_back(w.find("message")->asString());
        return out;
    }
    std::string apart(const char* args = R"({"rack": "rk_1", "detail": "full"})") {
        return json::writeCompact(run("rack.get", args)["apart"]);
    }
    std::vector<std::string> cables() {
        std::vector<std::string> out;
        for (const auto& c : app->head().cables)
            out.push_back(c.id.str() + " " + c.value->from.str() + " " + c.value->to.str());
        return out;
    }
};

}  // namespace

TEST_CASE("racks: a dry signal that meets its late one is named, once") {
    LateRack r;
    CHECK(r.connect("mo_2.l", "mo_3.in_l").empty());   // cb_1
    CHECK(r.connect("mo_3.out_l", "mo_1.l").empty());  // cb_2
    CHECK(r.apart() == "[]");
    const auto told = r.connect("mo_2.l", "mo_1.l");  // cb_3
    REQUIRE(told.size() == 1);
    CHECK(told[0].find("mo_1") != std::string::npos);
    CHECK(told[0].find("64 samples (1.33 ms) apart: cb_2 comes late") != std::string::npos);
    CHECK(told[0].find(R"(module.align {"module": "mo_1"})") != std::string::npos);
    CHECK(r.apart() == R"([{"module":"mo_1","samples":64,"arrivals":{"cb_2":64,"cb_3":0}}])");
    // A cable elsewhere says nothing of it again.
    CHECK(r.connect("mo_2.r", "mo_4.in_r").empty());
    // Not known before the plug-in runs: brief starts none.
    CHECK(r.apart(R"({"rack": "rk_1"})") == "null");
    DummyBackend backend({.mode = DummyBackend::Mode::Manual});
    REQUIRE(r.app->startEngine(backend, {.sampleRate = 48000, .blockSize = 128},
                               {.anticipative = false, .workers = 0}));
    CHECK(r.apart(R"({"rack": "rk_1"})") ==
          R"([{"module":"mo_1","samples":64,"arrivals":{"cb_2":64,"cb_3":0}}])");
    r.app->stopEngine();
}

TEST_CASE("racks: only what sets out together meets apart") {
    LateRack r;
    r.connect("mo_2.l", "mo_3.in_l");
    r.connect("mo_3.out_l", "mo_1.l");
    SUBCASE("an oscillator goes its own way") {
        r.run("module.add", R"({"rack": "rk_1", "type": "vco"})");  // mo_5
        CHECK(r.connect("mo_5.saw", "mo_1.l").empty());
        CHECK(r.apart() == "[]");
    }
    SUBCASE("a path as late as the other is in time") {
        r.connect("mo_2.l", "mo_4.in_l");
        CHECK(r.connect("mo_4.out_l", "mo_1.r").empty());
        CHECK(r.apart() == "[]");
    }
    SUBCASE("notes and input go with the song, also into a knob") {
        r.run("module.add", R"({"rack": "rk_1", "type": "notes"})");  // mo_5
        r.run("module.add", R"({"rack": "rk_1", "type": "vca"})");    // mo_6
        CHECK(r.connect("mo_3.out_l", "mo_6.in").empty());
        CHECK(r.connect("mo_5.gate", "mo_6.level").size() == 1);
    }
    SUBCASE("each input of an Align module and of a Mod Out is a path of its own") {
        r.run("module.add", R"({"rack": "rk_1", "type": "align"})");    // mo_5
        r.run("module.add", R"({"rack": "rk_1", "type": "mod_out"})");  // mo_6
        for (const char* to : {"mo_5.in_1", "mo_6.in_1"})
            CHECK(r.connect("mo_3.out_l", to).empty());
        for (const char* to : {"mo_5.in_2", "mo_6.in_2"}) CHECK(r.connect("mo_2.l", to).empty());
        CHECK(r.connect("mo_2.l", "mo_6.in_1").size() == 1);
    }
    SUBCASE("a loop back is of the frame before anyway") {
        r.run("module.add", R"({"rack": "rk_1", "type": "vca"})");  // mo_5
        r.connect("mo_3.out_l", "mo_5.in");
        CHECK(r.connect("mo_5.out", "mo_5.level").empty());
        CHECK(r.apart() == "[]");
    }
}

TEST_CASE("racks: a patch is judged as a whole") {
    LateRack r;
    const auto told = [&](const char* cables) {
        const auto made = requireValue(
            r.call("rack.patch",
                   j(std::string(
                         R"({"rack": "rk_1", "modules": {"both": {"type": "align"}}, "cables": )") +
                     cables + "}")));
        const auto* list = made.find("warnings");
        return list ? list->size() : 0;
    };
    // The late signal joins the others only with the last cable.
    CHECK(told(R"([["mo_2.l", "mo_3.in_l"], ["mo_2.l", "both.in_1"], ["both.out_1", "mo_1.l"],
        ["mo_3.out_l", "mo_1.l"], ["mo_3.out_l", "both.in_2"]])") == 0);
    CHECK(told(R"([["mo_2.l", "mo_1.r"], ["mo_3.out_l", "mo_1.r"]])") == 1);
}

TEST_CASE("racks: module.align brings what meets apart in step") {
    LateRack r;
    r.connect("mo_2.l", "mo_3.in_l");
    r.connect("mo_3.out_l", "mo_1.l");
    r.connect("mo_2.l", "mo_1.l");
    const auto before = r.cables();
    CHECK(json::writeCompact(r.run("module.align", R"({"module": "mo_1"})")) ==
          R"({"modules":["mo_5"],"cables":["cb_4","cb_5"]})");
    CHECK(r.cables() == std::vector<std::string>{"cb_1 mo_2.l mo_3.in_l", "cb_2 mo_5.out_1 mo_1.l",
                                                 "cb_3 mo_5.out_2 mo_1.l",
                                                 "cb_4 mo_3.out_l mo_5.in_1",
                                                 "cb_5 mo_2.l mo_5.in_2"});
    CHECK(r.apart() == "[]");
    CHECK(r.run("rack.get", R"({"rack": "rk_1", "detail": "full"})")["latency_samples"].asInt() ==
          64);
    CHECK(requireError(r.call("module.align", j(R"({"module": "mo_1"})"))).code ==
          "module.aligned");
    r.run("history.undo");
    CHECK(r.cables() == before);
}

TEST_CASE("racks: module.align in a loop keeps the loop's one cable back") {
    // The gain mo_3 is late in a loop through the mixer mo_5, which the dry signal reaches too.
    LateRack r;
    r.run("module.add", R"({"rack": "rk_1", "type": "vca"})");
    r.connect("mo_2.l", "mo_3.in_l");
    r.connect("mo_3.out_l", "mo_5.in");
    r.connect("mo_5.out", "mo_1.l");
    r.connect("mo_5.out", "mo_3.in_r");
    CHECK(r.connect("mo_2.l", "mo_5.in").size() == 1);
    const auto loop = [&] {
        auto rack = r.run("rack.get", R"({"rack": "rk_1", "detail": "graph"})");
        const auto full = r.run("rack.get", R"({"rack": "rk_1", "detail": "full"})");
        return std::pair{json::writeCompact(rack["feedback"]),
                         full.find("latency_samples")->asInt()};
    };
    CHECK(loop() == std::pair{std::string(R"(["cb_4"])"), std::int64_t{64}});
    r.run("module.align", R"({"module": "mo_5"})");
    CHECK(loop() == std::pair{std::string(R"(["cb_4"])"), std::int64_t{64}});
    CHECK(r.apart() == "[]");
    // As it is compiled for playing, too.
    DummyBackend backend({.mode = DummyBackend::Mode::Manual});
    REQUIRE(r.app->startEngine(backend, {.sampleRate = 48000, .blockSize = 128},
                               {.anticipative = false, .workers = 0}));
    CHECK(loop() == std::pair{std::string(R"(["cb_4"])"), std::int64_t{64}});
    r.app->stopEngine();
}

TEST_CASE("racks: a cable that carries nothing closes no loop") {
    // Both the dry signal, through the module mo_6, and the late one come to the mixer mo_5. A way
    // back leads from there through what isn't there: a module (mo_7), or a knob of a plug-in.
    for (const bool plugin : {false, true}) {
        CAPTURE(plugin);
        LateRack r;
        for (int i = 0; i < 3; ++i) r.run("module.add", R"({"rack": "rk_1", "type": "vca"})");
        r.connect("mo_2.l", "mo_3.in_l");
        r.connect("mo_3.out_l", "mo_5.in");
        r.connect("mo_5.out", "mo_1.l");
        r.connect("mo_2.l", "mo_6.in");
        CHECK(r.connect("mo_6.out", "mo_5.in").size() == 1);
        const auto seen = [&] {
            const auto graph = r.run("rack.get", R"({"rack": "rk_1", "detail": "graph"})");
            const auto full = r.run("rack.get", R"({"rack": "rk_1", "detail": "full"})");
            std::string apart;
            for (const auto& one : full.find("apart")->asArray())
                apart += one.find("module")->asString();
            return std::tuple{json::writeCompact(*graph.find("feedback")), apart,
                              full.find("latency_samples")->asInt()};
        };
        const auto alone = seen();
        CHECK(alone == std::tuple{std::string("[]"), std::string("mo_5"), std::int64_t{64}});
        r.connect("mo_5.out", plugin ? "fx_2.gain" : "mo_7.in");
        r.connect(plugin ? "mo_4.out_l" : "mo_7.out", "mo_6.in");
        CHECK(std::get<0>(seen()) != "[]");
        auto tx = requireValue(r.app->beginTransaction(cmd::Origin{}, "Gone"));
        if (plugin)
            r.app->txn().modify<model::FxInstance>(
                {model::Kind::Fx, 2}, [](auto& fx) { fx.plugin.id = "com.example.gone"; });
        else
            r.app->txn().modify<model::RackModule>({model::Kind::Module, 7},
                                                   [](auto& m) { m.type = "com.example.gone"; });
        REQUIRE(r.app->commitTransaction(tx));
        CHECK(seen() == alone);
        DummyBackend backend({.mode = DummyBackend::Mode::Manual});
        REQUIRE(r.app->startEngine(backend, {.sampleRate = 48000, .blockSize = 128},
                                   {.anticipative = false, .workers = 0}));
        CHECK(seen() == alone);
        r.app->stopEngine();
        CHECK(r.run("module.align", R"({"module": "mo_5"})").find("modules")->size() == 1);
    }
}

TEST_CASE("racks: a cable at a port that its module lost closes no loop") {
    LateRack r;
    const auto write = [&](bool ports) {
        const std::string source = std::string(R"(#include <supple/script.h>
struct Way : Module {
    static constexpr ModuleInfo info = {.name = "Way", .id = "com.example.way", .vendor = "Example", .description = "Hands on what comes."};
    Input in = audioIn("In");
)") + (ports ? "    Input back = audioIn(\"Back\");\n" : "") +
                                   R"(    Output out = audioOut("Out");
    void process(int frames) {
        for (int i = 0; i < frames; ++i) out[0][i] = in[0][i];
    }
};
)";
        auto made = requireValue(
            r.call("module.write", json::Value::object({{"name", "way"}, {"source", source}})));
        INFO(json::writeCompact(made));
        REQUIRE(made["ok"] == true);
    };
    write(true);
    r.run("module.add", R"({"rack": "rk_1", "type": "com.example.way"})");  // mo_5
    r.run("module.add", R"({"rack": "rk_1", "type": "vca"})");
    r.connect("mo_2.l", "mo_3.in_l");
    r.connect("mo_3.out_l", "mo_6.in");
    r.connect("mo_2.l", "mo_5.in");
    r.connect("mo_5.out", "mo_6.in");
    r.connect("mo_6.out", "mo_1.l");
    const auto feedback = [&] {
        return json::writeCompact(
            r.run("rack.get", R"({"rack": "rk_1", "detail": "graph"})")["feedback"]);
    };
    CHECK(feedback() == "[]");
    r.connect("mo_6.out", "mo_5.back");
    CHECK(feedback() != "[]");
    write(false);
    CHECK(feedback() == "[]");
    CHECK(r.apart().find("mo_6") != std::string::npos);
}

TEST_CASE("racks: plug-ins that don't run are asked when both ways lead through one") {
    LateRack r;
    r.run("fx.patch.merge", R"({"fx": "fx_2", "patch": {"params": {"latency": "none"}}})");
    r.connect("mo_2.l", "mo_3.in_l");
    r.connect("mo_3.out_l", "mo_1.l");
    r.connect("mo_2.l", "mo_4.in_l");
    CHECK(r.connect("mo_4.out_l", "mo_1.l").size() == 1);
}

TEST_CASE("racks: a plug-in that is not there is silent, and hides nothing") {
    LateRack r;
    r.connect("mo_2.l", "mo_3.in_l");
    r.connect("mo_3.out_l", "mo_1.l");
    auto tx = requireValue(r.app->beginTransaction(cmd::Origin{}, "Gone"));
    r.app->txn().modify<model::FxInstance>({model::Kind::Fx, 2},
                                           [](auto& fx) { fx.plugin.id = "com.example.gone"; });
    REQUIRE(r.app->commitTransaction(tx));
    CHECK(r.connect("mo_2.l", "mo_1.l").size() == 1);
    CHECK(r.run("module.align", R"({"module": "mo_1"})").find("modules")->size() == 1);
}

TEST_CASE("racks: what a bypassed module doesn't pass on is not early") {
    LateRack r;
    r.run("fx.patch.merge", R"({"fx": "fx_2", "patch": {"params": {"latency": "none"}}})");
    r.connect("mo_2.l", "mo_3.in_l");
    r.connect("mo_3.out_l", "mo_4.in_l");
    r.connect("mo_4.out_l", "mo_1.l");
    r.connect("mo_4.out_r", "mo_1.r");
    CHECK(r.apart() == "[]");
    r.run("module.set", R"({"module": "mo_4", "bypass": true})");
    CHECK(r.apart() == "[]");
    r.connect("mo_2.r", "mo_4.in_r");
    CHECK(r.apart() != "[]");
}

TEST_CASE("racks: more signals than an Align module takes wait for the same one") {
    LateRack r;
    r.run("module.add", R"({"rack": "rk_1", "type": "notes"})");  // mo_5
    r.connect("mo_2.l", "mo_3.in_l");
    r.connect("mo_3.out_l", "mo_1.l");
    for (const char* from : {"mo_2.l", "mo_2.r", "mo_5.gate", "mo_5.pitch", "mo_5.velocity"})
        r.connect(from, "mo_1.r");
    const auto made = r.run("module.align", R"({"module": "mo_1"})");
    CHECK(made.find("modules")->size() == 2);
    CHECK(made.find("cables")->size() == 7);  // the late one leads both
    CHECK(r.apart() == "[]");
    const auto& modules = r.app->head().modules;
    const auto &first = *modules.find({model::Kind::Module, 6}),
               &second = *modules.find({model::Kind::Module, 7});
    CHECK((first.x != second.x || first.y != second.y));
}

TEST_CASE("racks: a merge aligns the cables that the branch did") {
    LateRack r;
    r.connect("mo_2.l", "mo_3.in_l");
    r.connect("mo_3.out_l", "mo_1.l");
    r.connect("mo_2.l", "mo_1.l");
    r.run("branch.create", R"({"name": "fix"})");
    r.run("branch.switch", R"({"name": "fix"})");
    r.run("module.align", R"({"module": "mo_1"})");
    const auto wanted = r.cables();
    r.run("branch.switch", R"({"name": "main"})");
    // Nothing is late here any more.
    r.run("fx.set", R"({"fx": "fx_1", "offline": true})");
    r.run("branch.merge", R"({"from": "fix"})");
    CHECK(r.cables() == wanted);
}

TEST_CASE("racks: a probe says what meets apart in what it measures") {
    LateRack r;
    r.connect("mo_2.l", "mo_3.in_l");
    r.connect("mo_3.out_l", "mo_1.l");
    const char* probe = R"({"rack": "rk_1", "ports": ["mo_3.out_l"], "seconds": 0.05})";
    CHECK(r.run("rack.probe", probe).find("warnings") == nullptr);
    r.connect("mo_2.l", "mo_1.l");
    const auto made = r.app->plugins().instancesMade();
    const auto told = r.run("rack.probe", probe);
    REQUIRE(told.find("warnings"));
    CHECK(told.find("warnings")->at(0).asString().find("64 samples") != std::string::npos);
    CHECK(r.app->plugins().instancesMade() == made);  // the render has its own
}
