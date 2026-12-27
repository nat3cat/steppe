// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Steps of a branch that can't be run again to the same end: a merge takes over what they left
// there. And racks and plug-ins that an older build's commands left otherwise than today's.
#include <functional>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "edits/branched_host.h"
#include "rack/module_catalog.h"

using namespace warp_test;

namespace {

struct Taken : Branched {
    // Runs a command whose step left more than today's does.
    template <class Change>
    void ran(const char* command, std::string_view args, const Change& change) {
        const cmd::Origin origin{cmd::Origin::Type::Test, "warp", "", "one step"};
        requireValue(bus->execute({command, *json::parse(args), origin}));
        const auto step = requireValue(app->beginTransaction(origin, command));
        change(app->txn());
        REQUIRE(app->commitTransaction(step));
    }
    // As v0.7.3 saved it, or this build.
    void saved(bool older, const std::function<void(json::Value&)>& edit = {}) {
        age([&](json::Value& song) {
            song["schema"] = older ? "supple.project/2.24" : std::string(model::kProjectSchema);
            if (edit) edit(song);
        });
    }
    std::string refused() {
        const auto merged = call("branch.merge", R"({"from":"idea"})");
        REQUIRE_FALSE(merged);
        return merged.error().toString();
    }
    // What the branch's object is called on main.
    std::string here(const std::string& id) const {
        const auto& ids = app->versions().version(app->head().version)->mergeRemap;
        const auto found = ids.find(*Id::parse(id));
        return found == ids.end() ? id : found->second.str();
    }
    json::Value asHere(json::Value value) const {
        if (value.isArray())
            for (json::Value& one : value.asArray()) one = asHere(std::move(one));
        if (value.isObject())
            for (auto& [key, one] : value.asObject()) one = asHere(std::move(one));
        if (!value.isString()) return value;
        const std::string text = value.asString();  // an id, or a port: mo_2.out
        const auto id = text.substr(0, text.find('.'));
        return Id::parse(id) ? json::Value(here(id) + text.substr(id.size())) : value;
    }
    static json::Value objects(const model::Session& s, const char* of) {
        const auto song = requireValue(json::parse(model::serializeProject(s)));
        const json::Value* all = song.find(of);
        return all ? *all : json::Value::object();
    }
    // The branch's objects are on main as they are there. `beside`: but for the places of modules,
    // where main has put one on the same.
    void same(const char* of, bool beside = false) {
        CAPTURE(std::string(of));
        const auto written = [&](json::Value object) {
            if (beside)
                for (const char* place : {"x", "y"}) object.asObject().erase(place);
            return json::writeCompact(object);
        };
        const auto now = objects(app->head(), of),
                   branch = objects(*app->versions().head("idea"), of);
        for (const auto& [id, there] : branch.asObject()) {
            CAPTURE(id);
            const json::Value* found = now.find(here(id));
            REQUIRE(found);
            CHECK(written(*found) == written(asHere(there)));
        }
    }
    void main() { run("branch.switch", R"({"name":"main"})"); }
    std::size_t modules() const { return app->head().modules.size(); }
};

// Has the song name a module type and a plug-in that nobody has.
void notInstalled(json::Value& song) {
    saved_song::forEachObject(song, [](json::Value& one) {
        for (const auto& [key, was, gone] :
             {std::tuple{"type", "com.suppleaudio.rack.vca", "granulator"},
              std::tuple{"id", "com.suppleaudio.test.gain", "com.example.gone"},
              std::tuple{"plugin", "com.suppleaudio.test.gain", "com.example.gone"}})
            if (const json::Value* name = one.find(key);
                name && name->isString() && name->asString() == was)
                one[key] = gone;
    });
}

const std::string kVca = R"({"rack":"rk_1","type":"vca"})",
                  kLfo = R"({"rack":"rk_1","type":"lfo"})";

}  // namespace

TEST_CASE("modules that a branch pasted are merged, whatever has been copied since") {
    for (const bool older : {false, true})
        for (const bool wentOn : {false, true}) {
            CAPTURE(older);
            CAPTURE(wentOn);
            Taken h;
            h.run("rack.add", R"({"track":"tr_1"})");
            h.run("module.add", kVca);
            h.run("module.add", kLfo);
            h.run("cable.add", R"({"from":"mo_3.out","to":"mo_2.level","amount":3})");
            h.run("module.add", R"({"rack":"rk_1","plugin":"com.suppleaudio.test.gain"})");
            h.run("fx.param.set", R"({"fx":"fx_1","values":{"gain":-7}})");
            h.branch();
            h.run("module.copy", R"({"modules":["mo_2","mo_3","mo_4"]})");
            h.run("rack.paste", R"({"rack":"rk_1"})");
            h.run("module.set", R"({"module":"mo_5","params":{"level":-6}})");
            h.main();
            if (wentOn) h.run("module.add", kLfo);  // which is called mo_5 too
            h.run("module.copy", R"({"modules":["mo_1"]})");
            h.saved(older);
            h.merge();
            CHECK(h.modules() == (wentOn ? 8 : 7));
            CHECK(h.here("mo_5") == (wentOn ? "mo_6" : "mo_5"));
            h.same("modules", wentOn);
            for (const char* of : {"cables", "fx"}) h.same(of);
            CHECK(model::checkInvariants(h.app->head()));
        }
}

TEST_CASE("a step that was taken over is known when its branch is merged again") {
    Taken h;
    h.run("rack.add", R"({"track":"tr_1"})");
    h.run("module.add", kVca);
    h.branch();
    h.run("module.copy", R"({"modules":["mo_2"]})");
    // What it adds first is gone at its end.
    h.run("batch", R"({"steps":[
        {"command":"module.add","args":{"rack":"rk_1","type":"lfo"}},
        {"command":"module.remove","args":{"module":"mo_3"}},
        {"command":"rack.paste","args":{"rack":"rk_1"}}]})");
    REQUIRE(h.modules() == 3);
    h.main();
    h.run("track.set", R"({"track":"tr_1","name":"Main went on"})");
    h.merge();
    CHECK(h.modules() == 3);
    h.run("module.add", kLfo);
    h.run("branch.switch", R"({"name":"idea"})");
    h.run("module.add", kVca);
    // Neither need take the other's line over for what both have.
    const auto took = [&](const char* args) {
        return h.run("branch.merge", args).find("fast_forward")->asBool();
    };
    CHECK_FALSE(took(R"({"from":"main","into":"idea"})"));
    CHECK(h.modules() == 5);
    h.main();
    h.run("track.set", R"({"track":"tr_1","volume_db":-3})");
    CHECK_FALSE(took(R"({"from":"idea"})"));
    CHECK(h.modules() == 5);
    CHECK(model::checkInvariants(h.app->head()));
}

TEST_CASE("a plug-in that a branch pasted has its state on main, whatever became of the first") {
    Taken h;
    h.run("rack.add", R"({"track":"tr_1"})");
    h.run("module.add", R"({"rack":"rk_1","plugin":"com.suppleaudio.test.raw-gain"})");
    h.run("fx.param.set", R"({"fx":"fx_1","values":{"gain":0.25}})");
    h.branch();
    h.run("module.copy", R"({"modules":["mo_2"]})");
    h.run("rack.paste", R"({"rack":"rk_1"})");
    const auto pasted = h.app->head().fx.find({Kind::Fx, 2})->state;
    REQUIRE(pasted);
    REQUIRE(h.app->head().blobs.contains(*pasted));
    h.main();
    SUBCASE("removed") { h.run("module.remove", R"({"module":"mo_2"})"); }
    SUBCASE("turned") { h.run("fx.param.set", R"({"fx":"fx_1","values":{"gain":0.75}})"); }
    REQUIRE_FALSE(h.app->head().blobs.contains(*pasted));
    h.merge();
    const auto kept = [&] {
        const auto& s = h.app->head();
        const auto* fx = s.fx.find(*Id::parse(h.here("fx_2")));
        REQUIRE(fx);
        CHECK(fx->state == pasted);
        for (const auto& e : s.fx) CHECK(s.blobs.contains(*e.value->state));
    };
    kept();
    h.run("branch.delete", R"({"name":"idea"})");
    kept();
    h.run("project.save", R"({"path":"song.json"})");
    h.run("project.open", R"({"path":"song.json"})");
    const auto& s = h.app->head();
    CHECK(s.blobs.contains(*pasted));
    for (const auto& e : s.fx) CHECK(s.blobs.contains(*e.value->state));
}

TEST_CASE("modules that a branch pasted lie beside those that main has put there") {
    for (const char* paste : {R"({"rack":"rk_1"})", R"({"rack":"rk_1","x":40,"y":600})"})
        for (const int added : {0, 1, 6}) {
            CAPTURE(std::string(paste));
            CAPTURE(added);
            Taken h;
            h.run("rack.add", R"({"track":"tr_1"})");
            h.run("module.add", kVca);
            h.run("module.add", kLfo);
            h.branch();
            h.run("module.copy", R"({"modules":["mo_2","mo_3"]})");
            h.run("rack.paste", paste);
            h.main();
            for (int i = 0; i < added; ++i) h.run("module.add", kVca);
            if (added) h.run("module.add", R"({"rack":"rk_1","type":"lfo","x":40,"y":600})");
            h.run("track.set", R"({"track":"tr_1","name":"Main went on"})");
            const auto before = h.modules();
            h.merge();
            REQUIRE(h.modules() == before + 2);
            const auto& s = h.app->head();
            for (const auto& a : s.modules)
                for (const auto& b : s.modules) {
                    if (!(a.id < b.id)) continue;
                    CAPTURE(a.id.str());
                    CAPTURE(b.id.str());
                    const auto &p = *a.value, &q = *b.value;
                    const auto [pw, ph] = moduleSize(typeOfModule(*h.app, p).get());
                    const auto [qw, qh] = moduleSize(typeOfModule(*h.app, q).get());
                    const bool apart =
                        p.x + pw <= q.x || q.x + qw <= p.x || p.y + ph <= q.y || q.y + qh <= p.y;
                    CHECK(apart);
                }
            const auto at = [&](const model::Session& where, const std::string& id) {
                const auto* m = where.modules.find(*Id::parse(id));
                REQUIRE(m);
                return std::pair{m->x, m->y};
            };
            const auto& there = *h.app->versions().head("idea");
            const auto first = at(s, h.here("mo_4")), second = at(s, h.here("mo_5"));
            const auto was = at(there, "mo_4"), next = at(there, "mo_5");
            // Together, as they were laid out, and where they were if nothing is there.
            CHECK(second.first - first.first == doctest::Approx(next.first - was.first));
            CHECK(second.second - first.second == doctest::Approx(next.second - was.second));
            if (!added) CHECK(first == was);
        }
}

TEST_CASE("what a merge put or called otherwise than its branch is changed on by the branch") {
    // Main has not touched it since: the merge itself chose what was free.
    for (const bool reopened : {false, true}) {
        CAPTURE(reopened);
        Taken h;
        h.run("rack.add", R"({"track":"tr_1"})");
        h.run("module.add", kVca);
        h.run("module.add", kLfo);
        h.branch();
        h.run("module.copy", R"({"modules":["mo_2","mo_3"]})");
        h.run("rack.paste", R"({"rack":"rk_1"})");
        h.run("module.add", kVca);  // mo_6, where there is room
        h.run("track.add");         // tr_2 with the next name and colour
        h.main();
        for (int i = 0; i < 3; ++i) h.run("module.add", kVca);
        h.run("track.add");
        h.merge();
        const auto at = [&](const char* branch, const std::string& id) {
            const auto* m = h.app->versions().head(branch)->modules.find(*Id::parse(id));
            REQUIRE(m);
            return std::pair{m->x, m->y};
        };
        const auto pasted = h.here("mo_4"), added = h.here("mo_6"), track = h.here("tr_2");
        REQUIRE(at("main", pasted) != at("idea", "mo_4"));
        REQUIRE(at("main", added) != at("idea", "mo_6"));
        const auto named = [&](const char* branch, const std::string& id) {
            return h.app->versions().head(branch)->tracks.find(*Id::parse(id))->name;
        };
        REQUIRE(named("main", track) != named("idea", "tr_2"));
        if (reopened) h.saved(false);
        h.run("branch.switch", R"({"name":"idea"})");
        h.run("module.set", R"({"module":"mo_4","x":900,"y":700})");
        h.run("module.set", R"({"module":"mo_6","x":1100,"y":700})");
        h.run("track.set", R"({"track":"tr_2","name":"Keys","color":"red"})");
        h.main();
        SUBCASE("") {
            h.merge();
            CHECK(at("main", pasted) == std::pair{900., 700.});
            CHECK(at("main", added) == std::pair{1100., 700.});
            CHECK(named("main", track) == "Keys");
            h.run("branch.switch", R"({"name":"idea"})");
            h.run("track.set", R"({"track":"tr_2","name":"Organ"})");
            h.merge();
            CHECK(named("main", track) == "Organ");
        }
        SUBCASE("unless main has changed it since") {
            h.run("module.set", R"({"module":")" + pasted + R"(","x":40})");
            CHECK(h.refused().find(pasted + ": both branches changed x") != std::string::npos);
        }
    }
}

TEST_CASE("a vocoder that an older branch added before the synth is merged there") {
    for (const bool older : {true, false}) {
        CAPTURE(older);
        Taken h;
        h.run("fx.add", R"({"track":"tr_1","plugin":"com.suppleaudio.test.sine"})");
        h.branch();
        h.run("fx.add", R"({"track":"tr_1","plugin":"com.suppleaudio.test.heard-gain","index":0})");
        h.saved(older, [](json::Value& song) {
            saved_song::forEachStep(song, "fx.add",
                                    [](json::Value& args) { args.asObject().erase("index"); });
        });
        h.main();
        h.run("track.set", R"({"track":"tr_1","name":"Main went on"})");
        h.merge();
        const auto& chain = h.app->head().tracks.find(Id{Kind::Track, 1})->chain;
        const Id synth{Kind::Fx, 1}, vocoder{Kind::Fx, 2};
        CHECK(chain == (older ? std::vector<Id>{vocoder, synth} : std::vector<Id>{synth, vocoder}));
    }
}

TEST_CASE("knobs that an older branch drew are merged as they are there") {
    Taken h;
    h.run("rack.add", R"({"track":"tr_1"})");
    h.run("module.add", kLfo);
    h.branch();
    h.run("track.set", R"({"track":"tr_1","volume_db":-3})");
    h.run("module.randomize", R"({"module":"mo_2","amount":1})");
    h.saved(true, [](json::Value& song) {
        saved_song::forEachStep(song, "module.randomize",
                                [](json::Value& args) { args.asObject().erase("seed"); });
    });
    REQUIRE(h.app->versions().head("idea")->modules.find({Kind::Module, 2})->params.size() > 1);
    h.merge();
    h.same("modules");
}

TEST_CASE("a module or a plug-in that is not installed is merged as the branch has it") {
    for (const bool older : {false, true}) {
        CAPTURE(older);
        Taken h;
        h.run("rack.add", R"({"track":"tr_1"})");
        h.run("module.add", kLfo);
        h.run("fx.add", R"({"track":"tr_1","plugin":"com.suppleaudio.test.edge"})");
        h.branch();
        h.run("module.add", R"({"rack":"rk_1","type":"vca","params":{"level":-9}})");
        h.run("cable.add", R"({"from":"mo_2.out","to":"mo_3.level"})");
        h.run("module.set", R"({"module":"mo_3","params":{"level":-5}})");
        h.run("fx.add", R"({"track":"tr_1","plugin":"com.suppleaudio.test.gain","index":0,
                            "patch":{"params":{"gain":-9}}})");
        h.run("fx.param.set", R"({"fx":"fx_2","values":{"gain":-5}})");
        h.run("env.add", R"({"fx":"fx_2","param":"gain","points":[{"beat":0,"value":-3}]})");
        h.main();
        h.run("module.add", R"({"rack":"rk_1","type":"lfo"})");
        h.run("fx.add", R"({"track":"tr_1","plugin":"com.suppleaudio.test.edge"})");
        h.saved(older, notInstalled);
        h.merge();
        h.same("modules", true);
        for (const char* of : {"cables", "fx", "envelopes"}) h.same(of);
        CHECK(h.modules() == 4);
        // Main's own effect stays, behind the one that was put first.
        const auto& chain = h.app->head().tracks.find({Kind::Track, 1})->chain;
        REQUIRE(chain.size() == 3);
        CHECK(chain[0].str() == h.here("fx_2"));
        CHECK(chain[1].str() == "fx_1");
        CHECK(chain[2].str() == "fx_2");
        CHECK(h.here("fx_2") == "fx_3");
        CHECK(model::checkInvariants(h.app->head()));
    }
}

TEST_CASE("what is taken over from a branch does not go past what main has done") {
    Taken h;
    h.run("rack.add", R"({"track":"tr_1"})");
    h.run("module.add", kVca);
    h.branch();
    std::string expected;
    std::function<void(json::Value&)> edit;
    SUBCASE("main froze the track of what was pasted") {
        h.run("module.copy", R"({"modules":["mo_2"]})");
        h.run("rack.paste", R"({"rack":"rk_1"})");
        expected = "frozen";
    }
    SUBCASE("main froze the track of a plug-in that is not installed") {
        h.run("fx.add", R"({"track":"tr_1","plugin":"com.suppleaudio.test.gain"})");
        edit = notInstalled;
        expected = "frozen";
    }
    SUBCASE("main removed the rack") {
        h.run("module.copy", R"({"modules":["mo_2"]})");
        h.run("rack.paste", R"({"rack":"rk_1"})");
        expected = "rk_1";
    }
    h.main();
    if (expected == "frozen")
        h.finish("track.freeze", *json::parse(R"({"track":"tr_1","job":true})"));
    else
        h.run("rack.remove", R"({"rack":"rk_1"})");
    h.saved(false, edit);
    const auto before = h.app->versions().headVersion("main");
    const auto why = h.refused();
    CAPTURE(why);
    CHECK(why.find(expected) != std::string::npos);
    CHECK(h.app->versions().headVersion("main") == before);
}

TEST_CASE("a send that an older branch gave another track keeps its channels") {
    Taken h;
    h.run("track.add", R"({"name":"Wide","type":"buss","channels":4})");
    h.run("track.add", R"({"name":"Narrow","type":"buss"})");
    h.run("route.add", R"({"from":"tr_1","to":"tr_2","channels":{"from":[1,2],"to":[3,4]}})");
    h.branch();
    const auto map = h.app->head().routes.begin()->value->channels;
    h.ran("route.set", R"({"route":"sd_1","to":"tr_3","channels":{"from":[1,2],"to":[1,2]}})",
          [&](model::EditTxn& t) {
              t.modify<model::Route>({Kind::Route, 1}, [&](auto& r) { r.channels = map; });
          });
    h.saved(true, [](json::Value& song) {
        saved_song::forEachStep(song, "route.set",
                                [](json::Value& args) { args.asObject().erase("channels"); });
    });
    h.merge();
    h.same("routes");
}

TEST_CASE("a plug-in that an older branch moved keeps its channels") {
    for (const bool older : {false, true}) {
        CAPTURE(older);
        Taken h;
        h.run("track.add", R"({"name":"Other"})");
        h.run("fx.add", R"({"track":"tr_1","plugin":"com.suppleaudio.test.gain"})");
        h.run("fx.set", R"({"fx":"fx_1","pins":{"in":[2,1],"out":[1,2]}})");
        const auto pins = h.app->head().fx.begin()->value->pins;
        h.branch();
        h.ran("fx.move", R"({"fx":"fx_1","track":"tr_2","index":0})", [&](model::EditTxn& t) {
            if (older)
                t.modify<model::FxInstance>({Kind::Fx, 1}, [&](auto& fx) { fx.pins = pins; });
        });
        h.saved(older);
        h.merge();
        h.same("fx");
        CHECK(h.app->head().fx.begin()->value->pins == (older ? pins : model::PinMap{}));
    }
}

TEST_CASE("the racks of an older branch are merged as they play there: not aligned") {
    for (const bool older : {false, true}) {
        CAPTURE(older);
        Taken h;
        h.run("fx.add", R"({"track":"tr_1","plugin":"com.suppleaudio.test.gain"})");
        h.branch();
        h.ran("modulate", R"({"target":{"fx":"fx_1","param":"gain"},"source":"lfo"})",
              [&](model::EditTxn& t) {
                  t.modify<model::Rack>({Kind::Rack, 1}, [&](auto& r) { r.align = !older; });
              });
        h.saved(older);
        h.merge();
        h.same("racks");
        CHECK(h.app->head().racks.begin()->value->align == !older);
    }
}

TEST_CASE("a cable that an older branch made without an amount keeps the one it got") {
    Taken h;
    h.run("rack.add", R"({"track":"tr_1"})");
    h.run("module.add", kVca);
    h.run("module.add", kLfo);
    h.branch();
    const auto was = [](unsigned cable, double amount) {  // half the range that the knob had
        return [=](model::EditTxn& t) {
            t.modify<model::Cable>({Kind::Cable, cable}, [&](auto& c) { c.amount = amount; });
        };
    };
    h.ran("cable.add", R"({"from":"mo_3.out","to":"mo_2.response"})", was(1, 0.25));
    h.run("cable.add", R"({"from":"mo_3.out","to":"mo_2.level","amount":7})");
    h.run("cable.set", R"({"cable":"cb_1","color":"#112233"})");
    h.saved(true);
    h.merge();
    h.same("cables");
}

TEST_CASE("the modules of an older branch are merged where they are there") {
    struct Placed {
        const char* command;
        std::string args;
        std::vector<unsigned> modules;
    };
    const Placed cases[] = {{"module.duplicate", R"({"modules":["mo_2","mo_3"]})", {4, 5}},
                            {"module.add", kVca, {4}},
                            {"rack.arrange", R"({"rack":"rk_1"})", {1, 2, 3}}};
    for (const Placed& placed : cases)
        for (const bool wentOn : {false, true}) {
            CAPTURE(std::string(placed.command));
            CAPTURE(wentOn);
            Taken h;
            h.run("rack.add", R"({"track":"tr_1"})");
            h.run("module.add", kVca);
            h.run("module.add", kLfo);
            h.branch();
            h.ran(placed.command, placed.args, [&](model::EditTxn& t) {
                for (const unsigned n : placed.modules)
                    t.modify<model::RackModule>({Kind::Module, n}, [&](auto& m) {
                        m.x += 31 * n;
                        m.y += 57;
                    });
            });
            h.main();
            if (wentOn) h.run("module.add", kLfo);
            h.saved(true);
            h.merge();
            if (!wentOn) {
                h.same("modules");
                continue;
            }
            // Among other modules each finds a place of its own.
            std::set<std::pair<double, double>> places;
            for (const auto& e : h.app->head().modules) places.insert({e.value->x, e.value->y});
            CHECK(places.size() == h.modules());
        }
}
