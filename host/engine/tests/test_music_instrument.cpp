// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>
#include <supple/audio/audio_file.h>
#include <supple/base/files.h>
#include <supple/test/result.h>
#include <algorithm>
#include <cmath>
#include "engine_fixture.h"

namespace {
using namespace supple;
using namespace supple::engine;
using namespace engine_fixture;
using Value = json::Value;
namespace fs = std::filesystem;

const fs::path kPlayer = fs::path(STOCK_CLAP_DIR) / "Script Player.clap";
const std::string kKeys = R"lua(
local ring=knob("Ring",.25,.05,.8)
local glass=instrument("Glass", (sine(pitch) + sine(pitch*2.71)*decay(.035)*.29)
                              *adsr(.002,.04,.6,.15)*decay(ring))
local hiss=instrument("Hiss",highpass(noise(),4000)*decay(.025))
play(glass,0,"C4",.5)
play(glass,.25,"G4",.5)
play(glass,1,"D5",.5)
emit(hiss,0,.25,.04)
)lua";

struct Keys {
    ProcessTempDir dir{"supple-music-instrument-"};
    DummyBackend backend{{.mode = DummyBackend::Mode::Manual, .captureFrames = 54016}};
    EngineRegistry registry;
    std::unique_ptr<EngineApp> app;
    std::unique_ptr<cmd::Dispatcher> bus;
    explicit Keys(bool usePlayer = true) {
        AppOptions opts;
        opts.workdir = dir.path;
        opts.pluginPath = {usePlayer ? kPlayer : fs::path(FIXTURE_CLAP_PATH)};
        app = createApp(opts, model::Project::linear());
        bus = std::make_unique<cmd::Dispatcher>(registry, *app);
    }
    Result<Value> call(const std::string& name, Value args = Value::object()) {
        return bus->execute({name, std::move(args), {cmd::Origin::Type::Test, "music", {}}});
    }
    Value run(const std::string& name, Value args = Value::object()) {
        return requireValue(call(name, std::move(args)));
    }
    std::vector<std::vector<float>> mix(const std::string& name) {
        auto path =
            run("render.mix", Value::object({{"name", name}, {"end_beat", 2}}))["path"].asString();
        return requireValue(audio::readAudio(path)).channels;
    }
    Value keys(const char* target = "track") {
        return Value::object({{"source", kKeys},
                              {"target", target},
                              {"length", 2},
                              {"instrument", "Glass"},
                              {"copy_notes", std::string_view(target) == "track"}});
    }
};

TEST_CASE("music instruments: generating DSP needs no player and touches no files") {
    Keys k(false);
    auto a = k.keys("source");
    auto checked = k.run("music.instrument", a);
    CHECK(checked["parameters"]["Ring"] == "ring");
    CHECK(checked["source"].asString().find("voiceHz(") != std::string::npos);
    CHECK(checked["source"].asString().find("noise") == std::string::npos);
    CHECK_FALSE(fs::exists(k.app->scriptDir()));
    CHECK(k.app->head().items.empty());
    a["source"] = kKeys + "play(glass, 1.5, 61, .25)";
    CHECK(k.run("music.instrument", a) == checked);
    a["source"] = kKeys + "-- rename a phrase";
    a["controls"] = Value::object({{"Ring", .35}});
    CHECK(k.run("music.instrument", a)["plugin"] != checked["plugin"]);
    CHECK(requireError(k.call("music.instrument", Value::object({{"source", kKeys}}))).code ==
          "music.instrument");
    CHECK(
        requireError(k.call("music.instrument", Value::object({{"source", "emit(t,0,1)"}}))).code ==
        "music.instrument");
    auto library = k.run("music.instrument", k.keys("library"));
    CHECK_FALSE(library["listed"].asBool());
    const auto path = fs::path(library["path"].asString());
    REQUIRE(fs::exists(path));
    CHECK(requireValue(readTextFile(path)) == checked["source"].asString());
    auto before = k.app->head().version;
    CHECK(requireError(k.call("music.instrument", k.keys())).code == "music.player");
    CHECK(k.app->head().version == before);
    REQUIRE(writeFileAtomic(path, "// a manual edit"));
    CHECK(requireError(k.call("music.instrument", k.keys("library"))).code == "dsp.conflict");
    CHECK(requireValue(readTextFile(path)) == "// a manual edit");
}

TEST_CASE("music instruments: the live language accepts the whole signal vocabulary") {
    Keys k(false);
    const auto all = R"lua(
local level=knob("Output gain",.4,.01,.8)
local v=knob("A one",.3,0,1)+knob("A-one",.3,0,1)+knob("2",.2,0,1)
local a=saw(pitch)+square(-pitch*2)+triangle(pitch/2)+sine(pitch)
local b=lowpass(a+highpass(noise(),600,1.3),3000*velocity,2)+bandpass(a,800,level+1)
local c=min(abs(sin(t)),cos(t))+exp(-t)+max(t,1)^.5 + drift(3)
instrument("Copper",tanh(b+c)*attack(.03)*decay(.3)*adsr(0,0,.5,0)*v*level)
)lua";
    auto result = k.run("music.instrument", Value::object({{"source", all}}));
    CHECK(result["parameters"]["Output gain"] == "output_gain_2");
    CHECK(result["parameters"]["A one"] == "a_one");
    CHECK(result["parameters"]["A-one"] == "a_one_2");
    CHECK(result["parameters"]["2"] == "knob_2");
    auto bad = Value::object({{"source", R"lua(instrument("bad\nname",t))lua"}});
    CHECK(requireError(k.call("music.instrument", bad)).code == "music.label");
    const auto quoted = R"lua(instrument('She said "play" \\',sine(pitch)))lua";
    CHECK(k.run("music.instrument", Value::object({{"source", quoted}}))["instrument"] ==
          "She said \"play\" \\");
    auto big =
        Value::object({{"source", "local x=pitch for i=1,194 do x=x+1 end instrument('Big',x)"}});
    CHECK(requireError(k.call("music.instrument", big)).code == "music.instrument");
}

TEST_CASE("music instruments: a score becomes a playable track with editable notes in one undo") {
    if (!fs::exists(kPlayer)) {
        MESSAGE("no Script Player in this configuration");
        return;
    }
    Keys k;
    auto track = k.run("track.add", Value::object({{"name", "Original"}}));
    auto original =
        k.run("music.write",
              Value::object({{"track", track["track"]}, {"source", kKeys}, {"length", 2}}));
    k.run("track.set", Value::object({{"track", track["track"]}, {"mute", true}}));
    const auto before = k.app->head().version;
    auto job = k.run("music.instrument", Value::object({{"item", original["item"]},
                                                        {"target", "track"},
                                                        {"instrument", "Glass"},
                                                        {"copy_notes", true},
                                                        {"job", true}}));
    auto done = k.run("job.wait", job);
    INFO(json::writeCompact(done));
    REQUIRE(done["status"] == "done");
    auto made = done["result"];
    CHECK(k.app->head().version == before + 1);
    CHECK(made["notes"].asInt() == 3);
    CHECK(made["track"] == "tr_2");
    auto fx = Value::object({{"fx", made["fx"]}});
    CHECK(k.run("fx.patch.get", fx)["patch"]["params"]["ring"].asDouble() == doctest::Approx(.25));
    auto item = Value::object({{"item", made["item"]}});
    auto notes = k.run("midi.notes", item);
    REQUIRE(notes["notes"].size() == 3);
    CHECK(notes["notes"].at(1).find("pitch")->asInt() == 67);
    CHECK(requireError(k.call("music.get", item)).code == "music.missing");
    k.run("history.undo");
    CHECK(k.app->head().items.size() == 1);
    CHECK(k.app->head().fx.empty());
    CHECK(fs::is_regular_file(made["path"].asString()));
    k.run("history.redo");
    const auto audio = k.mix("keys");
    REQUIRE(audio.size() == 2);
    REQUIRE(audio.front().size() >= 48000);
    CHECK(*std::max_element(audio.front().begin(), audio.front().end()) > .12f);
    // A real Script Player instance in the callback plays exactly the
    // same performance as an offline mix, including overlapping releases.
    REQUIRE(k.app->startEngine(k.backend, {.sampleRate = 48000, .blockSize = 128},
                               {.anticipative = false}));
    k.run("transport.play");
    k.backend.run(420);
    const auto offset = k.app->engine()->outputLatency();
    k.app->stopEngine();
    for (int c = 0; c < 2; ++c) {
        const auto& live = k.backend.capture().channels[c];
        REQUIRE(live.size() >= offset + 48000);
        CHECK(std::equal(audio[c].begin(), audio[c].begin() + 48000, live.begin() + offset));
    }
    fx["values"] = Value::object({{"ring", .7}});
    k.run("fx.param.set", fx);
    auto changed = k.mix("new_ring");
    CHECK(changed != audio);
    auto path = Value::object({{"path", (k.dir.path / "song.json").string()}});
    k.run("project.save", path);
    k.run("project.open", path);
    CHECK(k.mix("reopened") == changed);
    CHECK(k.run("music.get", Value::object({{"item", original["item"]}}))["recipe"]["source"] ==
          kKeys);
}
TEST_CASE("music instruments: preserve accents, articulation, overlap and distinct noise hits") {
    if (!fs::exists(kPlayer)) return;
    Keys k;
    auto args = k.keys();
    args["source"] = R"lua(
        local key=instrument("Glass",sine(pitch)*velocity*decay(.11))
        for i,g in ipairs({.2,.3,.6,.9}) do play(key,(i-1)*.5,69,.5,g,0,.5) end
    )lua";
    auto made = k.run("music.instrument", args);
    auto patch = k.run("fx.patch.get", Value::object({{"fx", made["fx"]}}))["patch"]["params"];
    CHECK(patch["articulation"].asDouble() == doctest::Approx(.5));
    CHECK(patch["key_dynamics"] == "level");
    CHECK(patch["output_gain"].asDouble() == doctest::Approx(.9));
    auto notes = k.run("midi.notes", Value::object({{"item", made["item"]}}))["notes"];
    REQUIRE(notes.size() == 4);
    int j = 0;
    for (int v : {28, 42, 85, 127}) CHECK(notes.at(j++).find("velocity")->asInt() == v);
    auto audio = k.mix("accents")[0];
    // Skip the preceding live voice's 2 ms key-up fade.
    const auto peak = *std::max_element(audio.begin() + 36096, audio.end());
    CHECK(peak > .4f);
    CHECK(peak < .46f);
    k.run("history.undo");
    args["source"] = R"lua(
        local pad=instrument("Glass",sine(pitch)*adsr(.03,.1,.7,.5))
        for i=1,12 do play(pad,0,45+i,1,.025) end
    )lua";
    made = k.run("music.instrument", args);
    auto voiceCount = k.run("fx.patch.get",
                            Value::object({{"fx", made["fx"]}}))["patch"]["params"]["voice_limit"];
    CHECK(voiceCount.asInt() == 12);
    k.run("history.undo");
    args["source"] = R"lua(
        local hat=instrument("Glass",noise()*decay(.024))
        for i=0,3 do emit(hat,.5*i,.25,.15) end
    )lua";
    k.run("music.instrument", args);
    auto hiss = k.mix("hiss");
    CHECK(hiss == k.mix("hiss2"));
    double diff = 0;
    for (int i = 0; i < 1024; ++i)
        diff += static_cast<double>(std::abs(hiss[0][i] - hiss[0][12000 + i]));
    CHECK(diff > 1);
    args["source"] = "instrument('Glass',sine(pitch)/t)";
    args["copy_notes"] = false;
    CHECK(requireError(k.call("music.instrument", args)).code == "music.signal");
}

TEST_CASE("music instruments: the selected audio interval becomes a working Script Player sample") {
    Keys k;
    auto sound = k.run("music.write",
                       Value::object({{"source", "emit(sine(333),0,1,.3) emit(sine(555),1,1,.7)"},
                                      {"length", 2},
                                      {"new_track", true}}));
    k.run("track.set", Value::object({{"track", sound["track"]}, {"mute", true}}));
    k.run("item.split", Value::object({{"item", sound["item"]}, {"at", 1}}));
    const auto keys = R"(
        local start = knob("Material", 0, 0, .4)
        local sample_time = start + t*pitch/440
        local s = sample(sample_time, 1)*.5+sample(sample_time, 2)*.5
        local k = instrument("Flywheel", s)
        play(k,0,69,1,.5)
    )";
    auto args = Value::object({{"source", keys}, {"input", "it_2"}});
    auto source = k.run("music.instrument", args);
    CHECK(source["requires_material"].asBool());
    CHECK(source["material_seconds"].asDouble() == .5);
    CHECK(source["source"].asString().find("AudioFile material") != std::string::npos);
    CHECK(source["source"].asString().find(k.dir.path.string()) == std::string::npos);
    CHECK(source["parameters"]["Material"] == "material_2");
    CHECK_FALSE(fs::exists(k.app->scriptDir()));
    args["target"] = "library";
    auto entry = k.run("music.instrument", args);
    const auto file = fs::path(entry["properties"]["material"].asString());
    auto sample = requireValue(audio::readAudio(file));
    CHECK(sample.frames() == 24000);
    CHECK(sample.channels[0][100] ==
          doctest::Approx(.7 * std::sin(2 * 3.141592653589793 * 555 * 100 / 48000)).epsilon(1e-5));
    CHECK(k.run("music.instrument", args)["properties"] == entry["properties"]);
    SUBCASE("an edited recording is never overwritten") {
        REQUIRE(writeFileAtomic(file, "hand edit"));
        CHECK(requireError(k.call("music.instrument", args)).code == "music.library");
        CHECK(requireValue(readTextFile(file)) == "hand edit");
    }
    SUBCASE("the plugin loads the selected recording and plays the written note") {
        if (!fs::exists(kPlayer)) return;
        args["target"] = "track";
        args["copy_notes"] = true;
        auto made = k.run("music.instrument", args);
        auto patch = k.run("fx.patch.get", Value::object({{"fx", made["fx"]}}))["patch"];
        CHECK(patch["properties"]["material"] == file.string());
        auto mix = k.mix("flywheel");
        REQUIRE(mix[0].size() >= 48000);
        CHECK(*std::max_element(mix[0].begin(), mix[0].end()) > .2f);
        auto path = Value::object({{"path", (k.dir.path / "instrument.json").string()}});
        k.run("project.save", path);
        k.run("project.open", path);
        CHECK(k.mix("again") == mix);
    }
}

}  // namespace
