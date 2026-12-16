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
    ProcessTempDir dir;
    DummyBackend backend{{.mode = DummyBackend::Mode::Manual, .captureFrames = 54016}};
    EngineRegistry registry;
    std::unique_ptr<EngineApp> app;
    std::unique_ptr<cmd::Dispatcher> bus;
    explicit Keys(bool usePlayer = true, const std::string& prefix = "supple-music-instrument-")
        : dir(prefix) {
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

// Three distinct pitches and levels in one recording. Each pad starts 20 to 30 ms
// into its slice, so its .2 s hit never crosses into the next.
const std::string kSlices =
    "emit(sine(220),0,.5,.2) emit(sine(660),.5,.5,.5) emit(sine(1100),1,.5,.35)";
// C2, D2 and E2 are pads. Every tap is 50 ms long. No other key has a slice, in
// particular the A4 that stands in for a key elsewhere.
const std::string kKit = R"lua(
local starts = {C2=.02, [38]=.28, E2=.53}
local trim = {C2=1, [38]=.8, E2=.5}
local kit = instrument("Kit", sample(by_key(starts)+t)*by_key(trim)*velocity*oneshot(.2))
play(kit, .25, "C2", .1, {gain=.6, pan=0, velocity=.7, send=0})
play(kit, .75, 38, .1, {gain=.15, velocity=.7})
play(kit, 1.25, "E2", .1, {gain=.6, velocity=.7})
)lua";
constexpr size_t kHit = 9600, kTaper = 96;  // .2 s and 2 ms at 48 kHz

// A muted channel holding the recording. Returns its item.
std::string recordSlices(Keys& k) {
    auto made = k.run("music.write",
                      Value::object({{"source", kSlices}, {"length", 2}, {"new_track", true}}));
    k.run("track.set", Value::object({{"track", made["track"]}, {"mute", true}}));
    return made["item"].asString();
}

double loudest(const std::vector<float>& sound, size_t from, size_t to) {
    REQUIRE(to <= sound.size());
    double peak = 0;
    for (auto i = from; i < to; ++i) peak = std::max(peak, std::abs(static_cast<double>(sound[i])));
    return peak;
}

// One full hit of the recording from `start`, then nothing up to `until`.
// The body runs well past the key-up at 2400 frames and stops at the taper.
void checkHit(const std::vector<std::vector<float>>& mix, size_t at, size_t until,
              const std::vector<float>& recording, size_t start, double gain) {
    CAPTURE(at);
    CAPTURE(start);
    REQUIRE(mix.size() == 2);
    REQUIRE(start + kHit <= recording.size());
    REQUIRE(loudest(recording, start, start + kHit) * gain > .01);
    const size_t body = kHit - kTaper - 2;
    for (const auto& channel : mix) {
        REQUIRE(until <= channel.size());
        double error = 0;
        for (size_t i = 0; i < body; ++i)
            error = std::max(error, std::abs(static_cast<double>(channel[at + i]) -
                                             static_cast<double>(recording[start + i]) * gain));
        CHECK(error < 1e-4);
        CHECK(loudest(channel, at + kHit + 2, until) < 1e-6);
    }
}

TEST_CASE("music instruments: mapped pads keep their slices, levels and tails on the piano roll") {
    if (!fs::exists(kPlayer)) {
        MESSAGE("no Script Player in this configuration");
        return;
    }
    Keys k;
    const auto input = recordSlices(k);
    auto score = k.run(
        "music.write",
        Value::object({{"source", kKit}, {"input", input}, {"length", 2}, {"new_track", true}}));
    const auto written = k.mix("score");
    k.run("track.set", Value::object({{"track", score["track"]}, {"mute", true}}));
    const auto before = k.app->head().version;
    auto made =
        k.run("music.instrument",
              Value::object({{"item", score["item"]}, {"target", "track"}, {"copy_notes", true}}));
    CHECK(k.app->head().version == before + 1);
    CHECK(made["mapped_keys"] == Value(json::Array{36, 38, 40}));
    const auto recording =
        requireValue(audio::readAudio(fs::path(made["properties"]["material"].asString())))
            .channels.at(0);

    auto patch = k.run("fx.patch.get", Value::object({{"fx", made["fx"]}}))["patch"]["params"];
    CHECK(patch["output_gain"].asDouble() == doctest::Approx(.6));
    CHECK(patch["voice_limit"].asDouble() == 16);
    CHECK(patch["key_dynamics"] == "level");
    CHECK(patch["articulation"].asDouble() == doctest::Approx(.7));
    const auto item = Value::object({{"item", made["item"]}});
    auto notes = k.run("midi.notes", item)["notes"];
    REQUIRE(notes.size() == 3);
    const int pitches[] = {36, 38, 40}, velocities[] = {127, 32, 127};
    for (int i = 0; i < 3; ++i) {
        CHECK(notes.at(i).find("pitch")->asInt() == pitches[i]);
        CHECK(notes.at(i).find("velocity")->asInt() == velocities[i]);
        CHECK(notes.at(i).find("start")->asDouble() == doctest::Approx(.25 + .5 * i));
        CHECK(notes.at(i).find("length")->asDouble() == doctest::Approx(.1));
    }

    // The score and its copy both follow the recording. Only the middle level
    // differs, by the rounding of .15/.6 to a key velocity.
    const double full = .6 * .7, soft = full * 32 / 127;
    const auto played = k.mix("kit");
    checkHit(written, 6000, 18000, recording, 960, full);
    checkHit(written, 18000, 30000, recording, 13440, .15 * .7 * .8);
    checkHit(written, 30000, 48000, recording, 25440, full * .5);
    const auto outerHits = [&](const std::vector<std::vector<float>>& mix) {
        checkHit(mix, 6000, 18000, recording, 960, full);
        checkHit(mix, 30000, 48000, recording, 25440, full * .5);
    };
    outerHits(played);
    checkHit(played, 18000, 30000, recording, 13440, soft * .8);

    SUBCASE("the device callback and the offline mix are identical") {
        REQUIRE(k.app->startEngine(k.backend, {.sampleRate = 48000, .blockSize = 128},
                                   {.anticipative = false}));
        k.run("transport.play");
        k.backend.run(420);
        const auto latency = k.app->engine()->outputLatency();
        k.app->stopEngine();
        for (int c = 0; c < 2; ++c) {
            const auto& live = k.backend.capture().channels[c];
            REQUIRE(live.size() >= latency + 48000);
            CHECK(std::equal(played[c].begin(), played[c].begin() + 48000, live.begin() + latency));
        }
    }
    SUBCASE("moving a note picks another pad and an unmapped key is silent") {
        const auto move = [&](int semitones) {
            auto op = Value::object(
                {{"op", "move"}, {"notes", json::Array{1}}, {"semitones", semitones}});
            k.run("midi.edit",
                  Value::object({{"item", made["item"]}, {"ops", json::Array{std::move(op)}}}));
        };
        move(2);  // D2 to E2, with E2's slice and trim and the note's own velocity
        auto moved = k.mix("another_pad");
        outerHits(moved);
        checkHit(moved, 18000, 30000, recording, 25440, soft * .5);
        move(-1);  // E flat 2 has no pad
        auto gap = k.mix("no_pad");
        outerHits(gap);
        for (const auto& channel : gap) CHECK(loudest(channel, 15602, 30000) < 1e-6);
        k.run("history.undo");
        CHECK(k.mix("undo_gap") == moved);
        k.run("history.undo");
        CHECK(k.mix("undo_move") == played);
        k.run("history.undo");  // the instrument, its channel and its notes
        CHECK(k.app->head().items.size() == 2);
        CHECK(k.app->head().fx.empty());
        CHECK(fs::is_regular_file(made["path"].asString()));
        for (const auto& channel : k.mix("undo_all")) CHECK(loudest(channel, 0, 48000) == 0);
    }
}

TEST_CASE("music instruments: sparse maps report their keys and every mapped key is checked") {
    Keys k(false);
    const auto input = recordSlices(k);
    const auto make = [&](const std::string& signal, const char* target = "source") {
        return k.call("music.instrument",
                      Value::object({{"source", "instrument('Kit', " + signal + ")"},
                                     {"input", input},
                                     {"target", target}}));
    };
    auto sparse = requireValue(make("sample(by_key({[40]=.53,C2=.02,[38]=.28})+t)*oneshot(.2)"));
    CHECK(sparse["mapped_keys"] == Value(json::Array{36, 38, 40}));
    // With a fallback every key can sound, so there is nothing to restrict.
    auto dense = requireValue(make("sample(by_key({C2=.02,[38]=.28},.53)+t)*oneshot(.2)"));
    CHECK(dense.find("mapped_keys") == nullptr);
    // A key missing from either sparse map cannot sound. A fallback adds no limit.
    auto both = requireValue(
        make("sample(by_key({C2=.02,[38]=.28,[40]=.53})+t)*by_key({[38]=1,[40]=.5,[43]=1})"
             "*by_key({[38]=.9},1)*oneshot(.2)"));
    CHECK(both["mapped_keys"] == Value(json::Array{38, 40}));

    // Only the middle key divides by zero. A probe of A4 or the outer pads misses it.
    const auto before = k.app->head().version;
    for (const char* target : {"source", "library", "track"}) {
        CAPTURE(target);
        CHECK(requireError(make("sine(pitch)/by_key({[36]=1,[38]=0,[40]=1})*oneshot(.2)", target))
                  .code == "music.signal");
    }
    CHECK(k.app->head().version == before);
    CHECK_FALSE(fs::exists(k.app->scriptDir()));
    auto good =
        requireValue(make("sine(pitch)/by_key({[36]=1,[38]=2,[40]=1})*oneshot(.2)", "library"));
    CHECK(fs::is_regular_file(good["path"].asString()));
}

TEST_CASE("music instruments: notes with a sample offset stay in the score") {
    Keys k;
    const auto input = recordSlices(k);
    const std::string voices = R"lua(
        local kit = instrument("Kit", sample(offset+t)*oneshot(.2))
        local other = instrument("Other", sample(offset+t)*oneshot(.1))
    )lua";
    const auto shifted = voices + "play(kit, .25, 60, .1, {gain=.6, offset=.28})";
    const auto plain = voices + R"lua(
        play(kit, .25, 60, .1, {gain=.6, offset=0})
        play(other, 1.25, 60, .1, {gain=.6, offset=.53})
    )lua";
    auto args = Value::object({{"source", shifted},
                               {"input", input},
                               {"instrument", "Kit"},
                               {"length", 2},
                               {"target", "track"},
                               {"copy_notes", true}});
    const auto before = k.app->head().version;
    CHECK(requireError(k.call("music.instrument", args)).code == "music.offset");
    CHECK(k.app->head().version == before);
    CHECK(k.app->head().items.size() == 1);
    CHECK(k.app->head().fx.empty());
    CHECK_FALSE(fs::exists(k.app->scriptDir()));

    // Without its notes the voice exports, and the phrase's offset is not in it.
    args["copy_notes"] = false;
    args["target"] = "source";
    auto exported = k.run("music.instrument", args);
    args["source"] = plain;
    CHECK(k.run("music.instrument", args) == exported);

    args["target"] = "library";
    auto library = k.run("music.instrument", args);
    const auto recording =
        requireValue(audio::readAudio(fs::path(library["properties"]["material"].asString())))
            .channels.at(0);
    auto score = k.run(
        "music.write",
        Value::object({{"source", shifted}, {"input", input}, {"length", 2}, {"new_track", true}}));
    checkHit(k.mix("offset_score"), 6000, 48000, recording, 13440, .6);
    k.run("track.set", Value::object({{"track", score["track"]}, {"mute", true}}));

    if (!fs::exists(kPlayer)) return;
    // Another voice's offset does not stop this one, which plays from zero.
    args["target"] = "track";
    args["copy_notes"] = true;
    auto made = k.run("music.instrument", args);
    CHECK(made["notes"].asInt() == 1);
    CHECK(made.find("mapped_keys") == nullptr);
    checkHit(k.mix("offset_zero"), 6000, 48000, recording, 0, .6);
}

TEST_CASE("music instruments: the placement and ring of each key are in the patch") {
    const auto source = R"(
        local side = by_key({C2=-1,E2=1})
        local gate = oneshot(by_key({C2=.14,E2=.22}))
        local sound = stereo(sine(220),sine(330)) * gate
        local pads = instrument("Sides",pan(sound,side))
        play(pads, .25, 36, .04, .9)
        play(pads, 1, 40, .04, .9)
    )";
    const bool installed = fs::exists(kPlayer);
    Keys k(installed);
    auto args = Value::object({{"source", source},
                               {"length", 2},
                               {"target", installed ? "track" : "source"},
                               {"copy_notes", installed}});
    const auto result = k.run("music.instrument", args);
    if (!installed) {
        MESSAGE("Compiled the stereo voice without a Script Player");
        return;
    }
    auto sound = k.mix("sides");
    REQUIRE(sound.size() == 2);
    CHECK(loudest(sound.at(0), 8000, 12000) > 1.26);
    CHECK(loudest(sound.at(0), 13000, 48000) < 1e-6);
    CHECK(loudest(sound.at(1), 0, 24000) < 1e-6);
    CHECK(loudest(sound.at(1), 32000, 34000) > 1.26);
    CHECK(loudest(sound.at(1), 35000, 48000) < 1e-6);
    if (auto* warnings = result.find("warnings")) CHECK(warnings->size() == 0);
    k.run("track.set", Value::object({{"track", *result.find("track")}, {"mute", true}}));
    k.run("music.write", Value::object({{"source", source}, {"length", 2}, {"new_track", true}}));
    const auto bounced = k.mix("sides_bounced");
    for (int channel = 0; channel < 2; ++channel) {
        // Compare the body, away from the two different final-sample fades.
        double error = 0;
        const int first = channel ? 24000 : 6000;
        const int last = first + (channel ? 10400 : 6600);
        for (int i = first; i < last; ++i)
            error =
                std::max(error, std::abs(double(bounced[channel][i]) - double(sound[channel][i])));
        CHECK(error < 1e-4);
    }
}

TEST_CASE("music instruments: export a kit, then play the same keys in a clean studio") {
    if (!fs::exists(kPlayer)) {
        MESSAGE("no Script Player in this configuration");
        return;
    }
    ProcessTempDir folder{"supple-music-travel-"};
    const auto path = folder.path / "carry.instrument";
    const auto play = [](Keys& k, const Value& track) {
        k.run("music.write",
              Value::object({{"track", track},
                             {"source", "note(.25,36,.1) note(.75,38,.1) note(1.25,40,.1)"}}));
    };
    Value file;
    std::string original;
    std::vector<std::vector<float>> reference;
    {
        Keys first;
        const auto input = recordSlices(first);
        auto args = Value::object({{"input", input}, {"source", kKit}, {"target", "track"}});
        auto made = first.run("music.instrument", args);
        original = made["properties"]["material"].asString();
        play(first, made["track"]);
        reference = first.mix("original");
        REQUIRE(loudest(reference[0], 6000, 12000) > .01);
        args["target"] = "file";
        args["path"] = path.string();
        file = first.run("music.instrument", args);
        CHECK(file["plugin"] == made["plugin"]);
    }
    REQUIRE_FALSE(fs::exists(original));
    Keys second(true, "supple-music-second-studio-");
    auto args = Value::object(
        {{"voice_file", path.string()}, {"voice_hash", file["voice_hash"]}, {"target", "track"}});
    const auto before = second.app->head().version;
    auto made = second.run("music.instrument", args);
    CHECK(second.app->head().version == before + 1);
    REQUIRE(fs::remove(path));
    const auto material = made["properties"]["material"].asString();
    CHECK(material != original);
    CHECK(made["plugin"] == file["plugin"]);
    CHECK(made["mapped_keys"] == Value(json::Array{36, 38, 40}));
    CHECK(second.app->head().items.empty());
    play(second, made["track"]);
    CHECK(second.mix("arrived") == reference);
    auto project = Value::object({{"path", (second.dir.path / "unpacked.json").string()}});
    second.run("project.save", project);
    second.run("project.open", project);
    CHECK(second.mix("restored") == reference);
    SUBCASE("the real-time executor uses the installed copy too") {
        REQUIRE(second.app->startEngine(second.backend, {.sampleRate = 48000, .blockSize = 128},
                                        {.anticipative = false}));
        second.run("transport.play");
        second.backend.run(420);
        const auto latency = second.app->engine()->outputLatency();
        second.app->stopEngine();
        for (int c = 0; c < 2; ++c) {
            const auto& live = second.backend.capture().channels[c];
            REQUIRE(live.size() >= latency + 48000);
            CHECK(std::equal(reference[c].begin(), reference[c].begin() + 48000,
                             live.begin() + latency));
        }
    }
    SUBCASE("a missing installed sample is not silently replaced with another") {
        REQUIRE(fs::remove(material));
        second.run("project.open", project);
        auto result = second.run("render.mix", Value::object({{"name", "lost"}, {"end_beat", 2}}));
        const auto lost = requireValue(audio::readAudio(fs::path(result["path"].asString())));
        CHECK(loudest(lost.channels[0], 0, 48000) == 0.);
        INFO(json::writeCompact(result));
        CHECK(result.find("warnings"));
    }
}

// The largest difference on either side between `a` from frame `at` and `b` from 0.
double furthest(const std::vector<std::vector<float>>& a, size_t at,
                const std::vector<std::vector<float>>& b, size_t frames) {
    REQUIRE(a.size() == 2);
    REQUIRE(b.size() == 2);
    double error = 0;
    for (size_t c = 0; c < 2; ++c) {
        REQUIRE(at + frames <= a[c].size());
        REQUIRE(frames <= b[c].size());
        for (size_t i = 0; i < frames; ++i)
            error = std::max(
                error, std::abs(static_cast<double>(a[c][at + i]) - static_cast<double>(b[c][i])));
    }
    return error;
}

TEST_CASE("music instruments: authored key settings sound alike in a preview and on a track") {
    if (!fs::exists(kPlayer)) {
        MESSAGE("no Script Player in this configuration");
        return;
    }
    // Velocity is squared in the graph, so level, articulation and both each give
    // a different loudness. A4 and the 660 Hz slice both reach their exact crest.
    constexpr double gain = .35, fixed = .7, strike = 64. / 127;
    std::string signal = "sine(pitch)*velocity*velocity", settings;
    std::string dynamics;
    double loudness = gain * strike;
    bool sampler = false;
    SUBCASE("level") {
        dynamics = "level";
        loudness *= fixed * fixed;
    }
    SUBCASE("both") {
        dynamics = "both";
        loudness *= strike * strike;
    }
    SUBCASE("articulation, with a recording") {
        dynamics = "articulation";
        signal = "sample(.28+t)*velocity*velocity";
        sampler = true;
        loudness = gain * strike * strike * .5;
    }
    SUBCASE("a voice that never reads velocity") { signal = "sine(pitch)"; }
    if (!dynamics.empty()) settings = ", dynamics='" + dynamics + "', articulation=.7";
    CAPTURE(dynamics);

    Keys k;
    auto args =
        Value::object({{"source", "instrument('Struck', " + signal +
                                      "*adsr(0,0,1,.04), {gain=.35, voices=12" + settings + "})"}});
    if (sampler) args["input"] = recordSlices(k);
    auto press = args;
    press["key"] = 69;
    press["velocity"] = strike;
    press["hold"] = .1;
    press["preview"] = false;
    press["include_audio"] = false;
    auto keys = k.run("music.check", args)["instrument_keyboard"]["Struck"];
    CHECK(keys["gain"].asDouble() == doctest::Approx(gain));
    CHECK(keys["voices"] == 12);
    CHECK(keys["dynamics"] == (dynamics.empty() ? "both" : dynamics));
    auto pathArgs = args;
    pathArgs["key"] = 69;
    pathArgs["velocity"] = strike;
    pathArgs["hold"] = .1;
    auto path = k.run("music.trace", pathArgs);
    CHECK(path["keyboard"] == keys);
    CHECK(path["peak"].asDouble() == doctest::Approx(loudness).epsilon(1e-4));
    auto report = k.run("music.preview", press);
    CHECK(report["keyboard"] == keys);
    const auto preview =
        requireValue(audio::readAudio(fs::path(report["path"].asString()))).channels;
    args["target"] = "track";
    auto made = k.run("music.instrument", args);
    auto patch = k.run("fx.patch.get", Value::object({{"fx", made["fx"]}}))["patch"]["params"];
    CHECK(made["keyboard"] == keys);
    CHECK(patch["output_gain"].asDouble() == doctest::Approx(gain));
    CHECK(patch["voice_limit"].asDouble() == 12);
    if (dynamics.empty()) {
        CHECK(patch.find("key_dynamics") == nullptr);
        CHECK(patch.find("articulation") == nullptr);
    } else {
        CHECK(patch["key_dynamics"] == dynamics);
        CHECK(patch["articulation"].asDouble() == doctest::Approx(fixed));
    }
    k.run("music.write",
          Value::object({{"track", made["track"]}, {"source", "note(.25,69,.2,64)"}}));
    const auto played = k.mix("struck");

    // .1 s held and .04 s of release. The two end tapers differ by a sample.
    constexpr size_t at = 6000, held = 4800, length = held + 1920;
    REQUIRE(preview.size() == 2);
    REQUIRE(preview[0].size() == length);
    CHECK(loudest(preview[0], 0, held) == doctest::Approx(loudness).epsilon(1e-4));
    CHECK(furthest(played, at, preview, length - kTaper - 2) < 1e-5);
    for (const auto& channel : played) {
        CHECK(loudest(channel, 0, at) == 0);
        CHECK(loudest(channel, at + length + 2, 48000) < 1e-6);
    }
}

}  // namespace
