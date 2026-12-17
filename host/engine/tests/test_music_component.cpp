// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A voice that runs a small processor written in restricted C++ with
// `component [[...]]`, heard the way a musician would: on Script Player keys
// against the score, live, in a portable file and in a song handed to another
// studio.
#include <doctest/doctest.h>
#include <supple/audio/audio_file.h>
#include <supple/base/files.h>
#include <supple/test/result.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <memory>
#include <source_location>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "engine_fixture.h"

namespace {
using namespace supple;
using namespace supple::engine;
using namespace engine_fixture;
using Value = json::Value;
using Sound = std::vector<std::vector<float>>;
namespace fs = std::filesystem;

const fs::path kPlayer = fs::path(STOCK_CLAP_DIR) / "Script Player.clap";

const std::string kOnePole =
    "struct OnePole : Processor { double y = 0; double process(double in, double hz) { "
    "const double g = 1 - exp(-6.283185307179586 * clamp(hz, 1, 0.49 * rate) / rate); "
    "y += g * (in - y); return y; } };";

// The voice, a note to self and a component the voice never uses.
std::string velvet(const std::string& component = kOnePole, const std::string& sketch = "z = in") {
    return "-- studio notes: keep the top soft\n"
           "local soft=component [[" +
           component +
           "]]\n"
           "local spare=component [[// private sketch\n"
           "struct Spare : Processor { double z = 0; double process(double in) { " +
           sketch +
           "; return z; } };]]\n"
           "local bright=knob('Bright',2000,200,6000)\n"
           "local velvet=instrument('Velvet',soft(saw(pitch),300+bright*velocity)"
           "*adsr(.004,.05,.7,.08),{gain=.3})\n";
}

// Two overlapping notes, a turned note, then one strike repeated exactly. The
// repeat lasts .2 beats, a whole number of frames at 44.1, 48 and 96 kHz: a
// .25 beat key-off falls half a sample into 44.1 kHz frames, and the two
// strikes may round that tie to different frames.
const std::string kPhrase = R"lua(
play(velvet,0,45,.5,{velocity=1})
play(velvet,.25,52,.5,{velocity=64/127})
play(velvet,.5,69,.25,{velocity=100/127,turn={Bright=-1500}})
play(velvet,1,57,.2,{velocity=100/127})
play(velvet,1.5,57,.2,{velocity=100/127})
)lua";
const std::string kNotes =
    "note(0,45,.5,127) note(.25,52,.5,64) note(1,57,.2,100) note(1.5,57,.2,100)";

struct Folder {
    fs::path path = test::uniqueTempDir("supple-music-component-");
    Folder() { fs::create_directories(path); }
    ~Folder() {
        std::error_code ignored;
        fs::remove_all(path, ignored);
    }
    Folder(const Folder&) = delete;
    Folder& operator=(const Folder&) = delete;
};

// One app whose libraries are all in a folder of its own.
struct Studio {
    Folder root;
    EngineRegistry registry;
    std::unique_ptr<EngineApp> app;
    std::unique_ptr<cmd::Dispatcher> bus;
    explicit Studio(int rate = 48000) {
        AppOptions options;
        options.workdir = root.path / "work";
        options.scratchDir = root.path / "unsaved";
        options.chainDir = root.path / "chains";
        options.presetDir = root.path / "presets";
        options.templateDir = root.path / "track-templates";
        options.projectTemplateDir = root.path / "templates";
        options.pluginPath = {kPlayer};
        app = createApp(std::move(options), model::Project::linear());
        bus = std::make_unique<cmd::Dispatcher>(registry, *app);
        auto project = model::Project::linear();
        project.sampleRate = rate;
        REQUIRE(app->newProject(project));
    }
    Result<Value> call(const std::string& name, Value args = Value::object()) {
        return bus->execute({name, std::move(args), {cmd::Origin::Type::Test, "component", {}}});
    }
    Value run(const std::string& name, Value args = Value::object(),
              std::source_location at = std::source_location::current()) {
        INFO(name);
        return requireValue(call(name, std::move(args)), at);
    }
    Sound mix(const std::string& name) {
        auto made = run("render.mix", Value::object({{"name", name}, {"end_beat", 2}}));
        return requireValue(audio::readAudio(fs::path(made["path"].asString()))).channels;
    }
    // The whole score as the music language renders it, without Script Player.
    Sound score(const std::string& source, Value controls = Value::object()) {
        auto made = run("music.preview", Value::object({{"source", source},
                                                        {"length", 2},
                                                        {"controls", std::move(controls)},
                                                        {"preview", false},
                                                        {"include_audio", false}}));
        return requireValue(audio::readAudio(fs::path(made["path"].asString()))).channels;
    }
    Value keys(const std::string& source) {
        return run("music.instrument", Value::object({{"source", source},
                                                      {"target", "track"},
                                                      {"instrument", "Velvet"},
                                                      {"length", 2},
                                                      {"copy_notes", true}}));
    }
    void set(const Value& fx, const char* knob, double value) {
        auto values = Value::object();
        values[knob] = value;
        run("fx.param.set", Value::object({{"fx", fx}, {"values", std::move(values)}}));
    }
    void mute(const Value& track, bool on) {
        run("track.set", Value::object({{"track", track}, {"mute", on}}));
    }
    // Generated definitions installed in this studio.
    std::size_t definitions() const {
        std::size_t count = 0;
        if (fs::exists(app->scriptDir()))
            for (const auto& entry : fs::directory_iterator(app->scriptDir()))
                count +=
                    entry.is_directory() && entry.path().filename().string().starts_with("music_");
        return count;
    }
};

double loudest(const Sound& sound, std::size_t from, std::size_t to) {
    REQUIRE(sound.size() == 2);
    double peak = 0;
    for (const auto& channel : sound) {
        REQUIRE(to <= channel.size());
        for (auto i = from; i < to; ++i)
            peak = std::max(peak, std::abs(static_cast<double>(channel[i])));
    }
    return peak;
}

// The largest difference between `a` from frame `at` and `b` from frame `from`.
double furthest(const Sound& a, std::size_t at, const Sound& b, std::size_t frames,
                std::size_t from = 0) {
    REQUIRE(a.size() == 2);
    REQUIRE(b.size() == 2);
    double error = 0;
    for (std::size_t c = 0; c < 2; ++c) {
        REQUIRE(at + frames <= a[c].size());
        REQUIRE(from + frames <= b[c].size());
        for (std::size_t i = 0; i < frames; ++i) {
            const auto d =
                std::abs(static_cast<double>(a[c][at + i]) - static_cast<double>(b[c][from + i]));
            // std::max would keep the old error over a NaN and hide a broken sample.
            if (!std::isfinite(d)) return std::numeric_limits<double>::infinity();
            if (d > error) error = d;
        }
    }
    return error;
}

// Text with all whitespace removed, so checks don't depend on layout.
std::string squeezed(std::string_view text) {
    std::string out;
    for (char ch : text)
        if (!std::isspace(static_cast<unsigned char>(ch))) out += ch;
    return out;
}

void hasOnlyTheVoice(const std::string& text) {
    CAPTURE(text);
    CHECK(text.find("component") != text.npos);
    CHECK(text.find("OnePole") != text.npos);
    CHECK(squeezed(text).find("process(") != std::string::npos);
    CHECK(text.find("studio notes") == text.npos);
    CHECK(text.find("Spare") == text.npos);
    CHECK(text.find("private sketch") == text.npos);
    CHECK(text.find("play(") == text.npos);
}

Value publication(Value plan) {
    INFO(json::writeCompact(plan));
    REQUIRE(plan["ready"] == true);
    return Value::object({{"dry_run", false}, {"expect_hash", plan["plan_hash"]}});
}

TEST_CASE("music component: the trace names the processor and shows only its canonical source") {
    // Private notes inside the used component must not survive either.
    auto noted = kOnePole;
    const auto body = noted.find("double process");
    REQUIRE(body != std::string::npos);
    noted.insert(body, "// mix note: secret curve\n/* hidden tweak */ ");
    Studio k;
    auto path = k.run("music.trace", Value::object({{"source", velvet(noted) + kPhrase},
                                                    {"instrument", "Velvet"},
                                                    {"key", 57},
                                                    {"velocity", 1},
                                                    {"hold", .1},
                                                    {"detail", true},
                                                    {"limit", 64}}));
    CHECK_FALSE(path.find("next"));
    auto& rows = path["stages"].asArray();
    std::size_t found = rows.size();
    for (std::size_t i = 0; i < rows.size(); ++i)
        if (rows[i]["op"] == "component") {
            REQUIRE(found == rows.size());  // the unused component never runs
            found = i;
        }
    REQUIRE(found < rows.size());
    auto& stage = rows[found];
    INFO(json::writeCompact(stage));
    REQUIRE(stage.find("component"));
    auto& c = stage["component"];
    CHECK(c["name"] == "OnePole");
    REQUIRE(c["inputs"].size() == 2);
    CHECK(c["inputs"].at(0) == "in");
    CHECK(c["inputs"].at(1) == "hz");
    CHECK(c["states"].asInt() >= 1);
    CHECK(c["instructions"].asInt() > 0);
    CHECK(c["cost"].asInt() > 0);
    const auto text = c["source"].asString();
    CAPTURE(text);
    CHECK(squeezed(text).find("y+=g*(in-y)") != std::string::npos);
    for (const char* hidden : {"mix note", "secret", "hidden tweak", "//", "/*", "Spare",
                               "private sketch", "studio notes", "play("})
        CHECK(text.find(hidden) == std::string::npos);
    // The named inputs are the stage's inputs.
    REQUIRE(stage.find("inputs"));
    auto& inputs = stage["inputs"];
    REQUIRE(inputs.size() == 2);
    CHECK(inputs.at(0).find("name")->asString() == "in");
    CHECK(inputs.at(1).find("name")->asString() == "hz");
    // Other stages carry no component.
    for (std::size_t i = 0; i < rows.size(); ++i)
        if (i != found) CHECK_FALSE(rows[i].find("component"));

    // A sounding component stage can be heard on its own.
    if (stage["sound"] == true) {
        REQUIRE(stage["listen"] == true);
        auto tap = Value::object({{"source", velvet(noted) + kPhrase},
                                  {"instrument", "Velvet"},
                                  {"key", 57},
                                  {"velocity", 1},
                                  {"hold", .1},
                                  {"tap", stage["id"]},
                                  {"preview", false},
                                  {"include_audio", false}});
        auto heard = k.run("music.preview", tap);
        CHECK(heard["frames"].asInt() == path["frames"].asInt());
        const auto peak = heard["peak"].asDouble();
        CHECK(std::isfinite(peak));
        CHECK(peak > .01);
    }
}

TEST_CASE("music component: Script Player keys match the score at three rates") {
    if (!fs::exists(kPlayer)) return;
    const auto source = velvet() + kPhrase;
    for (int rate : {44100, 48000, 96000}) {
        CAPTURE(rate);
        const auto second = static_cast<std::size_t>(rate);
        Studio k(rate);
        auto made = k.keys(source);
        CHECK(made["editable"] == true);
        CHECK(made["notes"] == 5);
        const auto played = k.mix("velvet");
        REQUIRE(played[0].size() == second);
        REQUIRE(loudest(played, 0, second / 4) > .05);
        // Release tails overlap the next strikes; only the end tapers differ.
        CHECK(furthest(played, 0, k.score(source), second) < 1e-4);
        // Each strike starts the processor afresh, so a repeat sounds the same,
        // release tail included.
        CHECK(furthest(played, second / 2, played, second / 5, second * 3 / 4) < 1e-6);

        // Velocity and the knob both reach the processor.
        k.set(made["fx"], "bright", 300);
        const auto darker = k.mix("darker");
        CHECK(furthest(darker, 0, played, second) > .01);
        CHECK(furthest(darker, 0, k.score(source, Value::object({{"Bright", 300}})), second) <
              1e-4);

        // A real Script Player instance in the callback plays the same.
        DummyBackend backend{{.mode = DummyBackend::Mode::Manual, .captureFrames = 3 * 96000}};
        REQUIRE(k.app->startEngine(backend,
                                   {.sampleRate = static_cast<double>(rate), .blockSize = 128},
                                   {.anticipative = false}));
        k.run("transport.play");
        backend.run(static_cast<std::int64_t>(second / 128 + 100));
        const auto latency = k.app->engine()->outputLatency();
        k.app->stopEngine();
        CHECK(furthest(backend.capture().channels, latency, darker, second) == 0);
    }
}

TEST_CASE("music component: every strike starts from the state the component declares") {
    if (!fs::exists(kPlayer)) return;
    const auto lag = [](const char* start) {
        return std::string("local lag=component [[struct Lag : Processor { double y = ") + start +
               "; double process(double in) { y += 0.0005 * (in - y); return y; } };]]\n"
               "local velvet=instrument('Velvet',lag(sine(pitch)*.1)*oneshot(.1),{gain=1})\n"
               // Scheduled strikes keep their own gain (default .25); match the keys.
               "play(velvet,0,69,.25,{velocity=1,gain=1}) "
               "play(velvet,1,69,.25,{velocity=1,gain=1})\n";
    };
    Studio k;
    auto held = k.keys(lag("0.5"));
    const auto played = k.mix("held");
    const auto tenth = std::size_t{4800}, early = std::size_t{480}, fade = std::size_t{96};
    // The first strike and the repeat both open on the declared value.
    CHECK(loudest(played, 0, early) > .3);
    CHECK(loudest(played, 24000, 24000 + early) > .3);
    CHECK(furthest(played, 0, played, tenth, 24000) < 1e-6);
    // The score and the keys agree except inside the oneshot's last 2 ms, where
    // the score's fade runs one sample ahead of Script Player's.
    const auto score = k.score(lag("0.5"));
    for (std::size_t strike : {std::size_t{0}, std::size_t{24000}}) {
        CAPTURE(strike);
        CHECK(furthest(played, strike, score, tenth - fade, strike) < 1e-4);
        CHECK(furthest(played, strike + tenth, score, 24000 - tenth, strike + tenth) < 1e-4);
        // Inside the fade both carry the same signal: frame j of the strike is
        // scaled by (tenth - j) / 96 on the keys and (tenth - j - 1) / 96 in the
        // score, so the score reaches silence on the last frame and the keys one
        // frame later. Undo each gain and the two agree across the whole fade.
        for (std::size_t c = 0; c < 2; ++c) {
            CAPTURE(c);
            double error = 0, level = 0;
            for (auto j = tenth - fade; j + 1 < tenth; ++j) {
                const auto keys =
                    static_cast<double>(played[c][strike + j]) * double(fade) / double(tenth - j);
                const auto scored = static_cast<double>(score[c][strike + j]) * double(fade) /
                                    double(tenth - j - 1);
                error = std::max(error, std::abs(keys - scored));
                level = std::max(level, std::abs(keys));
            }
            CHECK(error < 1e-4);
            REQUIRE(level > .01);  // the fade carries sound, not silence
            // The last frame: the score is silent, the keys hold 1/96 of the signal.
            const auto last = strike + tenth - 1;
            CHECK(score[c][last] == 0.f);
            const auto before = static_cast<double>(played[c][last - 1]) / 2;  // 2/96 there
            CHECK(std::abs(before) > 1e-4);
            CHECK(std::abs(static_cast<double>(played[c][last]) - before) < 1e-5);
            // One frame later both are silent.
            CHECK(played[c][last + 1] == 0.f);
            CHECK(score[c][last + 1] == 0.f);
        }
    }
    auto key = Value::object({{"source", lag("0.5")},
                              {"key", 69},
                              {"velocity", 1},
                              {"hold", .05},
                              {"preview", false},
                              {"include_audio", false}});
    const auto struck =
        requireValue(audio::readAudio(fs::path(k.run("music.preview", key)["path"].asString())));
    REQUIRE(struck.frames() >= tenth);
    CHECK(furthest(played, 24000, struck.channels, tenth - fade) < 1e-5);

    // From rest the same processor is a quiet sine: a different definition.
    k.mute(held["track"], true);
    auto rest = k.keys(lag("0"));
    CHECK(rest["plugin"] != held["plugin"]);
    CHECK(loudest(k.mix("rest"), 0, early) < .1);
}

TEST_CASE("music component: rotated state is heard in turn on keys and in the score") {
    if (!fs::exists(kPlayer)) return;
    // Each sample reads every field before any is stored, so the three states take
    // turns; storing in order would let `c = t` see the new `a` and cycle only two.
    const std::string source =
        "local rot=component [[struct Rot : Processor { double a = 1; double b = 2; "
        "double c = 3; double process(double in) { const double t = a; a = b; b = c; "
        "c = t; return a * in; } };]]\n"
        "local velvet=instrument('Velvet',rot(velocity)*adsr(.004,.05,.7,.08),{gain=.1})\n"
        "play(velvet,0,60,1,{velocity=1})\n";
    Studio k;
    CHECK(k.keys(source)["notes"] == 1);
    const auto played = k.mix("rot");
    // Compare only the sustain, well clear of the note's attack and release tapers.
    const std::size_t at = 9600, span = 9600;
    REQUIRE(loudest(played, at, at + span) > .05);
    CHECK(furthest(played, at, k.score(source), span, at) < 1e-4);
    // Three distinct, sounding values repeat every third sample, not every first or second.
    CHECK(furthest(played, at + 3, played, span, at) < 1e-6);
    CHECK(furthest(played, at + 1, played, span, at) > .01);
    CHECK(furthest(played, at + 2, played, span, at) > .01);
    const auto& left = played[0];
    const double v0 = static_cast<double>(left[at]);
    const double v1 = static_cast<double>(left[at + 1]);
    const double v2 = static_cast<double>(left[at + 2]);
    CAPTURE(v0);
    CAPTURE(v1);
    CAPTURE(v2);
    for (double v : {v0, v1, v2}) CHECK(std::abs(v) > .01);
    CHECK(std::abs(v0 - v1) > .01);
    CHECK(std::abs(v1 - v2) > .01);
    CHECK(std::abs(v0 - v2) > .01);
}

TEST_CASE("music component: one definition is shared and another implementation coexists") {
    if (!fs::exists(kPlayer)) return;
    Studio k;
    auto a = k.keys(velvet() + kPhrase);
    // Formatting, comments and unused code don't make a different instrument.
    auto b = k.keys("-- the second arrangement\n" + velvet(kOnePole, "z = -in") +
                    "play(velvet,0,60,1,{velocity=1})");
    CHECK(a["plugin"] == b["plugin"]);
    CHECK(a["fx"] != b["fx"]);
    CHECK(k.definitions() == 1);
    const auto both = k.mix("both");

    auto halved = kOnePole;
    const auto at = halved.find("y += g");
    REQUIRE(at != std::string::npos);
    halved.replace(at, 6, "y += .5 * g");
    const auto other = velvet(halved) + kPhrase;
    auto c = k.keys(other);
    CHECK(c["plugin"] != a["plugin"]);
    CHECK(k.definitions() == 2);
    CHECK(k.app->findPlugin(a["plugin"].asString()));
    CHECK(k.app->findPlugin(c["plugin"].asString()));

    // Installing the other leaves the first two as they sounded.
    k.mute(c["track"], true);
    CHECK(k.mix("unchanged") == both);
    k.mute(c["track"], false);
    k.mute(a["track"], true);
    k.mute(b["track"], true);
    const auto alone = k.mix("other");
    CHECK(furthest(alone, 0, k.score(other), 48000) < 1e-4);
    CHECK(furthest(alone, 0, k.score(velvet() + kPhrase), 48000) > .01);

    auto project = Value::object({{"path", (k.root.path / "both.json").string()}});
    k.run("project.save", project);
    k.run("project.open", project);
    CHECK(k.mix("reopened") == alone);
}

TEST_CASE("music component: names in the source are part of the definition") {
    if (!fs::exists(kPlayer)) return;
    // Each rewrite compiles to the same instructions; only what a reader sees differs.
    const auto rewrite = [](std::string text, const std::string& from, const std::string& to) {
        for (auto at = text.find(from); at != std::string::npos;
             at = text.find(from, at + to.size()))
            text.replace(at, from.size(), to);
        return text;
    };
    const auto another = rewrite(kOnePole, "OnePole", "AnotherPole");
    const auto renamed =
        rewrite(rewrite(kOnePole, "double in,", "double signal,"), "(in - y)", "(signal - y)");
    REQUIRE(another != kOnePole);
    REQUIRE(renamed.find("signal") != std::string::npos);
    REQUIRE(renamed.find("(in") == std::string::npos);
    // Comments and spacing are not part of the definition.
    auto spaced = rewrite(kOnePole, " { ", "\n{\n    // a pole, gently\n    ");
    spaced = rewrite(spaced, "y += g", "y   +=   g /* soft */");
    REQUIRE(spaced != kOnePole);

    Studio k;
    auto one = k.keys(velvet() + kPhrase);
    k.mute(one["track"], true);
    auto other = k.keys(velvet(another) + kPhrase);
    k.mute(other["track"], true);
    auto input = k.keys(velvet(renamed) + kPhrase);
    k.mute(input["track"], true);
    auto same = k.keys(velvet(spaced) + kPhrase);

    CHECK(other["plugin"] != one["plugin"]);
    CHECK(input["plugin"] != one["plugin"]);
    CHECK(input["plugin"] != other["plugin"]);
    CHECK(same["plugin"] == one["plugin"]);
    CHECK(k.definitions() == 3);

    // Each player gives back the source it was built from.
    const auto recovered = [&](Value made) {
        return k
            .run("music.check",
                 Value::object({{"fx", made["fx"]}, {"include_source", true}}))["source"]
            .asString();
    };
    const auto oneText = recovered(one), otherText = recovered(other), inputText = recovered(input),
               sameText = recovered(same);
    {
        CAPTURE(oneText);
        CHECK(oneText.find("OnePole") != std::string::npos);
        CHECK(oneText.find("AnotherPole") == std::string::npos);
        CHECK(squeezed(oneText).find("y+=g*(in-y)") != std::string::npos);
    }
    {
        CAPTURE(otherText);
        CHECK(otherText.find("AnotherPole") != std::string::npos);
        CHECK(otherText.find("struct OnePole") == std::string::npos);
        CHECK(squeezed(otherText).find("y+=g*(in-y)") != std::string::npos);
    }
    {
        CAPTURE(inputText);
        CHECK(inputText.find("OnePole") != std::string::npos);
        CHECK(squeezed(inputText).find("process(doublesignal,doublehz)") != std::string::npos);
        CHECK(squeezed(inputText).find("y+=g*(signal-y)") != std::string::npos);
        CHECK(squeezed(inputText).find("(in-y)") == std::string::npos);
    }
    {
        CAPTURE(sameText);
        CHECK(sameText == oneText);
    }
    // The same instructions sound the same under every name.
    const auto all = k.mix("all");
    k.mute(same["track"], true);
    k.mute(other["track"], false);
    CHECK(k.mix("other") == all);
    k.mute(other["track"], true);
    k.mute(input["track"], false);
    CHECK(k.mix("input") == all);
}

TEST_CASE("music component: an instrument file plays and edits the same in a clean studio") {
    if (!fs::exists(kPlayer)) return;
    Folder shared;
    const auto path = shared.path / "Velvet.instrument";
    Sound reference;
    std::string plugin;
    {
        Studio donor;
        auto made = donor.run("music.instrument", Value::object({{"source", velvet() + kPhrase},
                                                                 {"target", "track"},
                                                                 {"instrument", "Velvet"}}));
        donor.run("music.write", Value::object({{"track", made["track"]}, {"source", kNotes}}));
        donor.set(made["fx"], "bright", 900);
        reference = donor.mix("reference");
        REQUIRE(loudest(reference, 0, 12000) > .05);
        donor.run("music.instrument",
                  Value::object({{"fx", made["fx"]}, {"target", "file"}, {"path", path.string()}}));
    }
    const auto bytes = requireValue(readTextFile(path));
    hasOnlyTheVoice(bytes);

    Studio clean;
    auto check = clean.run(
        "music.check", Value::object({{"voice_file", path.string()}, {"include_source", true}}));
    const auto text = check["source"].asString();
    hasOnlyTheVoice(text);
    auto arrived = clean.run("music.instrument",
                             Value::object({{"voice_file", path.string()}, {"target", "track"}}));
    clean.run("music.write", Value::object({{"track", arrived["track"]}, {"source", kNotes}}));
    CHECK(clean.mix("arrived") == reference);

    // The recovered program is ordinary source: it builds the same player again.
    clean.mute(arrived["track"], true);
    auto rebuilt =
        clean.run("music.instrument", Value::object({{"source", text}, {"target", "track"}}));
    CHECK(rebuilt["plugin"] == arrived["plugin"]);
    CHECK(clean.definitions() == 1);
    clean.run("music.write", Value::object({{"track", rebuilt["track"]}, {"source", kNotes}}));
    CHECK(clean.mix("rebuilt") == reference);
}

TEST_CASE("music component: a collected song brings its component voice to an empty studio") {
    if (!fs::exists(kPlayer)) return;
    Folder handoff;
    const auto song = handoff.path / "song.json";
    Sound reference;
    Value made;
    fs::path donorScripts;
    {
        Studio donor;
        donor.run("project.save", Value::object({{"path", song.string()}}));
        made = donor.keys(velvet() + kPhrase);
        donor.set(made["fx"], "bright", 1200);
        donor.run("project.save");
        reference = donor.mix("reference");
        REQUIRE(loudest(reference, 0, 12000) > .05);
        auto plan = donor.run("music.collect");
        REQUIRE(plan["instruments"].size() == 1);
        donor.run("music.collect", publication(plan));
        donorScripts = donor.app->scriptDir();
    }
    REQUIRE_FALSE(fs::exists(donorScripts));

    Studio k;
    k.run("project.open", Value::object({{"path", song.string()}}));
    CHECK_FALSE(bool(k.app->findPlugin(made["plugin"].asString())));
    k.run("music.bring", publication(k.run("music.bring")));
    CHECK(k.definitions() == 1);
    CHECK(k.mix("arrived") == reference);
    auto voice =
        k.run("music.check", Value::object({{"fx", made["fx"]}, {"include_source", true}}));
    hasOnlyTheVoice(voice["source"].asString());
    k.set(made["fx"], "bright", 300);
    CHECK(furthest(k.mix("turned"), 0, reference, 48000) > .01);
}
}  // namespace
