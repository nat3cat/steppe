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
#include <charconv>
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

// ---------------------------------------------------------------------------
// Delay lines: `delay(in, seconds, maxSeconds[, feedback])` inside a component
// and `delay(signal, seconds[, feedback[, maxSeconds]])` in the music language.
// Both read before they push, interpolate linearly, never read less than one
// sample back, give only the delayed (wet) signal and, with feedback, push the
// input plus feedback times what they read.

// A click: the strike's velocity on its first sample, then silence. Each strike
// starts the component afresh, so every strike clicks once.
const std::string kClick =
    "local click=component [[struct Click : Processor { double f = 1; "
    "double process(double in) { const double o = f; f = 0; return o * in; } };]]\n";

// The shortest decimal that reads back as `x`, whatever the locale.
std::string decimal(double x) {
    char buffer[64];
    const auto made = std::to_chars(buffer, buffer + sizeof buffer, x);
    return std::string(buffer, made.ptr);
}

// A voice of `body` (over `c`, the click) after the definitions in `head`,
// struck once at each of `beats`. Scheduled strikes keep their own gain, so it
// is set to 1 to match the keys.
std::string clicked(const std::string& head, const std::string& body,
                    const std::vector<double>& beats = {0}, const std::vector<int>& keys = {}) {
    std::string out = kClick + "local c=click(velocity)\n" + head +
                      "local velvet=instrument('Velvet',(" + body + ")*oneshot(.2),{gain=1})\n";
    for (std::size_t i = 0; i < beats.size(); ++i)
        out += "play(velvet," + decimal(beats[i]) + "," +
               std::to_string(i < keys.size() ? keys[i] : 69) + ",.1,{velocity=1,gain=1})\n";
    return out;
}

// A component named `Name` whose process returns `expression` of `in`.
std::string echoing(const std::string& name, const std::string& expression) {
    return "local " + name + "=component [[struct " + name +
           " : Processor { double process(double in) { return " + expression + "; } };]]\n";
}

// The documented line's response to a unit click at frame 0: reads `samples`
// back (at least 1) before pushing, interpolates linearly between the two
// neighbouring samples and pushes the input plus `feedback` times the read.
std::vector<double> echoes(double samples, double feedback, std::size_t length) {
    std::vector<double> pushed(length, 0.0), out(length, 0.0);
    const double d = std::max(samples, 1.0);
    const double whole = std::floor(d), part = d - whole;
    const auto back = [&](std::size_t n, double by) {
        const auto k = static_cast<std::size_t>(by);
        return k <= n ? pushed[n - k] : 0.0;
    };
    for (std::size_t n = 0; n < length; ++n) {
        out[n] = (1.0 - part) * back(n, whole) + part * back(n, whole + 1.0);
        pushed[n] = (n == 0 ? 1.0 : 0.0) + feedback * out[n];
    }
    return out;
}

std::vector<double> convolve(const std::vector<double>& a, const std::vector<double>& b) {
    std::vector<double> out(std::min(a.size(), b.size()), 0.0);
    for (std::size_t n = 0; n < out.size(); ++n)
        for (std::size_t k = 0; k <= n; ++k) out[n] += a[k] * b[n - k];
    return out;
}

std::vector<double> plus(std::vector<double> a, const std::vector<double>& b, double scale = 1) {
    for (std::size_t n = 0; n < a.size() && n < b.size(); ++n) a[n] += scale * b[n];
    return a;
}

// Where and how loud a dry click lands on each channel.
struct Hit {
    std::size_t at = 0;
    double scale[2] = {0, 0};
};

// Keys `source`, renders it and mutes the track again so the next voice plays alone.
Sound alone(Studio& k, const std::string& source, const std::string& name) {
    INFO(source);
    auto made = k.keys(source);
    auto sound = k.mix(name);
    k.mute(made["track"], true);
    return sound;
}

Hit dryHit(Studio& k, const std::string& body = "c") {
    const auto dry = alone(k, clicked("", body), "dry");
    REQUIRE(dry.size() == 2);
    Hit hit;
    while (hit.at < dry[0].size() && std::abs(dry[0][hit.at]) < 1e-6f) ++hit.at;
    REQUIRE(hit.at < dry[0].size() / 4);
    for (std::size_t c = 0; c < 2; ++c) hit.scale[c] = static_cast<double>(dry[c][hit.at]);
    REQUIRE(std::abs(hit.scale[0]) > .05);
    // A click and nothing else: the player adds no tail of its own.
    CHECK(loudest(dry, hit.at + 1, hit.at + 400) < 1e-7);
    return hit;
}

// The largest difference between the sound after `hit` and the click's scaled `expected`.
double heardError(const Sound& sound, const Hit& hit, const std::vector<double>& expected) {
    REQUIRE(sound.size() == 2);
    double error = 0;
    for (std::size_t c = 0; c < 2; ++c) {
        REQUIRE(hit.at + expected.size() <= sound[c].size());
        for (std::size_t n = 0; n < expected.size(); ++n) {
            const auto d =
                std::abs(static_cast<double>(sound[c][hit.at + n]) - hit.scale[c] * expected[n]);
            if (!std::isfinite(d)) return std::numeric_limits<double>::infinity();
            error = std::max(error, d);
        }
    }
    return error;
}

TEST_CASE("music component: a Processor delay echoes a click by whole and fractional samples") {
    if (!fs::exists(kPlayer)) return;
    struct Case {
        std::string call;
        double samples;  // samples back at the test's rate (filled per rate below when < 0)
        double feedback;
        double seconds = -1;  // fixed seconds, in place of samples
    };
    for (int rate : {44100, 48000, 96000}) {
        CAPTURE(rate);
        Studio k(rate);
        const auto hit = dryHit(k);
        const std::vector<Case> cases = {
            {"delay(in, 37 / rate, 0.01)", 37, 0},
            {"delay(in, 37 / rate, 0.01, 0.5)", 37, .5},
            {"delay(in, 37.25 / rate, 0.01, 0.5)", 37.25, .5},
            {"delay(in, 2.5 / rate, 0.25, -0.75)", 2.5, -.75},
            // Never less than one sample: zero and negative times read the last push.
            {"delay(in, 0, 0.01)", 1, 0},
            {"delay(in, -1, 0.01, 0.5)", 1, .5},
            {"delay(in, 1 / rate, 0.25)", 1, 0},
            // The literal maximum clamps a longer time.
            {"delay(in, 1, 0.001)", 0, 0, .001},
        };
        for (const auto& one : cases) {
            CAPTURE(one.call);
            const auto samples = one.seconds > 0 ? one.seconds * rate : one.samples;
            const auto source = clicked(echoing("Echo", one.call), "Echo(c)");
            const auto played = alone(k, source, "echo");
            const auto expected = echoes(samples, one.feedback, 200);
            CHECK(heardError(played, hit, expected) < 1e-6);
            // Wet only: nothing on the click's own frame.
            CHECK(std::abs(played[0][hit.at]) < 1e-7f);
            // The score renders the same line.
            const auto eighth = static_cast<std::size_t>(rate / 8);
            CHECK(furthest(played, 0, k.score(source), eighth) < 1e-5);
        }
    }
}

TEST_CASE("music component: a Lua delay echoes a stereo click like the Processor delay") {
    if (!fs::exists(kPlayer)) return;
    const std::string stereoClick = "stereo(c, -.5 * c)";
    for (int rate : {44100, 48000, 96000}) {
        CAPTURE(rate);
        Studio k(rate);
        const auto hit = dryHit(k, stereoClick);
        CHECK(std::abs(hit.scale[1] + .5 * hit.scale[0]) < 1e-6);
        struct Case {
            std::string call;
            double seconds;
            double feedback;
        };
        // .001 s is 44.1 samples at 44.1 kHz and a whole number at 48 and 96 kHz.
        const std::vector<Case> cases = {
            {"delay(s, .001, 0, .01)", .001, 0},
            {"delay(s, .001, .5, .01)", .001, .5},
            {"delay(s, .00075, -.5, .16)", .00075, -.5},
            {"delay(s, 0, 0, .01)", 0, 0},
            {"delay(s, .001)", .001, 0},
            {"delay(s, .001, .5)", .001, .5},
        };
        for (const auto& one : cases) {
            CAPTURE(one.call);
            const auto source = clicked("local s=" + stereoClick + "\n", one.call);
            const auto played = alone(k, source, "lua");
            CHECK(heardError(played, hit, echoes(one.seconds * rate, one.feedback, 200)) < 1e-6);
            const auto eighth = static_cast<std::size_t>(rate / 8);
            CHECK(furthest(played, 0, k.score(source), eighth) < 1e-5);
        }
        // The music language's line and the Processor's line sound the same.
        const auto lua = alone(k, clicked("", "delay(c, .001, .5, .01)"), "mono-lua");
        const auto processor =
            alone(k, clicked(echoing("Echo", "delay(in, 0.001, 0.01, 0.5)"), "Echo(c)"), "proc");
        CHECK(furthest(lua, 0, processor, static_cast<std::size_t>(rate / 4)) < 1e-6);
    }
}

TEST_CASE("music component: several delay lanes and layers play on keys as in the score") {
    if (!fs::exists(kPlayer)) return;
    // Two lanes in one component, one Lua line after it and a second layer
    // with its own line: four lanes in each voice.
    const auto head =
        echoing("Two", "delay(in, 20 / rate, 0.01) + 0.5 * delay(in, 30.5 / rate, 0.01, 0.25)");
    const std::string body = "delay(Two(c), .002, .5, .01) + delay(.25 * c, .003, 0, .05)";
    // Four strikes, .2 s each, a quarter second apart at 120 bpm.
    const auto source = clicked(head, body, {0, .5, 1, 1.5}, {45, 69, 57, 69});
    for (int rate : {44100, 48000, 96000}) {
        CAPTURE(rate);
        const auto second = static_cast<std::size_t>(rate);
        Studio k(rate);
        const auto hit = dryHit(k);
        auto made = k.keys(source);
        const auto played = k.mix("lanes");
        REQUIRE(played[0].size() == second);

        const std::size_t length = 600;
        const auto two = plus(echoes(20, 0, length), echoes(30.5, .25, length), .5);
        const auto expected = plus(convolve(two, echoes(.002 * rate, .5, length)),
                                   echoes(.003 * rate, 0, length), .25);
        CHECK(heardError(played, hit, expected) < 1e-6);
        // Every strike starts every lane afresh, so all four sound alike.
        const auto quarter = second / 4;
        for (std::size_t strike = 1; strike < 4; ++strike) {
            CAPTURE(strike);
            CHECK(furthest(played, strike * quarter, played, quarter) < 1e-6);
        }
        CHECK(furthest(played, 0, k.score(source), second) < 1e-5);
        // Rendering again starts from the same empty lines.
        CHECK(k.mix("again") == played);

        // A real Script Player instance in the callback plays the same.
        DummyBackend backend{{.mode = DummyBackend::Mode::Manual, .captureFrames = 3 * 96000}};
        REQUIRE(k.app->startEngine(backend,
                                   {.sampleRate = static_cast<double>(rate), .blockSize = 128},
                                   {.anticipative = false}));
        k.run("transport.play");
        backend.run(static_cast<std::int64_t>(second / 128 + 100));
        const auto latency = k.app->engine()->outputLatency();
        k.app->stopEngine();
        CHECK(furthest(backend.capture().channels, latency, played, second) == 0);
        k.mute(made["track"], true);
    }
}

TEST_CASE("music component: delay lines forget the last strike and keep overlapping voices apart") {
    if (!fs::exists(kPlayer)) return;
    // Long feedback: the lines still ring loudly when each .2 s strike ends.
    const auto head = echoing("Ring", "delay(in, 0.009, 0.01, 0.97)");
    const std::string body = "Ring(c) + delay(c, .01, .98, .01)";
    Studio k;
    const auto played = alone(k, clicked(head, body, {0, .5, 1, 1.5}, {69, 60, 69, 72}), "ring");
    const std::size_t quarter = 12000, strike = 9600;
    REQUIRE(loudest(played, strike - 600, strike - 200) > .05);
    // Silent between strikes: the oneshot ends the voice.
    CHECK(loudest(played, strike + 1, quarter) < 1e-7);
    for (std::size_t s = 1; s < 4; ++s) {
        CAPTURE(s);
        CHECK(furthest(played, s * quarter, played, quarter) < 1e-6);
    }
    // The 22nd echo lands exactly at the start of the one-shot taper.
    // As in the Lag test, the score reaches zero one frame before the keys.
    auto expected = played;
    constexpr std::size_t fade = 96;
    for (auto& channel : expected)
        for (std::size_t s = 0; s < 4; ++s)
            for (std::size_t left = 1; left <= fade; ++left)
                channel[s * quarter + strike - left] *=
                    static_cast<float>(left - 1) / static_cast<float>(left);
    CHECK(furthest(expected, 0, k.score(clicked(head, body, {0, .5, 1, 1.5}, {69, 60, 69, 72})),
                   48000) < 1e-5);

    // Two voices that overlap each keep their own lines: the sum of two lone strikes.
    const auto one = alone(k, clicked(head, body, {0}), "one");
    const auto both = alone(k, clicked(head, body, {0, .05}, {69, 72}), "both");
    const std::size_t lag = 1200;  // .05 beats at 120 bpm and 48 kHz
    double error = 0;
    for (std::size_t c = 0; c < 2; ++c)
        for (std::size_t n = 0; n < quarter; ++n) {
            const double sum = static_cast<double>(one[c][n]) +
                               (n >= lag ? static_cast<double>(one[c][n - lag]) : 0.0);
            error = std::max(error, std::abs(static_cast<double>(both[c][n]) - sum));
        }
    CHECK(error < 1e-5);
}

TEST_CASE("music component: delay maximums and voice layouts out of bounds are refused") {
    if (!fs::exists(kPlayer)) return;
    Studio k;
    const auto refused = [&](const std::string& source, std::string_view code = "music.limit") {
        INFO(source);
        auto keys = k.call("music.instrument", Value::object({{"source", source},
                                                              {"target", "track"},
                                                              {"instrument", "Velvet"},
                                                              {"length", 2}}));
        CHECK_FALSE(keys.ok());
        if (!keys.ok()) CHECK(keys.error().code == code);
        auto score = k.call(
            "music.preview",
            Value::object(
                {{"source", source}, {"length", 2}, {"preview", false}, {"include_audio", false}}));
        CHECK_FALSE(score.ok());
        if (!score.ok()) CHECK(score.error().code == code);
    };
    const auto accepted = [&](const std::string& source) {
        INFO(source);
        auto made = k.keys(source);
        k.mute(made["track"], true);
    };
    // A literal maximum of at most two seconds, in a component and in Lua.
    refused(clicked(echoing("Long", "delay(in, 0.1, 2.5)"), "Long(c)"), "music.component");
    refused(clicked(echoing("Long", "delay(in, 0.1, 2.0000001)"), "Long(c)"), "music.component");
    refused(clicked("", "delay(c, .1, 0, 2.5)"), "music.arguments");
    refused(clicked("", "delay(c, .1, {max = 2.5})"), "music.arguments");
    CHECK(k.definitions() == 0);
    accepted(clicked(echoing("Edge", "delay(in, 0.1, 2.0)"), "Edge(c)"));
    accepted(clicked("", "delay(c, .1, 0, 2)"));

    // One voice's lines together hold at most 8 s (3072000 samples at 384
    // kHz): any mix of maximums past it is refused, whichever language
    // declares them.
    const auto before = k.definitions();
    refused(clicked(echoing("Four",
                            "delay(in, 0.1, 2.0) + delay(in, 0.1, 2.0) + "
                            "delay(in, 0.1, 2.0) + delay(in, 0.1, 2.0)"),
                    "Four(c) + delay(c, .0005, 0, .001)"));
    refused(clicked("",
                    "delay(c, .1, 0, 2) + delay(c, .09, 0, 2) + delay(c, .08, 0, 2) + "
                    "delay(c, .07, 0, 2) + delay(c, .06, 0, .5)"));
    CHECK(k.definitions() == before);
    // 8 s in all still fits, split across both languages.
    accepted(clicked(echoing("Pair", "delay(in, 0.1, 2.0) + delay(in, 0.05, 2.0)"),
                     "Pair(delay(c, .1, 0, 2)) + delay(c, .2, {max = 2})"));
    // The bound is per voice: two voices may each come close to it.
    auto two = k.call("music.preview",
                      Value::object({{"source", kClick + "local c=click(velocity)\n"
                                                         "local a=instrument('A',delay(c,.1,0,2)"
                                                         "*oneshot(.2),{gain=1})\n"
                                                         "local b=instrument('B',delay(c,.2,0,2)"
                                                         "*oneshot(.2),{gain=1})\n"
                                                         "play(a,0,69,.1) play(b,0,69,.1)\n"},
                                     {"length", 2},
                                     {"preview", false},
                                     {"include_audio", false}}));
    CHECK(two.ok());
}

// The installed MusicVoice script of this studio that holds `needle`.
std::string installedScript(Studio& k, std::string_view needle) {
    std::string found;
    for (const auto& entry : fs::recursive_directory_iterator(k.app->scriptDir()))
        if (entry.is_regular_file() && entry.path().extension() == ".cpp") {
            auto text = requireValue(readTextFile(entry.path()));
            if (text.find(needle) != std::string::npos) found = std::move(text);
        }
    return found;
}

TEST_CASE("music component: long delay lines play live as in the score, from a per-voice pool") {
    if (!fs::exists(kPlayer)) return;
    // 3.5 s of maxima: past the first release's pool, so the instrument gets
    // one buffer per voice for its 8 voices. The echoes themselves are short
    // enough to hear inside the one-shot.
    const std::string body = "delay(c, .05, .5, 2) + delay(c, .07, {max = 1.5})";
    const auto source = clicked("", body, {0, .5, 1, 1.5}, {45, 69, 57, 69});
    for (int rate : {48000, 96000}) {
        CAPTURE(rate);
        const auto second = static_cast<std::size_t>(rate);
        Studio k(rate);
        const auto hit = dryHit(k);
        auto made = k.keys(source);
        const auto script = installedScript(k, "struct DelayPool");
        REQUIRE_FALSE(script.empty());
        CHECK(script.find("Array<ScratchBuffer<double>, 8> memory;") != std::string::npos);
        CHECK(script.find(".voices = 8};") != std::string::npos);
        CHECK(squeezed(script).find("integer(\"Voices\",1,8,8)") != std::string::npos);
        const auto played = k.mix("long");
        REQUIRE(played[0].size() == second);

        const auto length = static_cast<std::size_t>(.15 * rate);
        const auto expected = plus(echoes(.05 * rate, .5, length), echoes(.07 * rate, 0, length));
        CHECK(heardError(played, hit, expected) < 1e-6);
        const auto quarter = second / 4;
        for (std::size_t strike = 1; strike < 4; ++strike) {
            CAPTURE(strike);
            CHECK(furthest(played, strike * quarter, played, quarter) < 1e-6);
        }
        CHECK(furthest(played, 0, k.score(source), second) < 1e-5);

        // A real Script Player instance in the callback plays the same.
        DummyBackend backend{{.mode = DummyBackend::Mode::Manual, .captureFrames = 3 * 96000}};
        REQUIRE(k.app->startEngine(backend,
                                   {.sampleRate = static_cast<double>(rate), .blockSize = 128},
                                   {.anticipative = false}));
        k.run("transport.play");
        backend.run(static_cast<std::int64_t>(second / 128 + 100));
        const auto latency = k.app->engine()->outputLatency();
        k.app->stopEngine();
        CHECK(furthest(backend.capture().channels, latency, played, second) == 0);
        k.mute(made["track"], true);
    }
}

TEST_CASE("music component: a voice within the first release's delay bound keeps its pool") {
    if (!fs::exists(kPlayer)) return;
    Studio k;
    k.keys(clicked("", "delay(c, .1, 0, .25) + delay(c, .05, 0, .09)"));
    const auto script = installedScript(k, "struct DelayPool");
    REQUIRE_FALSE(script.empty());
    CHECK(script.find("Buffer<double> memory;") != std::string::npos);
    CHECK(script.find("Array<ScratchBuffer<double>") == std::string::npos);
    CHECK(script.find(".voices = 64};") != std::string::npos);
}

TEST_CASE("music component: a per-voice delay pool past the runtime's memory is refused, not dry") {
    if (!fs::exists(kPlayer)) return;
    // 8 s of lines for 64 voices at 384 kHz ask for about 1.57 GB: Script
    // Player refuses the prepare and reports it rather than playing dry.
    constexpr int kRate = 384000;
    Studio k(kRate);
    const std::string source =
        kClick +
        "local c=click(velocity)\n"
        "local v=instrument('Velvet',(delay(c,.01,0,2)+delay(c,.02,0,2)+delay(c,.03,0,2)+"
        "delay(c,.04,0,2))*oneshot(.2),{gain=1,voices=64})\n"
        "play(v,0,69,.1,{velocity=1,gain=1})\n";
    auto made = k.call("music.instrument", Value::object({{"source", source},
                                                          {"target", "track"},
                                                          {"instrument", "Velvet"},
                                                          {"length", 2},
                                                          {"copy_notes", true}}));
    REQUIRE(made.ok());
    const auto script = installedScript(k, "struct DelayPool");
    CHECK(script.find("Array<ScratchBuffer<double>, 64> memory;") != std::string::npos);
    DummyBackend backend{{.mode = DummyBackend::Mode::Manual, .captureFrames = kRate}};
    REQUIRE(k.app->startEngine(backend, {.sampleRate = kRate, .blockSize = 128},
                               {.anticipative = false}));
    k.run("transport.play");
    backend.run(64);
    auto described = k.run("fx.describe", Value::object({{"fx", (*made)["fx"]}}));
    k.app->stopEngine();
    INFO(json::writeCompact(described));
    bool memory = false;
    for (const auto& p : described["problems"].asArray())
        memory = memory || p.find("code")->asString() == "script.runtime.memory";
    CHECK(memory);
    CHECK(loudest(backend.capture().channels, 0, backend.capture().channels[0].size()) == 0);
}

TEST_CASE("music component: a delaying instrument file plays the same in another studio") {
    if (!fs::exists(kPlayer)) return;
    Folder shared;
    const auto path = shared.path / "Echoes.instrument";
    const auto head =
        echoing("Two", "delay(in, 20 / rate, 0.01) + 0.5 * delay(in, 30.5 / rate, 0.01, 0.25)");
    const std::string body = "stereo(delay(Two(c), .002, .5, .01), delay(c, .003, -.5, .05))";
    Sound reference;
    {
        Studio donor;
        auto made = donor.run("music.instrument", Value::object({{"source", clicked(head, body)},
                                                                 {"target", "track"},
                                                                 {"instrument", "Velvet"}}));
        donor.run("music.write",
                  Value::object({{"track", made["track"]},
                                 {"source", "note(0,69,.1,127) note(1,60,.1,127)"}}));
        reference = donor.mix("reference");
        REQUIRE(loudest(reference, 0, 12000) > .05);
        // Both strikes ring alike: each starts its lines empty.
        CHECK(furthest(reference, 24000, reference, 12000) < 1e-6);
        donor.run("music.instrument",
                  Value::object({{"fx", made["fx"]}, {"target", "file"}, {"path", path.string()}}));
    }
    REQUIRE(fs::exists(path));

    Studio clean;
    auto check = clean.run(
        "music.check", Value::object({{"voice_file", path.string()}, {"include_source", true}}));
    const auto text = check["source"].asString();
    CAPTURE(text);
    CHECK(squeezed(text).find("delay(") != std::string::npos);
    CHECK(text.find("play(") == std::string::npos);
    auto arrived = clean.run("music.instrument",
                             Value::object({{"voice_file", path.string()}, {"target", "track"}}));
    clean.run("music.write", Value::object({{"track", arrived["track"]},
                                            {"source", "note(0,69,.1,127) note(1,60,.1,127)"}}));
    CHECK(clean.mix("arrived") == reference);

    // The recovered program builds the same player again, at another rate too.
    clean.mute(arrived["track"], true);
    auto rebuilt =
        clean.run("music.instrument", Value::object({{"source", text}, {"target", "track"}}));
    CHECK(rebuilt["plugin"] == arrived["plugin"]);
    clean.run("music.write", Value::object({{"track", rebuilt["track"]},
                                            {"source", "note(0,69,.1,127) note(1,60,.1,127)"}}));
    CHECK(clean.mix("rebuilt") == reference);

    Studio faster(96000);
    auto there = faster.run("music.instrument",
                            Value::object({{"voice_file", path.string()}, {"target", "track"}}));
    faster.run("music.write", Value::object({{"track", there["track"]},
                                             {"source", "note(0,69,.1,127) note(1,60,.1,127)"}}));
    const auto fast = faster.mix("fast");
    REQUIRE(loudest(fast, 0, 24000) > .05);
    CHECK(furthest(fast, 48000, fast, 24000) < 1e-6);
}
}  // namespace
