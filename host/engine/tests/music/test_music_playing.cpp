// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Playing an instrument from notes: copied phrases, dynamics and turns.
#include "music/music_keys.h"

namespace {
using namespace music_keys;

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
}  // namespace
