// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>
#include <supple/audio/audio_file.h>
#include <supple/base/files.h>
#include <supple/base/sha256.h>
#include <supple/test/result.h>
#include <algorithm>
#include <cmath>
#include "music_jobs.h"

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
    explicit Keys(bool usePlayer = true, const std::string& prefix = "supple-music-instrument-",
                  AppOptions opts = {})
        : dir(prefix) {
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

TEST_CASE("music travel: a sampler turns back through its loop on both the page and the keys") {
    if (!fs::exists(kPlayer)) return;
    Keys k;
    auto sound =
        k.run("music.write", Value::object({{"source", "emit(sine(105) + .2*sine(233),0,1,.6)"},
                                            {"length", 1},
                                            {"new_track", true}}));
    k.run("track.set", Value::object({{"track", sound["track"]}, {"mute", true}}));
    // The left channel repeatedly crosses a cut in both directions. On the
    // right, amplify a one-bit difference before conversion to float: tiny
    // negative phases must stay just below one in the generated player too.
    const auto source = R"lua(
local phase = travel(sine(2)*16)
local tape = sample(.1+.08*wrap(phase),1)
local edge = (1-wrap(-1e-20*(t+1)))*2^53
local key = instrument("Shuttle",stereo(tape,edge))
play(key,0,69,2,.5)
)lua";
    auto args = Value::object({{"source", source}, {"length", 2}, {"input", sound["item"]}});
    auto listen = args;
    listen["preview"] = false;
    listen["include_audio"] = false;
    auto heard = k.run("music.preview", listen);
    auto written = requireValue(audio::readAudio(heard["path"].asString())).channels;
    args["target"] = "track";
    args["copy_notes"] = true;
    k.run("music.instrument", args);
    auto played =
        requireValue(k.app->renderSession(k.app->head(), {.endSeconds = 1})).audio.channels;
    REQUIRE(played.size() == 2);
    REQUIRE(written.size() == 2);
    for (std::size_t ch : {0u, 1u}) {
        REQUIRE(played[ch].size() >= 48000);
        REQUIRE(written[ch].size() >= 48000);
        double error = 0, peak = 0;
        for (std::size_t i = 0; i < 48000 - 128; ++i) {
            peak = std::max(peak, std::abs(double(played[ch][i])));
            error = std::max(error, std::abs(double(played[ch][i]) - double(written[ch][i])));
        }
        CAPTURE(ch);
        CHECK(peak > .1);
        CHECK(error < 1.e-5);
    }
    CHECK(played[1][24000] == .5f);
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
        CHECK(patch["properties"]["material"] == made["sample_input"]);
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

TEST_CASE("music instruments: an adjusted instance becomes a file with its current sound") {
    if (!fs::exists(kPlayer)) {
        MESSAGE("no Script Player in this configuration");
        return;
    }
    bool sampler = false, copied = false;
    SUBCASE("synth") {}
    SUBCASE("sampler") { sampler = true; }
    SUBCASE("sampler whose levels came from copied notes") { sampler = copied = true; }
    CAPTURE(sampler);
    CAPTURE(copied);
    const std::string signal =
        sampler ? "sample(shape+t*pitch/440)*velocity" : "sine(pitch)*decay(shape)*velocity";
    const auto source = "local shape=knob('Shape',.1,.05,.5)\nlocal v=instrument('Carry'," +
                        signal +
                        "*adsr(.002,.04,.6,.05),"
                        "{gain=.35,voices=12,dynamics='both',articulation=.7})\n"
                        "play(v,.25,69,.2,{gain=.4,velocity=.6})";
    // Three overlapping keys at different strengths, so a limit of two is heard.
    const auto play = [](Keys& k, const Value& track) {
        k.run("music.write",
              Value::object(
                  {{"track", track},
                   {"source", "note(.25,60,.8,80) note(.5,69,.8,110) note(.75,64,.8,50)"}}));
    };
    const auto params = [](Keys& k, const Value& fx) {
        return k.run("fx.patch.get", Value::object({{"fx", fx}}))["patch"]["params"];
    };

    ProcessTempDir folder{"supple-music-adjusted-"};
    const auto path = folder.path / "adjusted.instrument";
    Value adjusted;
    std::string recording;
    std::vector<std::vector<float>> reference;
    {
        Keys donor;
        auto args =
            Value::object({{"source", source}, {"target", "track"}, {"copy_notes", copied}});
        std::string input;
        if (sampler) args["input"] = input = recordSlices(donor);
        auto made = donor.run("music.instrument", args);
        if (sampler) {
            recording = made["properties"]["material"].asString();
            REQUIRE(fs::is_regular_file(recording));
            // Only the installed WAV is left to supply the file's recording.
            donor.run("item.remove", Value::object({{"item", input}}));
        }
        if (copied) donor.run("item.remove", Value::object({{"item", made["item"]}}));
        play(donor, made["track"]);
        const auto authored = donor.mix("authored");

        auto set = Value::object({{"fx", made["fx"]}, {"values", Value::object({{"shape", .28}})}});
        if (!copied) {
            set["values"]["output_gain"] = .5;
            auto rest = Value::object(
                {{"voice_limit", 2}, {"key_dynamics", "level"}, {"articulation", .45}});
            donor.run("fx.patch.merge",
                      Value::object({{"fx", made["fx"]},
                                     {"patch", Value::object({{"params", std::move(rest)}})}}));
        }
        donor.run("fx.param.set", set);
        adjusted = params(donor, made["fx"]);
        CHECK(adjusted["shape"].asDouble() == doctest::Approx(.28));
        // Copying chose its own levels, which are the instance's current ones.
        CHECK(adjusted["output_gain"].asDouble() == doctest::Approx(copied ? .4 : .5));
        CHECK(adjusted["voice_limit"].asDouble() == (copied ? 12 : 2));
        CHECK(adjusted["key_dynamics"] == "level");
        CHECK(adjusted["articulation"].asDouble() == doctest::Approx(copied ? .6 : .45));
        reference = donor.mix("adjusted");
        REQUIRE(reference.size() == 2);
        REQUIRE(loudest(reference[0], 6000, 48000) > .01);
        REQUIRE(furthest(authored, 0, reference, 48000) > .01);

        const auto before = donor.app->head().version;
        donor.run("music.instrument",
                  Value::object({{"fx", made["fx"]}, {"target", "file"}, {"path", path.string()}}));
        CHECK(donor.app->head().version == before);
        REQUIRE(fs::is_regular_file(path));
    }
    if (sampler) REQUIRE_FALSE(fs::exists(recording));

    Keys clean(true, "supple-music-adjusted-studio-");
    auto made = clean.run("music.instrument",
                          Value::object({{"voice_file", path.string()}, {"target", "track"}}));
    const auto arrived = params(clean, made["fx"]);
    for (const auto& expected : adjusted.asObject()) {
        CAPTURE(expected.key);
        const auto* value = arrived.find(expected.key);
        REQUIRE(value);
        if (expected.value.isNumber())
            CHECK(value->asDouble() == doctest::Approx(expected.value.asDouble()));
        else
            CHECK(*value == expected.value);
    }
    play(clean, made["track"]);
    CHECK(furthest(clean.mix("arrived"), 0, reference, 48000) < 1e-5);
}

TEST_CASE("music instruments: reopening a channel only reveals that voice and its sound") {
    if (!fs::exists(kPlayer)) return;
    Keys k;
    auto install = k.keys();
    install["copy_notes"] = false;
    install["source"] = kKeys + "-- my personal notes\nlocal x=control('Bells',1,0,100)";
    auto a = k.run("music.instrument", install);
    REQUIRE(a["editable"] == true);
    auto b = k.run("music.instrument", install);
    CHECK(a["plugin"] == b["plugin"]);
    CHECK(a["fx"] != b["fx"]);
    const auto before = k.app->head().version;
    auto source = Value::object({{"fx", a["fx"]}, {"include_source", true}});
    auto check = k.run("music.check", source);
    const auto text = check["source"].asString();
    CHECK(text.find("Glass") != text.npos);
    CHECK(text.find("my personal") == text.npos);
    CHECK(text.find("Bells") == text.npos);
    CHECK(text.find("Hiss") == text.npos);
    CHECK(text.find("play(") == text.npos);
    CHECK(check["events"] == 0);
    CHECK_FALSE(check.find("voice_hash"));
    REQUIRE(check["fx_hash"].asString().starts_with("sha256:"));
    auto locked = Value::object({{"fx", a["fx"]}, {"fx_hash", check["fx_hash"]}});
    auto peek = locked;
    peek["key"] = 58;
    CHECK(k.run("music.trace", peek)["fx_hash"] == check["fx_hash"]);
    peek["preview"] = false;
    peek["include_audio"] = false;
    CHECK(k.run("music.preview", peek)["fx_hash"] == check["fx_hash"]);
    CHECK(k.run("music.instrument", locked)["plugin"] == a["plugin"]);
    CHECK(k.app->head().version == before);
    k.run("fx.param.set",
          Value::object({{"fx", a["fx"]}, {"values", Value::object({{"ring", .38}})}}));
    auto edited = k.run("music.check", source);
    CHECK(edited["source"] != check["source"]);
    CHECK(edited["fx_hash"] != check["fx_hash"]);
    source["fx"] = b["fx"];
    CHECK(k.run("music.check", source)["source"] == check["source"]);
    const auto changed = k.app->head().version;
    for (auto action :
         {"music.check", "music.trace", "music.preview", "music.instrument", "music.write"}) {
        CAPTURE(action);
        auto args = locked;
        if (std::string_view(action) == "music.preview" ||
            std::string_view(action) == "music.trace")
            args["key"] = 69;
        if (std::string_view(action) == "music.write") args["new_track"] = true;
        const auto error = requireError(k.call(action, args));
        CHECK(error.code == "music.stale");
        CHECK(error.path == "/args/fx_hash");
    }
    CHECK(k.app->head().version == changed);
    // Save/open after patching and use the same independent voice again.
    auto project = Value::object({{"path", (k.dir.path / "glass.json").string()}});
    k.run("project.save", project);
    k.run("project.open", project);
    source["fx"] = a["fx"];
    auto again = k.run("music.check", source);
    CHECK(again["fx_hash"] == edited["fx_hash"]);
    CHECK(again["source"] == edited["source"]);
    auto phrase = Value::object({{"fx", a["fx"]},
                                 {"fx_hash", again["fx_hash"]},
                                 {"source", again["source"].asString() + "\nplay(voice,0,60,.5)"},
                                 {"new_track", true}});
    auto wrote = k.run("music.write", phrase);
    CHECK(wrote["fx_hash"] == again["fx_hash"]);
    CHECK(k.run("music.get", Value::object({{"item", wrote["item"]}}))["recipe"]["source"] ==
          phrase["source"]);
}

TEST_CASE("music instruments: a sampler can supply a recording and a score without the donor") {
    if (!fs::exists(kPlayer)) return;
    Keys k;
    const auto recorded = recordSlices(k);
    auto made = k.run("music.instrument",
                      Value::object({{"source", kKit}, {"input", recorded}, {"target", "track"}}));
    k.run("item.remove", Value::object({{"item", recorded}}));
    const fs::path sample = made["properties"]["material"].asString();
    auto args = Value::object({{"fx", made["fx"]}, {"include_source", true}});
    auto info = k.run("music.check", args);
    CHECK(info["input"]["hash"] == requireValue(sha256File(sample)));
    args.asObject().erase("include_source");
    args["new_track"] = true;
    args["source"] = info["source"].asString() + "\nplay(voice,0,36,.5)";
    auto item = k.run("music.write", args);
    const auto take = Value::object({{"item", item["item"]}});
    auto before = k.run("music.get", take)["recipe"];
    CHECK(before["input"]["hash"] == info["input"]["hash"]);
    k.run("fx.remove", Value::object({{"fx", made["fx"]}}));
    REQUIRE(fs::remove(sample));
    k.run("music.write", take);
    CHECK(k.run("music.get", take)["recipe"]["output_hash"] == before["output_hash"]);
}

TEST_CASE("music instruments: refuse another script or a relinked library recording") {
    if (!fs::exists(kPlayer)) return;
    Keys k;
    const auto input = recordSlices(k);
    auto install = Value::object({{"source", kKit}, {"input", input}, {"target", "track"}});
    auto made = k.run("music.instrument", install);
    const fs::path script = made["path"].asString();
    const auto origin = script.parent_path() / "voice.lua";
    const fs::path sample = made["properties"]["material"].asString();
    const auto destination = k.dir.path / "kit.instrument";
    auto args =
        Value::object({{"fx", made["fx"]}, {"target", "file"}, {"path", destination.string()}});
    SUBCASE("missing origin") { REQUIRE(fs::remove(origin)); }
    SUBCASE("different script") { REQUIRE(writeFileAtomic(script, "// a change")); }
    SUBCASE("another voice") {
        const auto other = "instrument('Kit',sample(t)*oneshot(.1))";
        REQUIRE(writeFileAtomic(origin, other));
        install["target"] = "library";
        auto saved = k.run("music.instrument", install);
        CHECK(saved["editable"] == false);
        CHECK(saved.find("warnings"));
        CHECK(requireValue(readTextFile(origin)) == other);
    }
    SUBCASE("unknown sample") { REQUIRE(writeFileAtomic(sample, "expired")); }
    SUBCASE("missing sample") { REQUIRE(fs::remove(sample)); }
    SUBCASE("symlink to the same bytes") {
        fs::path copy = k.dir.path / "elsewhere.wav";
        fs::rename(sample, copy);
        std::error_code ec;
        fs::create_symlink(copy, sample, ec);
        if (ec) {
            MESSAGE("cannot create symlinks here");
            return;
        }
    }
    SUBCASE("a working patch points to a recording elsewhere") {
        auto outside = k.dir.path / sample.filename();
        fs::copy_file(sample, outside);
        k.run("fx.patch.merge",
              Value::object(
                  {{"fx", made["fx"]},
                   {"patch", Value::object({{"properties",
                                             Value::object({{"material", outside.string()}})}})}}));
    }
    const auto before = k.app->head().version;
    auto error = requireError(k.call("music.instrument", args));
    CHECK(error.path == "/args/fx");
    CHECK_FALSE(error.hint.empty());
    CHECK(k.app->head().version == before);
    CHECK_FALSE(fs::exists(destination));
}

TEST_CASE("music instruments: an edit before job publication leaves no stale instrument file") {
    if (!fs::exists(kPlayer)) return;
    music_fixture::PendingJobs queued;
    Keys k(true, "supple-music-stale-", queued.options());
    music_fixture::PendingJobs::Hold hold{queued};
    auto made = k.run("music.instrument", k.keys());
    auto path = k.dir.path / "mine.instrument";
    auto args = Value::object(
        {{"fx", made["fx"]}, {"target", "file"}, {"path", path.string()}, {"job", true}});
    auto job = k.run("music.instrument", args);
    hold.finish();
    k.run("fx.param.set",
          Value::object({{"fx", made["fx"]}, {"values", Value::object({{"ring", .33}})}}));
    k.bus->flushJobEvents();
    auto state = requireValue(k.bus->jobs().status(job["job"].asString()));
    INFO(json::writeCompact(state));
    CHECK(state["status"] == "failed");
    CHECK(state["error"]["code"] == "music.stale");
    CHECK_FALSE(fs::exists(path));
}
TEST_CASE("music instruments: capture what is in the plug-in before the model consumes it") {
    if (!fs::exists(kPlayer)) return;
    music_fixture::PendingJobs queued;
    Keys k(true, "supple-music-in-flight-", queued.options());
    music_fixture::PendingJobs::Hold hold{queued};
    auto a = k.run("music.instrument", k.keys());
    auto source = Value::object({{"fx", a["fx"]}, {"include_source", true}});
    const auto id = *model::Id::parse(a["fx"].asString());
    const auto before = k.app->head().version;
    auto original = k.run("music.check", source);
    REQUIRE(k.app->startEngine(k.backend, {.sampleRate = 48000, .blockSize = 128},
                               {.anticipative = false}));
    auto* instance = k.app->instanceOf(id);
    REQUIRE(instance);
    auto patch = requireValue(json::parse(requireValue(instance->getPatch(false))));
    patch["params"]["ring"] = .68;
    REQUIRE(instance->setPatch(json::writeCompact(patch), CLAP_SUPPLE_SET_REPLACE));
    auto live = k.run("music.check", source);
    CHECK(live["fx_hash"] != original["fx_hash"]);
    REQUIRE(live["controls"].size() == 1);
    CHECK(live["controls"].at(0).find("initial")->asDouble() == doctest::Approx(.68));
    auto destination = k.dir.path / "sounding.instrument";
    auto send = Value::object({{"fx", a["fx"]},
                               {"fx_hash", live["fx_hash"]},
                               {"target", "file"},
                               {"path", destination.string()}});
    k.run("music.instrument", send);
    auto copy =
        k.run("music.check",
              Value::object({{"voice_file", destination.string()}, {"include_source", true}}));
    CHECK(copy["source"] == live["source"]);
    auto late = k.dir.path / "late.instrument";
    send["path"] = late.string();
    send["job"] = true;
    auto job = k.run("music.instrument", send);
    hold.finish();
    patch["params"]["ring"] = .35;
    REQUIRE(instance->setPatch(json::writeCompact(patch), CLAP_SUPPLE_SET_REPLACE));
    k.bus->flushJobEvents();
    auto state = requireValue(k.bus->jobs().status(job["job"].asString()));
    CHECK(state["status"] == "failed");
    CHECK(state["error"]["code"] == "music.stale");
    CHECK_FALSE(fs::exists(late));
    CHECK(k.app->head().version == before);
    k.app->stopEngine();
}
TEST_CASE("music instruments: a live noise or drift seed travels with this voice alone") {
    if (!fs::exists(kPlayer)) return;
    Keys k;
    auto install = Value::object({{"source",
                                   "local v=instrument('Sea',noise()*decay(.2)+drift(70)*.04)\n"
                                   "instrument('Floor',sine(70)*decay(.3))\nplay(v,0,60,1)"},
                                  {"instrument", "Sea"},
                                  {"seed", 1977},
                                  {"target", "track"}});
    const auto path = k.dir.path / "sea.instrument";
    auto made = k.run("music.instrument", install);
    REQUIRE(made["editable"] == true);
    auto used = Value::object({{"fx", made["fx"]}});
    auto restored = k.run("music.check", used);
    CHECK(restored["seed"] == 1977);
    CHECK(k.run("music.instrument", used)["plugin"] == made["plugin"]);
    auto oneKey = [&](Value args) {
        args["preview"] = false;
        args["include_audio"] = false;
        args["key"] = 57;
        return requireValue(sha256File(k.run("music.preview", args)["path"].asString()));
    };
    install.asObject().erase("target");
    const auto expected = oneKey(install);
    CHECK(oneKey(used) == expected);
    used["target"] = "file";
    used["path"] = path.string();
    k.run("music.instrument", used);
    auto unpack = Value::object({{"voice_file", path.string()}});
    CHECK(oneKey(unpack) == expected);
    unpack["target"] = "track";
    auto other = k.run("music.instrument", unpack);
    CHECK(other["editable"] == true);
    CHECK(other["plugin"] == made["plugin"]);
    CHECK(oneKey(Value::object({{"fx", other["fx"]}})) == expected);
    install["instrument"] = "Floor";
    install["target"] = "library";
    auto floor = k.run("music.instrument", install);
    install["seed"] = 0;
    auto reused = k.run("music.instrument", install);
    CHECK(reused["plugin"] == floor["plugin"]);
    CHECK(reused["editable"] == true);
}

TEST_CASE("music instruments: don't turn internal modulation into a fixed setting") {
    if (!fs::exists(kPlayer)) return;
    Keys k;
    auto made = k.run("music.instrument", k.keys());
    auto route = Value::object({{"velocity>ring", Value::object({{"amount", .4}})}});
    k.run("fx.patch.merge",
          Value::object({{"fx", made["fx"]}, {"patch", Value::object({{"routes", route}})}}));
    const auto path = k.dir.path / "glass.instrument";
    auto before = k.app->head().version;
    auto error = requireError(
        k.call("music.instrument",
               Value::object({{"fx", made["fx"]}, {"target", "file"}, {"path", path.string()}})));
    CHECK(error.code == "music.instrument");
    CHECK(error.message.find("routes") != error.message.npos);
    CHECK_FALSE(fs::exists(path));
    CHECK(k.app->head().version == before);
}

TEST_CASE("music instruments: an automated knob opens at its base throughout playback") {
    if (!fs::exists(kPlayer)) return;
    Keys k;
    auto install = k.keys();
    install["copy_notes"] = false;
    auto made = k.run("music.instrument", install);
    const auto id = *model::Id::parse(made["fx"].asString());
    double base = .25;
    SUBCASE("starting patch is implicit") {}
    SUBCASE("the player set a base value") {
        base = .12;
        k.run("fx.param.set",
              Value::object({{"fx", made["fx"]}, {"values", Value::object({{"ring", base}})}}));
    }
    k.run("music.write", Value::object({{"track", made["track"]}, {"source", "note(0,65,3)"}}));
    auto points = json::Array{Value::object({{"beat", 0}, {"value", .4}}),
                              Value::object({{"beat", 2}, {"value", .78}})};
    k.run("env.add",
          Value::object({{"fx", made["fx"]}, {"param", "Ring"}, {"points", std::move(points)}}));
    auto source = Value::object({{"fx", made["fx"]}, {"include_source", true}});
    REQUIRE(k.app->startEngine(k.backend, {.sampleRate = 48000, .blockSize = 128},
                               {.anticipative = false}));
    auto* instance = k.app->instanceOf(id);
    REQUIRE(instance);
    auto before = k.run("music.check", source);
    CHECK(before.find("warnings"));
    source["fx_hash"] = before["fx_hash"];
    k.run("transport.play");
    for (int i = 0; i < 3; ++i) {
        k.backend.run(75);
        auto actual = requireValue(json::parse(requireValue(instance->getPatch(false))));
        CHECK(actual["params"]["ring"].asDouble() > .38);
        auto live = k.run("music.check", source);
        CHECK(live["source"] == before["source"]);
        CHECK(live["controls"].at(0).find("value")->asDouble() == doctest::Approx(base));
    }
    k.run("transport.stop");
    k.backend.run(1);
    CHECK(k.run("music.check", source)["source"] == before["source"]);
    k.app->stopEngine();
}

TEST_CASE("music instruments: a directory alias doesn't change the sampler's identity") {
    if (!fs::exists(kPlayer)) return;
    Keys k;
    auto made =
        k.run("music.instrument",
              Value::object({{"source", kKit}, {"input", recordSlices(k)}, {"target", "track"}}));
    const fs::path sample = made["properties"]["material"].asString();
    const auto folder = sample.parent_path();
    const auto other = folder / ".." / folder.filename() / sample.filename();
    auto property = Value::object({{"material", other.string()}});
    k.run("fx.patch.merge", Value::object({{"fx", made["fx"]},
                                           {"patch", Value::object({{"properties", property}})}}));
    auto check = k.run("music.check", Value::object({{"fx", made["fx"]}}));
    CHECK(check["input"]["hash"] == requireValue(sha256File(sample)));
}
TEST_CASE("music instruments: repeated strikes revalidate the source, script and recording") {
    if (!fs::exists(kPlayer)) return;
    Keys k;
    auto made =
        k.run("music.instrument",
              Value::object({{"source", kKit}, {"input", recordSlices(k)}, {"target", "track"}}));
    auto source = Value::object(
        {{"fx", made["fx"]}, {"key", 36}, {"preview", false}, {"include_audio", false}});
    auto first = k.run("music.preview", source);
    const auto digest = requireValue(sha256File(first["path"].asString()));
    auto second = k.run("music.preview", source);
    CHECK(requireValue(sha256File(second["path"].asString())) == digest);
    const fs::path script = made["path"].asString();
    SUBCASE("the script has changed") { REQUIRE(writeFileAtomic(script, "// edited")); }
    SUBCASE("the source needs a newer generator") {
        const auto path = script.parent_path() / "voice.lua";
        auto contents = requireValue(readTextFile(path));
        const auto index = contents.find("1.0 seed");
        REQUIRE(index != contents.npos);
        contents[index] = '2';
        REQUIRE(writeFileAtomic(path, contents));
        CHECK(requireError(k.call("music.preview", source)).message.find("version") !=
              std::string::npos);
    }
    SUBCASE("someone changed the sample in place") {
        const fs::path sample = made["properties"]["material"].asString();
        const auto initial = fs::last_write_time(sample);
        auto contents = requireValue(readFile(sample));
        contents.back() ^= 1;
        REQUIRE(writeFileAtomic(sample, contents));
        fs::last_write_time(sample, initial + std::chrono::seconds(3));
    }
    CHECK(requireError(k.call("music.preview", source)).path == "/args/fx");
}

TEST_CASE("music instruments: two equivalent zero maps can share a voice definition") {
    if (!fs::exists(kPlayer)) return;
    Keys k;
    auto create = [&](bool swap) {
        const std::string a = swap ? "{C2=0,C3=.3}" : "{C3=.3}";
        const std::string b = swap ? "{C3=1}" : "{C2=0,C3=1}";
        return k.run("music.instrument",
                     Value::object({{"target", "track"},
                                    {"source", "instrument('Cup', sine(pitch*by_key(" + b +
                                                   ")) * by_key(" + a + "))"}}));
    };
    auto a = create(false), b = create(true);
    CHECK(a["plugin"] == b["plugin"]);
    CHECK(a["editable"] == true);
    CHECK(b["editable"] == true);
    CHECK(k.run("music.instrument", Value::object({{"fx", b["fx"]}}))["plugin"] == a["plugin"]);
}

// Revising an installed voice at its own effect ID.
Value replaceText(const std::string& before, const std::string& after) {
    return Value::object({{"old", before}, {"new", after}});
}

Value readVoice(Keys& k, const Value& fx) {
    return k.run("music.check", Value::object({{"fx", fx}, {"include_source", true}}));
}

Value revision(Keys& k, const Value& fx, json::Array edits) {
    return Value::object({{"target", "fx"},
                          {"fx", fx},
                          {"fx_hash", readVoice(k, fx)["fx_hash"]},
                          {"patch", std::move(edits)}});
}

Value currentSettings(Keys& k, const Value& fx) {
    return k.run("fx.patch.get", Value::object({{"fx", fx}}))["patch"];
}

model::FxInstance storedFx(const Keys& k, const Value& fx) {
    const auto* found = k.app->head().fx.find(*model::Id::parse(fx.asString()));
    REQUIRE(found);
    return *found;
}

TEST_CASE("music instruments: a revised voice keeps its settings, recording and undo") {
    if (!fs::exists(kPlayer)) {
        MESSAGE("no Script Player in this configuration");
        return;
    }
    bool sampler = false;
    SUBCASE("synth") {}
    SUBCASE("sampler") { sampler = true; }
    CAPTURE(sampler);
    Keys k;
    const std::string signal = sampler ? "sample(t*pitch/440)" : "sine(pitch)";
    auto install = Value::object(
        {{"source", "local shape=knob('Shape',.1,.05,.5)\ninstrument('Carry'," + signal +
                        "*decay(shape)*velocity*adsr(.002,.04,.6,.05),"
                        "{gain=.35,voices=12,dynamics='both',articulation=.7})"},
         {"target", "track"}});
    std::string input;
    if (sampler) install["input"] = input = recordSlices(k);
    const auto made = k.run("music.instrument", install);
    const auto fx = *made.find("fx");
    // The installed WAV is the only recording the revision can read.
    if (sampler) k.run("item.remove", Value::object({{"item", input}}));
    auto adjusted = Value::object({{"shape", .28},
                                   {"output_gain", .5},
                                   {"voice_limit", 2},
                                   {"key_dynamics", "level"},
                                   {"articulation", .45}});
    k.run("fx.patch.merge",
          Value::object({{"fx", fx}, {"patch", Value::object({{"params", adjusted}})}}));
    auto phrase = k.run(
        "music.write",
        Value::object({{"track", *made.find("track")},
                       {"source", "note(.25,60,.8,80) note(.5,69,.8,110) note(.75,64,.8,50)"}}));
    const auto before = k.mix("before");
    REQUIRE(loudest(before.at(0), 6000, 48000) > .01);

    // The original voice played an octave higher says what the revision must
    // sound like, with the same settings, without using the new command.
    auto up = Value::object({{"op", "move"}, {"notes", json::Array{0, 1, 2}}, {"semitones", 12}});
    k.run("midi.edit",
          Value::object({{"item", phrase["item"]}, {"ops", json::Array{std::move(up)}}}));
    const auto octave = k.mix("octave");
    REQUIRE(furthest(octave, 0, before, 48000) > .01);
    k.run("history.undo");

    auto original = readVoice(k, fx);
    auto args = revision(
        k, fx,
        {sampler ? replaceText("/ 440", "/ 220") : replaceText("sine(pitch)", "sine(pitch * 2)")});
    const auto version = k.app->head().version;
    const auto next = k.app->versions().nextVersion();  // the comparison used and undid a version
    auto result = k.run("music.instrument", args);
    CHECK(k.app->head().version == next);
    CHECK(result["fx"] == fx);
    CHECK(result["track"] == *made.find("track"));
    CHECK(result["plugin"] != *made.find("plugin"));
    CHECK(storedFx(k, fx).plugin.id == result["plugin"].asString());
    CHECK(result["previous_fx_hash"] == original["fx_hash"]);
    CHECK(result["fx_hash"] != original["fx_hash"]);
    auto revisedVoice = readVoice(k, fx);
    CHECK(result["fx_hash"] == revisedVoice["fx_hash"]);

    auto patch = currentSettings(k, fx);
    for (const auto& expected : adjusted.asObject()) {
        CAPTURE(expected.key);
        const auto* value = patch["params"].find(expected.key);
        REQUIRE(value);
        if (expected.value.isNumber())
            CHECK(value->asDouble() == doctest::Approx(expected.value.asDouble()));
        else
            CHECK(*value == expected.value);
    }
    if (sampler) {
        CHECK(patch["properties"]["material"] == result["sample_input"]);
        const fs::path material = result["properties"]["material"].asString();
        REQUIRE(fs::is_regular_file(material));
        CHECK(requireValue(sha256File(material)) == original["input"]["hash"].asString());
        CHECK(revisedVoice["input"]["hash"] == original["input"]["hash"]);
    }
    const auto revised = k.mix("revised");
    CHECK(furthest(revised, 0, octave, 48000) < 1e-4);

    const auto stale = requireError(k.call("music.instrument", args));
    CHECK(stale.code == "music.stale");
    CHECK(stale.path == "/args/fx_hash");
    CHECK(k.app->head().version == next);

    k.run("history.undo");
    CHECK(k.app->head().version == version);
    CHECK(readVoice(k, fx)["fx_hash"] == original["fx_hash"]);
    CHECK(k.mix("undone") == before);
    k.run("history.redo");
    CHECK(k.mix("redone") == revised);
    const auto project = Value::object({{"path", (k.dir.path / "revised.json").string()}});
    k.run("project.save", project);
    k.run("project.open", project);
    CHECK(readVoice(k, fx)["fx_hash"] == result["fx_hash"]);
    CHECK(k.mix("reopened") == revised);
}

TEST_CASE("music instruments: a running engine plays the revision at the same effect ID") {
    if (!fs::exists(kPlayer)) return;
    Keys k;
    auto made = k.run("music.instrument", k.keys());
    const auto before = k.mix("before");
    REQUIRE(k.app->startEngine(k.backend, {.sampleRate = 48000, .blockSize = 128},
                               {.anticipative = false}));
    // The old instance is loaded and processing when the voice changes.
    k.backend.run(2);
    k.run("music.instrument", revision(k, made["fx"], {replaceText("2.71", "3.5")}));
    k.backend.run(2);
    k.run("transport.play");
    k.backend.run(418);
    const auto offset = 4 * 128 + k.app->engine()->outputLatency();
    k.app->stopEngine();
    const auto revised = k.mix("revised");
    REQUIRE(furthest(revised, 0, before, 48000) > .01);
    for (int c = 0; c < 2; ++c) {
        const auto& live = k.backend.capture().channels[c];
        REQUIRE(live.size() >= offset + 48000);
        CHECK(std::equal(revised[c].begin(), revised[c].begin() + 48000, live.begin() + offset));
    }
}

TEST_CASE("music instruments: a revision is one edit to one effect") {
    if (!fs::exists(kPlayer)) return;
    Keys k;
    auto made = k.run("music.instrument", k.keys());
    const auto fx = made["fx"];
    const auto add = [&](const Value& track, int index) {
        return k.run(
            "fx.add",
            Value::object({{"track", track}, {"plugin", made["plugin"]}, {"index", index}}))["fx"];
    };
    // The same voice before and after it in the chain, and on another channel.
    add(made["track"], 0);
    add(made["track"], 2);
    const auto other = add(k.run("track.add")["track"], 0);
    k.run("fx.set",
          Value::object({{"fx", fx}, {"wet", 60}, {"label", "Lead bell"}, {"bypass", true}}));
    k.run("fx.param.set", Value::object({{"fx", fx}, {"values", Value::object({{"ring", .38}})}}));
    k.run(
        "fx.learn.set",
        Value::object({{"fx", fx},
                       {"param", "ring"},
                       {"midi", Value::object({{"kind", "cc"}, {"channel", 1}, {"number", 21}})}}));
    k.run("env.add",
          Value::object({{"fx", fx},
                         {"param", "output_gain"},
                         {"points", json::Array{Value::object({{"beat", 0}, {"value", .4}}),
                                                Value::object({{"beat", 2}, {"value", .7}})}}}));
    k.run("modulate", Value::object({{"target", Value::object({{"fx", fx}, {"param", "ring"}})},
                                     {"source", "macro"}}));
    const auto otherVoice = readVoice(k, other);
    const auto args = revision(k, fx, {replaceText("2.71", "3.5")});
    const model::Session before = k.app->head();
    const auto old = storedFx(k, fx);

    auto result = k.run("music.instrument", args);
    CHECK(result["track"] == made["track"]);
    const model::Session after = k.app->head();
    CHECK(after.version == before.version + 1);
    const auto changes = model::diff(before, after);
    REQUIRE(changes.size() == 1);
    CHECK(changes[0].op == model::Change::Op::Update);
    CHECK(changes[0].id.str() == fx.asString());
    for (const auto& field : changes[0].fields) {
        CAPTURE(field);
        CHECK((field == "plugin" || field == "patch"));
    }
    const auto now = storedFx(k, fx);
    CHECK(now.plugin.id == result["plugin"].asString());
    auto expected = old;
    expected.plugin = now.plugin;
    expected.patch = now.patch;
    CHECK(now == expected);
    CHECK(currentSettings(k, fx)["params"]["ring"].asDouble() == doctest::Approx(.38));
    CHECK(readVoice(k, other) == otherVoice);

    const auto history = k.app->versions().history(1);
    REQUIRE(history.size() == 1);
    REQUIRE(history[0]->txn.invocations.size() == 1);
    CHECK(history[0]->txn.invocations[0].command == "music.instrument.commit");
    k.run("history.undo");
    CHECK(model::diff(before, k.app->head()).empty());
}

TEST_CASE("music instruments: a full source brings its own settings to a master or buss") {
    if (!fs::exists(kPlayer)) return;
    Keys k;
    auto install = k.keys("library");
    const auto plugin = k.run("music.instrument", install)["plugin"];
    Value strip = "tr_0";
    SUBCASE("master") {}
    SUBCASE("buss") {
        strip = k.run("track.add", Value::object({{"name", "Bus"}, {"type", "buss"}}))["track"];
    }
    CAPTURE(strip.asString());
    const auto fx = k.run("fx.add", Value::object({{"track", strip}, {"plugin", plugin}}))["fx"];
    k.run("fx.param.set",
          Value::object(
              {{"fx", fx}, {"values", Value::object({{"ring", .5}, {"output_gain", .9}})}}));
    const auto hash = readVoice(k, fx)["fx_hash"];
    const auto before = k.app->head().version;
    auto result =
        k.run("music.instrument", Value::object({{"target", "fx"},
                                                 {"fx", fx},
                                                 {"fx_hash", hash},
                                                 {"source", R"lua(
                           local ring=knob("Ring",.15,.05,.8)
                           local tone=knob("Tone",.3,0,1)
                           instrument("Dull",sine(pitch)*decay(.1))
                           local bright=instrument("Bright",saw(pitch)*(tone+.1)*decay(ring),
                                                   {gain=.6,voices=3})
                           play(bright,0,60,1)
                       )lua"},
                                                 {"instrument", "Bright"},
                                                 {"controls", Value::object({{"Tone", .45}})}}));
    CHECK(k.app->head().version == before + 1);
    CHECK(result["fx"] == fx);
    CHECK(result["track"] == strip);
    CHECK(k.app->head().items.empty());
    auto params = currentSettings(k, fx)["params"];
    CHECK(params["ring"].asDouble() == doctest::Approx(.15));
    CHECK(params["tone"].asDouble() == doctest::Approx(.45));
    CHECK(params["output_gain"].asDouble() == doctest::Approx(.6));
    CHECK(params["voice_limit"].asDouble() == 3);
    const auto text = readVoice(k, fx)["source"].asString();
    CHECK(text.find("Bright") != text.npos);
    CHECK(text.find("Dull") == text.npos);
}

TEST_CASE("music instruments: a revision cannot change a parameter that something controls") {
    if (!fs::exists(kPlayer)) return;
    Keys k;
    const auto install =
        Value::object({{"source",
                        "local tone=knob('Tone',.3,0,1)\nlocal ring=knob('Ring time',.25,.05,.8)\n"
                        "instrument('Glass',sine(pitch)*(tone+.2)*decay(ring)*velocity)"},
                       {"target", "track"}});
    const auto fx = k.run("music.instrument", install)["fx"];
    const auto twin = k.run("music.instrument", install)["fx"];
    const auto learn = [&](const char* param, int number) {
        k.run("fx.learn.set",
              Value::object(
                  {{"fx", fx},
                   {"param", param},
                   {"midi", Value::object({{"kind", "cc"}, {"channel", 1}, {"number", number}})}}));
    };
    const auto automate = [&] {
        return k.run(
            "env.add",
            Value::object({{"fx", fx},
                           {"param", "ring_time"},
                           {"points", json::Array{Value::object({{"beat", 0}, {"value", .4}})}}}));
    };
    const auto modulate = [&] {
        return k.run("modulate",
                     Value::object({{"target", Value::object({{"fx", fx}, {"param", "ring_time"}})},
                                    {"source", "macro"}}));
    };
    SUBCASE("an envelope") { automate(); }
    SUBCASE("an inactive envelope") {
        k.run("env.set", Value::object({{"env", automate()["env"]}, {"active", false}}));
    }
    SUBCASE("MIDI learn") { learn("ring_time", 21); }
    SUBCASE("modulation") { modulate(); }
    SUBCASE("disabled modulation") {
        k.run("modulation.set",
              Value::object({{"modulation", modulate()["modulation"]}, {"enabled", false}}));
    }
    const std::string ring = R"(knob("Ring time", 0.25, 0.05, 0.8))";
    const std::string tone = R"(knob("Tone", 0.3, 0, 1))";
    const auto renamed = replaceText(ring, R"(knob("Ring span", 0.25, 0.05, 0.8))");
    // "Ring-time" takes the key ring_time first. The label stays the same.
    const auto shifted = replaceText(tone, R"(knob("Ring-time", 0.3, 0, 1))");
    const auto keys =
        k.run("music.instrument", Value::object({{"fx", twin}, {"patch", json::Array{shifted}}}));
    REQUIRE(keys.find("parameters")->find("Ring time")->asString() == "ring_time_2");

    const auto refuse = [&](const Value& edit) {
        CAPTURE(json::writeCompact(edit));
        // The program itself is fine, so only the binding can stop it.
        k.run("music.check", Value::object({{"fx", twin}, {"patch", json::Array{edit}}}));
        const auto version = k.app->head().version;
        const auto error = requireError(k.call("music.instrument", revision(k, fx, {edit})));
        CHECK(error.code.starts_with("music."));
        CHECK(error.code != "music.stale");
        CHECK_FALSE(error.hint.empty());
        CHECK(k.app->head().version == version);
    };
    refuse(renamed);
    refuse(shifted);
    refuse(replaceText(ring, R"(knob("Ring time", 0.25, 0.05, 0.9))"));
    refuse(replaceText(ring, R"(knob("Ring time", 0.25, 0.1, 0.8))"));
    refuse(replaceText(ring, "channels(0.25)"));

    // A new starting value and a change to another knob leave the target alone.
    const model::Session before = k.app->head();
    k.run("music.instrument", revision(k, fx,
                                       {replaceText(ring, R"(knob("Ring time", 0.4, 0.05, 0.8))"),
                                        replaceText(tone, R"(knob("Color", 0.3, 0, 2))")}));
    CHECK(model::diff(before, k.app->head()).size() == 1);
    auto params = currentSettings(k, fx)["params"];
    CHECK(params["ring_time"].asDouble() == doctest::Approx(.4));
    CHECK(params["color"].asDouble() == doctest::Approx(.3));
    // The same voice with nothing attached accepts the new name.
    k.run("music.instrument", revision(k, twin, {renamed}));
    CHECK(currentSettings(k, twin)["params"].find("ring_span"));

    // Touch settings exist only while the voice reads velocity.
    learn("articulation", 22);
    refuse(replaceText("velocity", "1"));
}

TEST_CASE("music instruments: a revision needs a guarded, editable instrument") {
    if (!fs::exists(kPlayer)) return;
    Keys k;
    auto made = k.run("music.instrument", k.keys());
    auto score = k.run("music.write",
                       Value::object({{"source", kKeys}, {"length", 2}, {"new_track", true}}));
    auto args = revision(k, made["fx"], {replaceText("2.71", "3.5")});
    std::string code;
    SUBCASE("no effect") {
        args = Value::object({{"target", "fx"}, {"source", kKeys}, {"instrument", "Glass"}});
    }
    SUBCASE("no hash") { args.asObject().erase("fx_hash"); }
    SUBCASE("a score item") { args["item"] = score["item"]; }
    SUBCASE("copied notes") { args["copy_notes"] = true; }
    SUBCASE("a frozen channel") {
        k.run("track.freeze", Value::object({{"track", made["track"]}}));
        code = "track.frozen";
    }
    const model::Session before = k.app->head();
    const auto error = requireError(k.call("music.instrument", args));
    INFO(error.toString());
    if (code.empty())
        CHECK(error.code.starts_with("music."));
    else
        CHECK(error.code == code);
    CHECK_FALSE(error.hint.empty());
    CHECK(k.app->head().version == before.version);
    CHECK(model::diff(before, k.app->head()).empty());
}

TEST_CASE("music instruments: a revision refuses a plug-in that music code did not make") {
    Keys k(false);
    const auto track = k.run("track.add")["track"];
    auto added =
        k.run("fx.add", Value::object({{"track", track}, {"plugin", "com.suppleaudio.test.sine"}}));
    const auto before = k.app->head().version;
    const auto error = requireError(
        k.call("music.instrument", Value::object({{"target", "fx"},
                                                  {"fx", added["fx"]},
                                                  {"fx_hash", "sha256:" + std::string(64, '0')},
                                                  {"source", kKeys},
                                                  {"instrument", "Glass"}})));
    CHECK(error.code == "music.instrument");
    CHECK(error.path == "/args/fx");
    CHECK(k.app->head().version == before);
    CHECK_FALSE(fs::exists(k.app->scriptDir()));
}

TEST_CASE("music instruments: a revision job checks the effect again before publication") {
    if (!fs::exists(kPlayer)) return;
    music_fixture::PendingJobs queued;
    Keys k(true, "supple-music-revise-", queued.options());
    music_fixture::PendingJobs::Hold hold{queued};
    auto made = k.run("music.instrument", k.keys());
    const auto fx = made["fx"];
    const auto scripts = [&] {
        return std::distance(fs::directory_iterator(k.app->scriptDir()), fs::directory_iterator{});
    };
    const auto installed = scripts();
    json::Array edits{replaceText("2.71", "3.5")};
    std::function<void()> meanwhile;
    bool accepted = false;
    std::string code;
    SUBCASE("a knob moved") {
        code = "music.stale";
        meanwhile = [&] {
            k.run("fx.param.set",
                  Value::object({{"fx", fx}, {"values", Value::object({{"ring", .33}})}}));
        };
    }
    SUBCASE("the effect was removed") {
        meanwhile = [&] { k.run("fx.remove", Value::object({{"fx", fx}})); };
    }
    SUBCASE("the renamed knob was automated") {
        // An envelope is not in fx_hash, so the hash alone cannot catch this.
        edits.push_back(replaceText("\"Ring\"", "\"Shine\""));
        meanwhile = [&] {
            k.run("env.add",
                  Value::object(
                      {{"fx", fx},
                       {"param", "ring"},
                       {"points", json::Array{Value::object({{"beat", 0}, {"value", .4}})}}}));
        };
    }
    SUBCASE("the player only renamed the effect and set its mix") {
        accepted = true;
        meanwhile = [&] {
            k.run("fx.set", Value::object({{"fx", fx}, {"label", "Kept"}, {"wet", 40}}));
        };
    }
    auto args = revision(k, fx, std::move(edits));
    args["job"] = true;
    auto job = k.run("music.instrument", args);
    hold.finish();
    const auto playerStep = k.app->versions().nextVersion();
    // execute() drains queued publications after running the player's edit.
    meanwhile();
    k.bus->flushJobEvents();
    auto state = requireValue(k.bus->jobs().status(job["job"].asString()));
    INFO(json::writeCompact(state));
    if (accepted) {
        REQUIRE(state["status"] == "done");
        CHECK(k.app->head().version == playerStep + 1);
        const auto now = storedFx(k, fx);
        CHECK(now.plugin.id == state["result"]["plugin"].asString());
        CHECK(now.label == "Kept");
        CHECK(now.wet == 40);
        k.run("history.undo");
        CHECK(k.app->head().version == playerStep);
        CHECK(storedFx(k, fx).plugin.id == made["plugin"].asString());
        CHECK(storedFx(k, fx).label == "Kept");
        return;
    }
    CHECK(state["status"] == "failed");
    if (!code.empty()) CHECK(state["error"]["code"] == code);
    CHECK(k.app->head().version == playerStep);
    CHECK(scripts() == installed);
}

TEST_CASE("music instruments: a merge replays a revision without installing it again") {
    if (!fs::exists(kPlayer)) return;
    Keys k;
    auto made = k.run("music.instrument", k.keys());
    const auto fx = made["fx"];
    const auto branch = Value::object({{"name", "voice"}});
    k.run("branch.create", branch);
    json::Array edits{replaceText("2.71", "3.5")};
    bool accepted = false;
    std::function<void()> onMain;
    SUBCASE("main changed the effect's label and added a channel") {
        accepted = true;
        onMain = [&] {
            k.run("fx.set", Value::object({{"fx", fx}, {"label", "Kept"}}));
            k.run("track.add", Value::object({{"name", "Other"}}));
        };
    }
    SUBCASE("main revised the same voice") {
        onMain = [&] { k.run("music.instrument", revision(k, fx, {replaceText("2.71", "4")})); };
    }
    SUBCASE("main automated the knob that the branch renamed") {
        edits.push_back(replaceText("\"Ring\"", "\"Shine\""));
        onMain = [&] {
            k.run("env.add",
                  Value::object(
                      {{"fx", fx},
                       {"param", "ring"},
                       {"points", json::Array{Value::object({{"beat", 0}, {"value", .4}})}}}));
        };
    }
    const auto plugin =
        k.run("music.instrument", revision(k, fx, std::move(edits)))["plugin"].asString();
    const auto revised = k.mix("branch");
    // Replay must not need, or restore, what the first run installed beside the script.
    const auto origin =
        k.app->scriptDir() / ("music_" + plugin.substr(plugin.rfind('.') + 1)) / "voice.lua";
    REQUIRE(fs::remove(origin));
    k.run("branch.switch", Value::object({{"name", "main"}}));
    REQUIRE(storedFx(k, fx).plugin.id == made["plugin"].asString());
    onMain();
    const model::Session before = k.app->head();
    const auto merge = Value::object({{"from", "voice"}});
    if (accepted) {
        CHECK_FALSE(k.run("branch.merge", merge)["fast_forward"].asBool());
        CHECK(storedFx(k, fx).plugin.id == plugin);
        CHECK(storedFx(k, fx).label == "Kept");
        CHECK(k.mix("merged") == revised);
    } else {
        CHECK(requireError(k.call("branch.merge", merge)).code == "branch.conflict");
        CHECK(k.app->head().version == before.version);
        CHECK(model::diff(before, k.app->head()).empty());
    }
    CHECK_FALSE(fs::exists(origin));
}

TEST_CASE("music instruments: reuse a revision guard, or keep redo on an unchanged voice") {
    if (!fs::exists(kPlayer)) return;
    Keys k;
    const auto made = k.run("music.instrument", k.keys());
    const auto fx = *made.find("fx");
    auto args =
        Value::object({{"target", "fx"}, {"fx", fx}, {"fx_hash", readVoice(k, fx)["fx_hash"]}});
    const auto original = k.app->head().version;
    args["controls"] = Value::object({{"Ring", .34}});
    auto first = k.run("music.instrument", args);
    CHECK(first["changed"] == true);
    CHECK(currentSettings(k, fx)["params"]["ring"].asDouble() == doctest::Approx(.34));
    const auto edited = k.app->head().version;
    args["fx_hash"] = first["fx_hash"];
    auto again = k.run("music.instrument", args);
    CHECK(again["changed"] == false);
    CHECK(again["fx_hash"] == first["fx_hash"]);
    CHECK(k.app->head().version == edited);
    k.run("history.undo");
    args = Value::object({{"target", "fx"}, {"fx", fx}, {"fx_hash", first["previous_fx_hash"]}});
    CHECK(k.run("music.instrument", args)["changed"] == false);
    CHECK(k.app->head().version == original);
    k.run("history.redo");
    CHECK(k.app->head().version == edited);
    CHECK(readVoice(k, fx)["fx_hash"] == first["fx_hash"]);
}

TEST_CASE("music instruments: a narrower map warns and a new seed survives the swap") {
    if (!fs::exists(kPlayer)) return;
    Keys k;
    const auto made = k.run("music.instrument", k.keys());
    const auto fx = *made.find("fx");
    auto args = Value::object(
        {{"target", "fx"},
         {"fx", fx},
         {"fx_hash", readVoice(k, fx)["fx_hash"]},
         {"source", "instrument('Two pads',noise()*decay(by_key({[60]=.3,[67]=.2})))"},
         {"seed", 91}});
    const auto before = k.app->head().midi;
    auto result = k.run("music.instrument", args);
    REQUIRE(result.find("warnings"));
    CHECK(json::writeCompact(result["warnings"]).find("126") != std::string::npos);
    CHECK(result["mapped_keys"] == Value(json::Array{60, 67}));
    CHECK(readVoice(k, fx)["seed"] == 91);
    CHECK(k.app->head().midi.sameStorage(before));
    args["fx_hash"] = result["fx_hash"];
    args.asObject().erase("source");
    args["seed"] = 83;
    auto reseeded = k.run("music.instrument", args);
    CHECK(reseeded["plugin"] != result["plugin"]);
    CHECK_FALSE(reseeded.find("warnings"));
    CHECK(readVoice(k, fx)["seed"] == 83);
}

TEST_CASE("music instruments: replaying a connection checks the revised control") {
    if (!fs::exists(kPlayer)) return;
    const auto install =
        Value::object({{"source",
                        "local tone=knob('Tone',.3,0,1)\nlocal ring=knob('Ring time',.25,.05,.8)\n"
                        "instrument('Glass',sine(pitch)*(tone+.2)*decay(ring)*velocity)"},
                       {"target", "track"}});
    for (int action : {0, 1, 2}) {
        CAPTURE(action);
        Keys k;
        const auto fx = k.run("music.instrument", install)["fx"];
        k.run("branch.create", Value::object({{"name", "wiring"}}));
        if (action == 0)
            k.run("env.add",
                  Value::object(
                      {{"fx", fx},
                       {"param", "Ring time"},
                       {"points", json::Array{Value::object({{"beat", 0}, {"value", .4}})}}}));
        else if (action == 1)
            k.run("fx.learn.set",
                  Value::object(
                      {{"fx", fx},
                       {"param", "ring_time"},
                       {"midi", Value::object({{"kind", "cc"}, {"channel", 1}, {"number", 8}})}}));
        else
            k.run("modulate",
                  Value::object({{"target", Value::object({{"fx", fx}, {"param", "ring_time"}})},
                                 {"source", "macro"}}));
        k.run("branch.switch", Value::object({{"name", "main"}}));
        auto merge = Value::object({{"from", "wiring"}});
        // Keep the same key, first with a different name and then a different range.
        for (const auto& edit :
             {replaceText("\"Tone\"", "\"Ring-time\""), replaceText("0.05, 0.8", "0.05, 8")}) {
            CAPTURE(json::writeCompact(edit));
            k.run("music.instrument", revision(k, fx, {edit}));
            const auto version = k.app->head().version;
            CHECK(requireError(k.call("branch.merge", merge)).code == "branch.conflict");
            CHECK(k.app->head().version == version);
            CHECK(k.app->head().envelopes.empty());
            CHECK(k.app->head().modulations.empty());
            CHECK(storedFx(k, fx).learn.empty());
            k.run("history.undo");
        }
        k.run("music.instrument", revision(k, fx, {replaceText("0.25, 0.05", "0.35, 0.05")}));
        CHECK_FALSE(k.run("branch.merge", merge)["fast_forward"].asBool());
        if (action == 0) CHECK(k.app->head().envelopes.size() == 1);
        if (action == 1) CHECK(storedFx(k, fx).learn.size() == 1);
        if (action == 2) CHECK(k.app->head().modulations.size() == 1);
        CHECK(currentSettings(k, fx)["params"]["ring_time"].asDouble() == doctest::Approx(.35));
    }
}

TEST_CASE("music instruments: releasing automation keeps its last value out of the patch") {
    if (!fs::exists(kPlayer)) return;
    Keys k;
    auto made = k.run("music.instrument", k.keys());
    const auto fx = made["fx"];
    const auto id = *model::Id::parse(fx.asString());
    k.run("fx.param.set", Value::object({{"fx", fx}, {"values", Value::object({{"ring", .12}})}}));
    auto before = readVoice(k, fx);
    auto lane = k.run(
        "env.add",
        Value::object({{"fx", fx},
                       {"param", "Ring"},
                       {"points", json::Array{Value::object({{"beat", 0}, {"value", .7}})}}}));
    REQUIRE(k.app->startEngine(k.backend, {.sampleRate = 48000, .blockSize = 128},
                               {.anticipative = false}));
    auto* instance = k.app->instanceOf(id);
    REQUIRE(instance);
    k.run("transport.play");
    k.backend.run(10);
    k.run("transport.stop");
    k.backend.run(1);
    auto actual = requireValue(json::parse(requireValue(instance->getPatch(false))));
    // Effect lanes use normalized values. Ring runs from .05 to .8.
    REQUIRE(actual["params"]["ring"].asDouble() == doctest::Approx(.05 + .75 * .7));
    SUBCASE("remove") { k.run("env.remove", Value::object({{"env", lane["env"]}})); }
    SUBCASE("disable") {
        k.run("env.set", Value::object({{"env", lane["env"]}, {"active", false}}));
    }
    SUBCASE("undo") { k.run("history.undo"); }
    auto restored = readVoice(k, fx);
    CHECK(restored["source"] == before["source"]);
    // A different live knob can still be ahead of the model.
    actual["params"]["output_gain"] = .33;
    REQUIRE(instance->setPatch(json::writeCompact(actual), CLAP_SUPPLE_SET_REPLACE));
    auto result =
        k.run("music.instrument", revision(k, fx, {replaceText("\"Glass\"", "\"Polished\"")}));
    CHECK(result["changed"].asBool());
    const auto settings = currentSettings(k, fx);
    CHECK(settings.find("params")->find("ring")->asDouble() == doctest::Approx(.12));
    CHECK(settings.find("params")->find("output_gain")->asDouble() == doctest::Approx(.33));
    CHECK(k.app->versions().history(1).front()->txn.label == "Revise instrument");
    k.app->stopEngine();
}
TEST_CASE("music instruments: keyboard controls and user knobs can share a name") {
    if (!fs::exists(kPlayer)) return;
    Keys k;
    const auto sound = R"lua(
local x=knob("Output gain", .33, 0, 1)+knob("Output gain (keyboard)", .4, 0, 1)
local y=knob("Voices", .32, 0, 1)+knob("Articulation", .5, 0, 1)+knob("Key dynamics", .1, 0, 1)
instrument("Confetti",sine(pitch)*velocity*x*y,{gain=.17,voices=12})
)lua";
    auto made = k.run("music.instrument", Value::object({{"source", sound}, {"target", "track"}}));
    const auto fx = made["fx"];
    CHECK(made["parameters"]["Output gain"] == "output_gain_2");
    CHECK(made["parameters"]["Voices"] == "voices");
    CHECK(made["parameters"]["Articulation"] == "articulation_2");
    CHECK(made["parameters"]["Key dynamics"] == "key_dynamics_2");
    auto params = currentSettings(k, fx)["params"];
    CHECK(params["output_gain_2"].asDouble() == doctest::Approx(.33));
    CHECK(params["output_gain"].asDouble() == doctest::Approx(.17));
    CHECK(params["voices"].asDouble() == doctest::Approx(.32));
    CHECK(params["voice_limit"].asDouble() == 12);
    auto voice = readVoice(k, fx);
    CHECK(voice["controls"].size() == 5);
    CHECK(voice["source"].asString().find("Output gain (keyboard 2)") == std::string::npos);
    auto same = k.run("music.instrument",
                      Value::object({{"target", "fx"}, {"fx", fx}, {"fx_hash", voice["fx_hash"]}}));
    CHECK_FALSE(same["changed"].asBool());
}

TEST_CASE("music instruments: a new score borrows the installed recording alone") {
    if (!fs::exists(kPlayer)) return;
    Keys k;
    auto tapped = k.run("music.write",
                        Value::object({{"source", "emit(saw(210),0,1)"}, {"new_track", true}}));
    auto instrument = Value::object({{"source", "instrument('Tap',sample(t)*decay(.4))"},
                                     {"target", "track"},
                                     {"input", tapped["item"]}});
    auto made = k.run("music.instrument", instrument);
    const auto fx = made["fx"];
    auto opened = readVoice(k, fx);
    const auto selector = made["sample_input"];
    REQUIRE(selector == opened["input"]["selector"]);
    const auto input = opened["input"]["hash"];
    auto code = Value::object({{"source", "emit(sample(t)*.5,0,1)"}, {"input", selector}});
    CHECK(k.run("music.check", code)["input"]["hash"] == input);
    k.run("fx.param.set",
          Value::object({{"fx", fx}, {"values", Value::object({{"output_gain", .37}})}}));
    CHECK(readVoice(k, fx)["input"]["selector"] == selector);
    CHECK(readVoice(k, fx)["fx_hash"] != opened["fx_hash"]);
    k.run("fx.remove", Value::object({{"fx", fx}}));
    k.run("item.remove", Value::object({{"item", tapped["item"]}}));
    SUBCASE("a published take has its own audio") {
        auto preview = code;
        preview["new_track"] = true;
        preview["mix"] = true;
        preview["preview"] = false;
        preview["include_audio"] = false;
        CHECK(k.run("music.preview", preview)["input"]["hash"] == input);
        code["new_track"] = true;
        auto item = k.run("music.write", code)["item"];
        auto recipe = k.run("music.get", Value::object({{"item", item}}))["recipe"];
        CHECK(recipe["input"]["hash"] == input);
        CHECK(json::writeCanonical(recipe).find("sample:") == std::string::npos);
        REQUIRE(fs::remove(made["properties"]["material"].asString()));
        CHECK(requireError(
                  k.call("music.check",
                         Value::object({{"input", selector}, {"source", "emit(sample(t),0,1)"}})))
                  .code == "music.input");
        k.run("music.write", Value::object({{"item", item}}));
        auto again = k.run("music.get", Value::object({{"item", item}}))["recipe"];
        CHECK(again["output_hash"] == recipe["output_hash"]);
    }
    SUBCASE("the reference accepts no paths, split names or substitute WAVs") {
        const auto version = k.app->head().version;
        const auto ref = selector.asString();
        REQUIRE(ref.size() == 104);
        for (auto bad : {ref.substr(0, 103), std::string(ref).replace(7, 3, "../"),
                         std::string(ref).replace(39, 1, "/"), std::string(ref).replace(40, 1, "A"),
                         std::string(ref).replace(40, 64, std::string(64, '0'))}) {
            code["input"] = bad;
            auto error = requireError(k.call("music.check", code));
            CHECK(error.code == "music.input");
            CHECK(error.path == "/args/input");
        }
        CHECK(k.app->head().version == version);
        const fs::path wav = made["properties"]["material"].asString();
        auto alternate = k.run(
            "music.write", Value::object({{"source", "emit(sine(280),0,1)"}, {"new_track", true}}));
        auto replacement =
            k.run("music.get", Value::object({{"item", alternate["item"]}}))["recipe"];
        REQUIRE(
            fs::copy_file(k.app->mediaDir() /
                              ("music-" + replacement["output_hash"].asString().substr(7) + ".wav"),
                          wav, fs::copy_options::overwrite_existing));
        code["input"] = selector;
        CHECK(requireError(k.call("music.check", code)).code == "music.input");
    }
}

TEST_CASE("music instruments: a keyboard control survives a relabel in either merge direction") {
    if (!fs::exists(kPlayer)) return;
    Keys k;
    auto made = k.run("music.instrument", k.keys());
    auto fx = made["fx"];
    const auto connect = [&] {
        k.run(
            "env.add",
            Value::object({{"fx", fx},
                           {"param", "output_gain"},
                           {"points", json::Array{Value::object({{"beat", 0}, {"value", .14}})}}}));
    };
    const auto change = [&] {
        k.run("music.instrument", revision(k, fx, {replaceText("\"Ring\"", "\"Output gain\"")}));
    };
    k.run("branch.create", Value::object({{"name", "other"}}));
    SUBCASE("revision on main") {
        connect();
        k.run("branch.switch", Value::object({{"name", "main"}}));
        change();
    }
    SUBCASE("revision on the branch") {
        change();
        k.run("branch.switch", Value::object({{"name", "main"}}));
        connect();
    }
    k.run("branch.merge", Value::object({{"from", "other"}}));
    REQUIRE(k.app->head().envelopes.size() == 1);
    CHECK(k.app->head().envelopes.begin()->value->target.param == "output_gain");
    CHECK(currentSettings(k, fx)["params"]["output_gain_2"].asDouble() == doctest::Approx(.25));
}

TEST_CASE("music instruments: played keys drive and retune a ringing body at the song rate") {
    if (!fs::exists(kPlayer)) return;
    for (int rate : {44100, 48000, 96000}) {
        CAPTURE(rate);
        Keys k;
        auto project = model::Project::linear();
        project.sampleRate = rate;
        REQUIRE(k.app->newProject(project));
        const auto rec = recordSlices(k);
        // The two modes share a moving drive. Different pitch, damping and
        // initial state on each side catch miswired stereo or shared state.
        auto args = Value::object({{"input", rec}, {"length", 2}, {"source", R"lua(
local down = min(1, max(0, (t-.08)*12))
local f = pitch*(1-.0561256873*down)
local ring = knob('Ring',1.32,.2,5)
local body = resonate(sample(t)*2,stereo(f,f*1.004),ring-.4*down,
                      stereo(velocity,-velocity*.2))
local overtone = resonate(.4*sine(pitch*2)*decay(.13),f*2,ring*.6)
local bar=instrument('Silver',(body+overtone)*oneshot(.37),{gain=.39})
)lua"}});
        auto key = args;
        key["key"] = 57;
        key["velocity"] = 87. / 127.;
        key["hold"] = .05;
        key["preview"] = false;
        key["include_audio"] = false;
        auto name = k.run("music.preview", key)["path"].asString();
        auto heard = requireValue(audio::readAudio(name));
        REQUIRE(heard.sampleRate == rate);
        const auto frames = static_cast<size_t>(37 * rate / 100);
        REQUIRE(heard.frames() == frames);
        args["target"] = "track";
        auto made = k.run("music.instrument", args);
        CHECK(made["editable"] == true);
        const auto current = readVoice(k, made["fx"]);
        CHECK(current.find("source")->asString().find("resonate(") != std::string::npos);
        k.run("music.write", Value::object({{"track", made["track"]},
                                            {"source", "note(0,57,.1,87) note(1,57,.1,87)"}}));
        const auto played = k.mix("silver");
        REQUIRE(played[0].size() == static_cast<size_t>(rate));
        REQUIRE(loudest(played[0], 0, frames) > .1);
        // The taper at the final key release can differ by one frame.
        for (auto at : {size_t{0}, static_cast<size_t>(rate / 2)}) {
            CHECK(furthest(played, at, heard.channels, frames - static_cast<size_t>(rate / 400)) <
                  1e-5);
            CHECK(loudest(played[0], at + frames + 2, at + static_cast<size_t>(rate / 2)) == 0);
        }
    }
}

TEST_CASE(
    "music harmonics: a changing series on Script Player matches a played key at three rates") {
    if (!fs::exists(kPlayer)) return;
    for (int rate : {44100, 48000, 96000}) {
        CAPTURE(rate);
        Keys k;
        auto project = model::Project::linear();
        project.sampleRate = rate;
        REQUIRE(k.app->newProject(project));
        // Every pair contributes. Two banks share a pitch, one sweeps
        // backwards and sounded harmonics move through both band edges.
        constexpr auto source = R"lua(
local weights={}
for h=1,64 do weights[h]={.12/h,.011*(h%7-3)} end
local bend=knob("Bend",.85,-1,1)
local f=pitch*(1+4*bend*sine(1.7))
local a=harmonics(stereo(f,-.87*f),weights)
local b=harmonics(f,{1,-.13,{.17,.12}})
instrument("Foil",(a+b*.25)*oneshot(.38),{gain=.29})
)lua";
        auto made =
            k.run("music.instrument", Value::object({{"source", source}, {"target", "track"}}));
        CHECK(made["editable"] == true);
        const auto current = readVoice(k, made["fx"]);
        CHECK(current.find("source")->asString().find("harmonics(") != std::string::npos);
        k.run("music.write", Value::object({{"track", made["track"]},
                                            {"source", "note(0,29,.14,100) note(1,83,.14,100)"}}));
        const auto sound = k.mix("foil");
        REQUIRE(sound[0].size() == static_cast<std::size_t>(rate));
        for (int key : {29, 83}) {
            CAPTURE(key);
            const auto struck = k.run("music.preview", Value::object({{"source", source},
                                                                      {"key", key},
                                                                      {"velocity", 100. / 127.},
                                                                      {"hold", .07},
                                                                      {"preview", false},
                                                                      {"include_audio", false}}));
            auto audio = requireValue(audio::readAudio(struck.find("path")->asString()));
            const auto at = static_cast<std::size_t>(key == 29 ? 0 : rate / 2);
            const auto frames = static_cast<std::size_t>(rate * 38 / 100);
            REQUIRE(audio.frames() == frames);
            REQUIRE(loudest(sound[0], at, at + frames) > .01);
            CHECK(furthest(sound, at, audio.channels, frames - static_cast<size_t>(rate / 400)) <
                  1e-5);
        }
    }
}

TEST_CASE("music instruments: a moving vowel on real keys matches the score at three rates") {
    if (!fs::exists(kPlayer)) return;
    for (int rate : {44100, 48000, 96000}) {
        CAPTURE(rate);
        Keys k;
        auto project = model::Project::linear();
        project.sampleRate = rate;
        REQUIRE(k.app->newProject(project));
        // A wide band over the low notes, independent sides, an upper
        // band sweeping through the Nyquist taper and an initial scoop.
        constexpr auto source = R"lua(
local open=knob("Open",.81,0,1)
local f=pitch*(1-.21*decay(.033))
local at=1300+870*sine(4.5)*open
local a=formant(stereo(f,f*1.01),at,315)
local b=formant(f,stereo(411,497),54)
local c=formant(f,sample_rate*(.49+.03*sine(11)),45)
instrument("Mouth",(a*.26+b+c*.6)*oneshot(.38),{gain=.16})
)lua";
        auto args = Value::object({{"source", source}, {"target", "track"}});
        auto made = k.run("music.instrument", args);
        CHECK(made["editable"] == true);
        auto current = readVoice(k, made["fx"]);
        CHECK(current.find("source")->asString().find("formant(") != std::string::npos);
        k.run("music.write", Value::object({{"track", made["track"]},
                                            {"source", "note(0,24,.14,100) note(1,64,.14,100)"}}));
        const auto sound = k.mix("vowel");
        REQUIRE(sound[0].size() == static_cast<std::size_t>(rate));
        for (int key : {24, 64}) {
            CAPTURE(key);
            auto struck = k.run("music.preview", Value::object({{"source", source},
                                                                {"key", key},
                                                                {"velocity", 100. / 127.},
                                                                {"hold", .07},
                                                                {"preview", false},
                                                                {"include_audio", false}}));
            auto audio = requireValue(audio::readAudio(struck["path"].asString()));
            const auto at = static_cast<std::size_t>(key == 24 ? 0 : rate / 2);
            const auto frames = static_cast<std::size_t>(rate * 38 / 100);
            REQUIRE(audio.frames() == frames);
            REQUIRE(loudest(sound[0], at, at + frames) > .01);
            CHECK(furthest(sound, at, audio.channels,
                           frames - static_cast<std::size_t>(rate / 400)) < 1.e-5);
        }
    }
}
TEST_CASE("music instruments: a copied phrase keeps touch and level on the same keys") {
    if (!fs::exists(kPlayer)) return;
    Keys k;
    const auto source = R"lua(
local v=instrument("Choir",formant(pitch,440+velocity*880,230)*decay(.13)*adsr(0,0,1,.025),
                   {gain=.17,dynamics="level"})
local line=phrase("1: A4:q:40 A4:q:96 r:h")
play(v,line,{gain=.36})
master(.75)
)lua";
    const auto args =
        Value::object({{"target", "track"}, {"copy_notes", true}, {"source", source}});
    auto made = k.run("music.instrument", args);
    CHECK(made["keyboard"]["dynamics"] == "both");
    CHECK(made["keyboard"]["gain"].asDouble() == doctest::Approx(.27));
    CHECK(made.find("warnings") == nullptr);
    const auto patch = currentSettings(k, made["fx"]);
    CHECK(patch.find("params")->find("key_dynamics")->asString() == "both");
    auto notes = k.run("midi.notes", Value::object({{"item", made["item"]}}))["notes"];
    REQUIRE(notes.size() == 2);
    CHECK(notes.at(0).find("velocity")->asInt() == 40);
    CHECK(notes.at(1).find("velocity")->asInt() == 96);
    auto score =
        k.run("music.preview",
              Value::object({{"source", source}, {"preview", false}, {"include_audio", false}}));
    const auto dry = requireValue(audio::readAudio(score["path"].asString()));
    const auto played = k.mix("touch");
    REQUIRE(played[0].size() == 48000);
    REQUIRE(loudest(played[0], 0, 24000) > .02);
    CHECK(furthest(played, 0, dry.channels, 48000) < 1e-5);
}

TEST_CASE("music instruments: independent dynamics still give the musician a warning") {
    if (!fs::exists(kPlayer)) return;
    Keys k;
    auto args = k.keys();
    std::string hits;
    SUBCASE("gain and articulation move in opposite directions") {
        hits = "play(v,0,69,.5,.24,0,.1) play(v,1,69,.5,.12,0,.9)";
    }
    SUBCASE("following touch would need a keyboard gain above one") {
        hits = "play(v,0,69,.5,.24,0,.2) play(v,1,69,.5,.12,0,.1)";
    }
    SUBCASE("a silent articulation still has an audible level") {
        hits = "play(v,0,69,.5,.24,0,.5) play(v,1,69,.5,.12,0,0)";
    }
    args["source"] = "local v=instrument('Glass',sine(pitch)*(1-.5*velocity)) " + hits;
    auto made = k.run("music.instrument", args);
    CHECK(made["keyboard"]["dynamics"] == "level");
    CHECK(made["keyboard"]["gain"].asDouble() == doctest::Approx(.24));
    REQUIRE(made.find("warnings"));
    CHECK(made["warnings"].at(0).asString().find("Both level") != std::string::npos);
}
TEST_CASE("music instruments: report unisons that become one MIDI note") {
    if (!fs::exists(kPlayer)) return;
    Keys k;
    auto args = k.keys();
    std::string notes;
    SUBCASE("same hit twice") { notes = "play(v,0,60,1) play(v,0,60,1)"; }
    SUBCASE("opposite sides") { notes = "play(v,0,60,1,.25,-.8) play(v,0,60,1,.25,.8)"; }
    SUBCASE("detune") { notes = "play(v,0,60.07,1) play(v,0,59.93,1)"; }
    args["source"] = "local v=instrument('Glass',saw(pitch)) " + notes;
    auto made = k.run("music.instrument", args);
    CHECK(k.run("midi.notes", Value::object({{"item", made["item"]}}))["notes"].size() == 1);
    REQUIRE(made.find("warnings"));
    CHECK(json::writeCompact(made["warnings"]).find("2 strikes became 1 note") !=
          std::string::npos);
}

TEST_CASE("music instruments: report large relative changes to soft notes") {
    if (!fs::exists(kPlayer)) return;
    Keys k;
    auto args = k.keys();
    std::string notes;
    SUBCASE("level") { notes = "play(v,0,69,.2,.25) play(v,.5,69,.2,.00025)"; }
    SUBCASE("touch and level") {
        notes = "play(v,0,69,.2,.006,0,.012) play(v,.5,69,.2,.002,0,.004)";
    }
    args["source"] = "local v=instrument('Glass',sine(pitch)*(.8+velocity)) " + notes;
    auto made = k.run("music.instrument", args);
    REQUIRE(made.find("warnings"));
    CHECK(json::writeCompact(made["warnings"]).find("soft strike") != std::string::npos);
}

TEST_CASE("music instruments: separate the voice from turns in its phrase") {
    Keys k(false);
    auto plain = k.keys("source");
    auto phrased = plain;
    phrased["source"] = kKeys + "play(glass,1.5,63,.25,{turn={Ring=.3}})";
    REQUIRE(k.run("music.instrument", phrased)["source"] ==
            k.run("music.instrument", plain)["source"]);
    const auto head = k.app->head().version;
    auto save = [&](Value args, const std::string& file) {
        args["target"] = "file";
        args["path"] = (k.dir.path / (file + ".instrument")).string();
        return k.run("music.instrument", args)["voice_hash"].asString();
    };
    CHECK(save(phrased, "performed") == save(plain, "plain"));
    CHECK(k.app->head().version == head);
    CHECK_FALSE(fs::exists(k.app->scriptDir()));
}

// Identical note-on and note-off times must still address two different
// vowels. A third strike starts in the same block and outlasts the unison.
const std::string kTurned = R"lua(
local z = knob("Zulu", .5, -3, 5)
local a = knob("Air", 1250, 250, 4250)
local glass = instrument("Glass", stereo(sine(pitch)*(z/5)^2, sine(pitch*2)*a/4250) *
                                adsr(.001,0,1,.09))
play(glass, 0, 69, .5, {gain=.18,turn={Zulu=-3.5, Air=1750}})
play(glass, 0, 69, .5, {gain=.18,turn={Zulu=3.5, Air=-500}})
play(glass, 1/240, 69, .75, {gain=.18,turn={Zulu=0, Air=1e32}})
play(glass, .625, 64, .375, {gain=.18,turn={Zulu=-2}})
play(glass, 1.25, 69, .375, {gain=.18})
)lua";

TEST_CASE("music instruments: copied turns stay on each member of a unison and its release") {
    if (!fs::exists(kPlayer)) return;
    Keys k;
    auto args = k.keys();
    args["source"] = kTurned;
    const auto made = k.run("music.instrument", args);
    REQUIRE(made.find("notes")->asInt() == 5);
    CHECK_FALSE(made.find("warnings"));
    const auto& notes = k.app->head().midi.begin()->value->sequence.notes;
    REQUIRE(notes.size() == 5);
    for (int i = 0; i < 2; ++i) {
        const auto& t = notes[i].turns;
        REQUIRE(t.size() == 2);
        CHECK(t[0].knob->key == "air");
        CHECK(t[0].knob->name == "Air");
        CHECK(t[0].knob->minimum == 250);
        CHECK(t[0].knob->maximum == 4250);
        CHECK(t[1].knob->key == "zulu");
    }
    CHECK(notes[0].turns[0].amount == -500);
    CHECK(notes[1].turns[0].amount == 1750);
    REQUIRE(notes[2].turns.size() == 1);
    CHECK(notes[2].turns[0].amount == 4000);
    CHECK(notes[4].turns.empty());

    auto compare = [&](double z, std::string label) {
        auto score =
            k.run("music.preview", Value::object({{"source", kTurned},
                                                  {"length", 2},
                                                  {"preview", false},
                                                  {"include_audio", false},
                                                  {"controls", Value::object({{"Zulu", z}})}}));
        const auto dry = requireValue(audio::readAudio(score["path"].asString()));
        auto played = k.mix(label);
        // Each score event also has a final 2 ms taper. Its release has
        // already fallen by 60 dB here. Compare the full signal, then
        // separately require much closer parity outside those tapers.
        CHECK(furthest(played, 0, dry.channels, 48000) < 1e-4);
        double error = 0;
        constexpr std::size_t ends[] = {16320, 22420, 28320, 43320};
        for (std::size_t i = 0; i < 48000; ++i) {
            if (std::any_of(std::begin(ends), std::end(ends),
                            [&](auto end) { return i >= end - kTaper && i < end; }))
                continue;
            for (int c = 0; c < 2; ++c)
                error =
                    std::max(error, std::abs(double(played[c][i]) - double(dry.channels[c][i])));
        }
        CHECK(error < 1e-6);
        return played;
    };
    const auto before = compare(.5, "unison");
    const auto set =
        Value::object({{"fx", *made.find("fx")}, {"values", Value::object({{"zulu", 3.}})}});
    k.run("fx.param.set", set);
    const auto moved = compare(3, "turned");
    CHECK(furthest(before, 0, moved, 48000) > .02);
    k.run("history.undo");
    CHECK(k.mix("undone") == before);
    k.run("history.redo");
    auto path = Value::object({{"path", (k.dir.path / "singer.json").string()}});
    k.run("project.save", path);
    k.run("project.open", path);
    CHECK(k.mix("reopened") == moved);

    REQUIRE(k.app->startEngine(k.backend, {.sampleRate = 48000, .blockSize = 128},
                               {.anticipative = false}));
    k.run("transport.play");
    k.backend.run(420);
    const auto offset = k.app->engine()->outputLatency();
    k.app->stopEngine();
    CHECK(furthest(k.backend.capture().channels, offset, moved, 48000) == 0);
}

TEST_CASE("music instruments: the bridge and oversampling carry addressed turns") {
    if (!fs::exists(kPlayer)) return;
    host::setBridgeExecutable(BRIDGE_PATH);
    Keys k;
    auto args = k.keys();
    args["source"] = kTurned;
    auto made = k.run("music.instrument", args);
    const auto id = *model::Id::parse(made["fx"].asString());
    const cmd::Origin origin{cmd::Origin::Type::Test, "music", {}};
    auto edit = requireValue(k.app->beginTransaction(origin, "oversample"));
    k.app->txn().modify<model::FxInstance>(id, [](auto& fx) { fx.oversampling = 2; });
    REQUIRE(k.app->commitTransaction(edit));
    auto settings = Value::object({{"fx", made["fx"]}});
    const auto local = k.mix("local");
    REQUIRE(loudest(local[0], 0, 24000) > .03);
    settings["isolation"] = "dedicated";
    k.run("fx.set", settings);
    auto fx = Value::object({{"fx", made["fx"]}});
    CHECK(k.run("fx.describe", fx)["isolation_effective"] == "dedicated");
    const auto isolated = k.mix("isolated");
    CHECK(furthest(isolated, 0, local, 48000) < 1e-6);
    REQUIRE(k.app->startEngine(k.backend, {.sampleRate = 48000, .blockSize = 128},
                               {.anticipative = false}));
    auto* instance = k.app->instanceOf(*model::Id::parse(made["fx"].asString()));
    REQUIRE(instance);
    CHECK(instance->isolated());
    k.app->stopEngine();
}

TEST_CASE("music instruments: a turn protects its knob in either merge direction") {
    if (!fs::exists(kPlayer)) return;
    for (const bool reviseFirst : {false, true}) {
        CAPTURE(reviseFirst);
        Keys k;
        auto args = k.keys();
        args["source"] =
            "local g=knob('Colour',.25,0,1)\n"
            "local v=instrument('Glass',sine(pitch)*decay(g))\nplay(v,0,60,.5)";
        auto made = k.run("music.instrument", args);
        const auto fx = made["fx"];
        const auto owner = Value::object({{"item", made["item"]}, {"knobs", true}});
        auto list = k.run("midi.notes", owner);
        REQUIRE(list["knobs"].size() == 1);
        CHECK(list["turn_fx"] == fx);
        auto& knob = list["knobs"].asArray()[0];
        CHECK(knob.find("fx")->asString() == fx.asString());
        CHECK(knob.find("base")->asDouble() == .25);
        auto set = [&] {
            k.run("midi.edit",
                  Value::object({{"item", made["item"]},
                                 {"ops", json::Array{Value::object({{"op", "turn"},
                                                                    {"knob", *knob.find("knob")},
                                                                    {"notes", json::Array{0}},
                                                                    {"amount", .6}})}}}));
        };
        auto rename = [&] { return revision(k, fx, {replaceText("\"Colour\"", "\"Colour!\"")}); };
        auto change = [&] { k.run("music.instrument", rename()); };
        k.run("branch.create", Value::object({{"name", "other"}}));
        if (reviseFirst)
            change();
        else
            set();
        k.run("branch.switch", Value::object({{"name", "main"}}));
        if (reviseFirst)
            set();
        else
            change();
        const auto version = k.app->head().version;
        auto merge = Value::object({{"from", "other"}});
        CHECK(requireError(k.call("branch.merge", merge)).code == "branch.conflict");
        CHECK(k.app->head().version == version);
        if (!reviseFirst) {
            k.run("history.undo");
            k.run("music.instrument", revision(k, fx, {replaceText("sine(", "triangle(")}));
            CHECK_FALSE(k.run("branch.merge", merge)["fast_forward"].asBool());
        }
        auto row = k.run("midi.notes", owner);
        REQUIRE(row["notes"].asArray()[0]["turns"].size() == 1);
        CHECK(row["notes"].asArray()[0]["turns"].asArray()[0]["amount"] == .6);
        CHECK(requireError(k.call("music.instrument", rename())).code == "music.connected");
        CHECK(requireError(k.call("music.instrument",
                                  revision(k, fx, {replaceText("0.25, 0, 1", "0.25, 0, 2")})))
                  .code == "music.connected");
        k.run("music.instrument", revision(k, fx, {replaceText("0.25, 0, 1", "0.35, 0, 1")}));
        auto after = k.run("midi.notes", owner);
        CHECK(after["knobs"].asArray()[0]["base"].asDouble() == doctest::Approx(.35));
        CHECK(after["notes"] == row["notes"]);
        k.run("midi.edit",
              Value::object(
                  {{"item", made["item"]},
                   {"ops", json::Array{Value::object(
                               {{"op", "turn"}, {"notes", json::Array{0}}, {"clear", true}})}}}));
        change();
    }
}

TEST_CASE("music instruments: a take's offline instrument leaves turns bound to the track") {
    if (!fs::exists(kPlayer)) return;
    Keys k;
    auto args = k.keys();
    args["source"] = kTurned;
    auto made = k.run("music.instrument", args);
    const auto fx = made["fx"];
    auto own = k.run("fx.add", Value::object({{"take", made["take"]}, {"plugin", made["plugin"]}}));
    auto owner = Value::object({{"item", made["item"]}, {"knobs", true}});
    CHECK(k.run("midi.notes", owner)["turn_fx"] == own["fx"]);
    k.run("fx.set", Value::object({{"fx", own["fx"]}, {"offline", true}}));
    CHECK(k.run("midi.notes", owner)["turn_fx"] == fx);
    const auto rename = revision(k, fx, {replaceText("\"Air\"", "\"Sky\"")});
    CHECK(requireError(k.call("music.instrument", rename)).code == "music.connected");
    k.run("history.undo");
    k.run("music.instrument", rename);
    CHECK(k.run("midi.notes", owner)["turn_fx"] == own["fx"]);
}

const std::string kSpeaking = R"lua(local lip=knob("Lip",.2,0,1)
local v=instrument("Pane",sine(pitch)*lip*adsr(0,0,1,.04),{
    gain=.25, words={strike={}, mm={Lip=.25}, cry={Lip=.9}}})
play(v,phrase([[
1: C4:q(strike) D4:q(mm) [C4 E4]:h(cry)
]]), {gain=.25})
)lua";

TEST_CASE("music words: ask the instrument, then try any word on a key or inside a note") {
    Keys k(false);
    const auto version = k.app->head().version;
    auto check = k.run("music.check",
                       Value::object({{"source", kSpeaking}, {"outline", true}, {"at", 1.25}}));
    auto words = check["instrument_words"]["Pane"];
    CHECK(words["strike"] == Value::object());
    CHECK(words["mm"]["Lip"]["amount"] == .25);
    CHECK(words["mm"]["Lip"]["value"] == .45);
    CHECK(words["cry"]["Lip"]["clamped"] == true);
    CHECK(check["outline"].size() == 4);
    CHECK(check["outline"].asArray().at(1).find("word")->asString() == "mm");
    CHECK(check["active"].asArray().at(0).find("word")->asString() == "mm");
    CHECK(check["turns"]["events"] == 3);
    CHECK(check["turns"]["clamped"] == 2);

    auto trace = k.run("music.trace", Value::object({{"source", kSpeaking}, {"event", 3}}));
    CHECK(trace["solo"]["word"] == "cry");
    CHECK(trace["solo"]["turn"] == words["cry"]);

    auto say = Value::object({{"source", kSpeaking}, {"key", 69}, {"word", "mm"}});
    auto path = k.run("music.trace", say);
    CHECK(path["word"] == "mm");
    CHECK(path["turn"] == words["mm"]);
    CHECK(path["peak"].asDouble() == doctest::Approx(.45 * .25).epsilon(1e-4));
    bool saw = false;
    for (const auto& stage : path["stages"].asArray())
        if (const auto* t = stage.find("turn")) {
            CHECK(*t == words["mm"]["Lip"]);
            saw = true;
        }
    CHECK(saw);

    say["preview"] = false;
    say["include_audio"] = false;
    const auto heard = k.run("music.preview", say);
    CHECK(*heard.find("turn") == words["mm"]);
    CHECK(heard.find("peak")->asDouble() == doctest::Approx(.45 * .25).epsilon(1e-4));
    say["word"] = "hush";
    const auto bad = requireError(k.call("music.preview", say));
    CHECK(bad.code == "music.word");
    CHECK(bad.path == "/args/word");
    CHECK(bad.hint.find("mm") != std::string::npos);
    auto noKey = Value::object({{"source", kSpeaking}, {"word", "mm"}});
    CHECK(requireError(k.call("music.preview", noKey)).code == "music.key");

    auto file = (k.dir.path / "Pane.instrument").string();
    auto saved = k.run("music.instrument",
                       Value::object({{"source", kSpeaking}, {"target", "file"}, {"path", file}}));
    auto opened = Value::object({{"voice_file", file}, {"voice_hash", saved["voice_hash"]}});
    CHECK(k.run("music.check", opened)["instrument_words"]["Pane"] == words);
    opened["key"] = 69;
    opened["word"] = "mm";
    opened["preview"] = false;
    opened["include_audio"] = false;
    CHECK(k.run("music.preview", opened)["path"] == *heard.find("path"));
    CHECK(k.app->head().version == version);
}

TEST_CASE("music words: try another word inside a scheduled note and leave the song alone") {
    Keys k(false);
    const auto item =
        k.run("music.write", Value::object({{"source", kSpeaking}, {"new_track", true}}))["item"];
    const auto version = k.app->head().version;
    const auto saved = k.run("music.get", Value::object({{"item", item}}));
    auto q = Value::object({{"item", item}, {"event", 3}, {"word", "mm"}});
    const auto trace = k.run("music.trace", q);
    auto solo = *trace.find("solo");
    CHECK(solo["word"] == "mm");
    CHECK(solo["turn"]["Lip"]["amount"] == .25);
    CHECK(solo["length"] == 2);
    CHECK(solo["pitch"] == 60);
    CHECK(solo["velocity"].asDouble() == doctest::Approx(96. / 127));
    auto hear = [&](Value args) {
        args["preview"] = false;
        args["include_audio"] = false;
        return k.run("music.preview", std::move(args));
    };
    const auto heard = hear(q);
    REQUIRE(heard.find("solo"));
    CHECK(*heard.find("solo") == solo);
    auto text = kSpeaking;
    text.replace(text.find("(cry)"), 5, "(mm)");
    const auto expect = hear(Value::object({{"source", text}, {"event", 3}}));
    CHECK(*heard.find("path") == *expect.find("path"));
    auto stage =
        std::find_if(trace.find("stages")->asArray().begin(), trace.find("stages")->asArray().end(),
                     [](const auto& row) { return row.find("listen")->asBool(); });
    REQUIRE(stage != trace.find("stages")->asArray().end());
    auto tap = q;
    tap["tap"] = *stage->find("id");
    CHECK(hear(tap)["solo"] == solo);
    q["word"] = "";
    const auto plain = hear(q);
    CHECK_FALSE(plain.find("solo")->find("word"));
    CHECK_FALSE(plain.find("solo")->find("turn"));
    CHECK(*plain.find("path") != *heard.find("path"));
    q.asObject().erase("word");
    const auto original = hear(q);
    CHECK(original.find("solo")->find("word")->asString() == "cry");
    CHECK(*original.find("path") != *heard.find("path"));
    for (const char* command : {"music.preview", "music.trace"}) {
        for (const auto& args :
             {Value::object({{"item", item}, {"event", 3}, {"word", "gone"}}),
              Value::object({{"source", "note(0,60,1)"}, {"event", 1}, {"word", "mm"}}),
              Value::object(
                  {{"source", "play(sine(pitch),0,60,1)"}, {"event", 1}, {"word", "mm"}})}) {
            const auto error = requireError(k.call(command, args));
            CHECK(error.code == "music.word");
            CHECK(error.path == "/args/word");
            CHECK_FALSE(error.hint.empty());
        }
        q["event"] = 5;
        q["word"] = "mm";
        CHECK(requireError(k.call(command, q)).code == "music.event");
        q["event"] = 3;
        q["velocity"] = .3;
        CHECK(requireError(k.call(command, q)).code == "music.key");
        q.asObject().erase("velocity");
    }
    CHECK(k.app->head().version == version);
    CHECK(k.run("music.get", Value::object({{"item", item}})) == saved);
}

TEST_CASE("music words: a live track keeps the vocabulary and the notes keep their turns") {
    if (!fs::exists(kPlayer)) return;
    Keys k;
    auto make = Value::object({{"source", kSpeaking}, {"target", "track"}, {"copy_notes", true}});
    auto made = k.run("music.instrument", make);
    const auto& notes = k.app->head().midi.begin()->value->sequence.notes;
    REQUIRE(notes.size() == 4);
    CHECK(notes[0].turns.empty());
    REQUIRE(notes[1].turns.size() == 1);
    CHECK(notes[1].turns.front().amount == .25);
    for (int i = 2; i <= 3; ++i) {
        REQUIRE(notes[i].turns.size() == 1);
        CHECK(notes[i].turns.front().amount == .9);
    }
    const auto a = Value::object({{"fx", made["fx"]}});
    auto check = k.run("music.check", a);
    CHECK(check["instrument_words"]["Pane"]["cry"]["Lip"]["amount"] == .9);
    auto change = kSpeaking;
    change.replace(change.find("Lip=.25"), 7, "Lip=.35");
    make["source"] = change;
    auto second = k.run("music.instrument", make);
    CHECK(second["plugin"] != made["plugin"]);
    auto changed = k.run("music.check", Value::object({{"fx", second["fx"]}}));
    CHECK(changed["instrument_words"]["Pane"]["mm"]["Lip"]["amount"] == .35);
    CHECK(k.run("music.check", a)["instrument_words"] == check["instrument_words"]);
}
}  // namespace
