// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Making an instrument from a score: its script, its track, its settings and its file.
#include "music/music_keys.h"

namespace {
using namespace music_keys;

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
}  // namespace
