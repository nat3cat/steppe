// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A captured scene plays what its section plays, wherever the section's edges cut the items and
// wherever in it they start.
#include <supple/model/clip_window.h>
#include <supple/model/schemas.h>

#include "clip_player_support.h"

using namespace clip_player_test;

namespace {

const model::Clip& clip(const Project& p, const char* name = "cl_1") {
    return *p.app->head().clips.find(id(name));
}

std::string items(const Project& p) {
    std::string out;
    for (const auto& e : p.app->head().items)
        out += e.id.str() + " " + std::to_string(e.rev) + "\n";
    return out;
}

double mostApart(const std::vector<float>& a, std::size_t aFrom, const std::vector<float>& b,
                 std::size_t bFrom, std::size_t n) {
    REQUIRE(a.size() >= aFrom + n);
    REQUIRE(b.size() >= bFrom + n);
    double most = 0;
    for (std::size_t k = 0; k < n; ++k)
        most = std::max(most, std::abs(double(a[aFrom + k]) - double(b[bFrom + k])));
    return most;
}

// The section from beat `start` to `end` as a scene: launched where the section starts it sounds as
// the section does.
void checkLaunched(Project& p, int start, int end, const std::vector<float>& arranged,
                   double tolerance = 0) {
    const json::Value region =
        p.runArgs("region.add", json::Value::object({{"start", start}, {"end", end}}));
    const std::string before = items(p);
    const json::Value captured = p.runArgs(
        "scene.capture", json::Value::object({{"region", region.find("id")->asString()}}));
    REQUIRE(captured.find("clips")->size() == 1);
    const std::string made = captured.find("clips")->at(0).find("clip")->asString();
    CHECK(items(p) == before);

    const std::size_t from = std::size_t(start * kBeat), n = std::size_t((end - start) * kBeat);
    CHECK(std::any_of(arranged.begin() + std::ptrdiff_t(from), arranged.end(),
                      [](float x) { return x != 0; }));
    // A launch fades audio in from the arrangement.
    const auto launched = p.render(end / 2.0, {launch(start * kBeat, made.c_str())});
    CHECK(mostApart(launched, from + kFade, arranged, from + kFade, n - kFade) <= tolerance);
}
// And so does the scene laid in bars of its own.
void checkCaptured(Project& p, int start, int end, double tolerance = 0) {
    const auto arranged = p.render(end / 2.0, {});
    checkLaunched(p, start, end, arranged, tolerance);
    const std::size_t from = std::size_t(start * kBeat), n = std::size_t((end - start) * kBeat);
    REQUIRE((end - start) % 4 == 0);
    auto lay = j(R"({"scene": "sc_3", "bar": 9})");
    lay["bars"] = (end - start) / 4;
    p.runArgs("scene.insert", lay);
    const auto laid = p.render(16 + (end - start) / 2.0, {});
    CHECK(mostApart(laid, 32 * kBeat, arranged, from, n) <= tolerance);
}

void addRamp(Project& p, double position, double seconds) {
    auto args = j(R"({"track": "tr_1"})");
    args["position"] = position;
    args["audio_file"] = p.ramp("ramp.wav", std::size_t(seconds * 48000)).string();
    p.runArgs("item.add", args);
}

}  // namespace

TEST_CASE(
    "a captured MIDI item that a section's edge cuts, or that starts later, plays as before") {
    Project p;
    p.run("fx.add", R"({"track": "tr_1", "plugin": "com.suppleaudio.test.sine"})");
    p.run("item.add", R"({"track": "tr_1", "position": 4,
        "notation": "voice bass; 1: C3:q E3:q G3:q C4:q | A3:q F3:q D3:h"})");
    SUBCASE("cut at the start") {
        checkCaptured(p, 6, 14);
        CHECK(clip(p).mode == model::ClipMode::Once);
        CHECK(clip(p).length == 6.0);
    }
    SUBCASE("cut at the end") {
        checkCaptured(p, 4, 8);
        CHECK(clip(p).mode == model::ClipMode::Loop);
    }
    SUBCASE("started before and ended after") { checkCaptured(p, 5, 9); }
    SUBCASE("started later: silent until then") {
        checkCaptured(p, 2, 10);
        CHECK(clip(p).mode == model::ClipMode::Loop);
        CHECK(clip(p).length == 8.0);
    }
    SUBCASE("started later, trimmed: what is before its start is not heard") {
        p.run("take.set", R"({"take": "tk_1", "start_offset": 2})");
        p.run("item.set", R"({"item": "it_1", "length": 6})");
        checkCaptured(p, 2, 10);
    }
    SUBCASE("looped, and started later") {
        p.run("item.set", R"({"item": "it_1", "loop": true, "length": 20})");
        checkCaptured(p, 2, 22);
    }
    SUBCASE("looped, and cut inside a pass") {
        p.run("item.set", R"({"item": "it_1", "loop": true, "length": 20})");
        checkCaptured(p, 7, 23);
        CHECK(clip(p).loop.on);
    }
}

TEST_CASE("a note that is held where the section starts is struck there") {
    Project p;
    p.run("item.add", R"({"track": "tr_1", "position": 0, "notation": "voice pad; 1: C3:w"})");
    p.run("region.add", R"({"start": 2, "end": 4})");
    p.run("scene.capture", R"({"region": "rg_1"})");
    const auto& s = p.app->head();
    const model::Take& take = *s.takes.find(clip(p).takes.front());
    std::vector<std::pair<double, double>> heard;
    model::clipWindow(s, clip(p), take)
        .eachNote(-take.startOffset, 4 - take.startOffset,
                  [&](int, double on, double off, double) { heard.emplace_back(on, off); });
    CHECK(heard == std::vector<std::pair<double, double>>{{0, 2}});
}

TEST_CASE("captured audio that a section's edge cuts, or that starts later, plays to the sample") {
    Project p;
    SUBCASE("cut at both edges") {
        addRamp(p, 1, 6);
        checkCaptured(p, 3, 11);
        CHECK(clip(p).mode == model::ClipMode::Loop);
    }
    SUBCASE("started later: silent until then") {
        addRamp(p, 6, 6);
        checkCaptured(p, 4, 12);
        CHECK(clip(p).length == doctest::Approx(4.0));
    }
    SUBCASE("started later, trimmed: what is before its start is not heard") {
        addRamp(p, 6, 6);
        p.run("take.set", R"({"take": "tk_1", "start_offset": 1.5})");
        SUBCASE("and plain") {}
        SUBCASE("and muted for a while by its own automation") {
            p.run("env.add", R"({"take": "tk_1", "param": "mute", "points": [
                {"beat": 0, "value": 0, "shape": "square"},
                {"beat": 1, "value": 1, "shape": "square"},
                {"beat": 2, "value": 0, "shape": "square"}]})");
        }
        checkCaptured(p, 4, 12);
    }
    SUBCASE("looped, and started later") {
        addRamp(p, 6, 1);
        p.run("item.set", R"({"item": "it_1", "loop": true, "length": 10})");
        checkCaptured(p, 4, 16);
    }
    SUBCASE("with a curve on its level and fades that are clear of the edges") {
        addRamp(p, 1, 6);
        p.run("item.set", R"({"item": "it_1", "fade_in": 0.5, "fade_out": 0.5})");
        p.run("env.add", R"({"take": "tk_1", "param": "volume",
            "points": [{"beat": 0, "value": 0}, {"beat": 12, "value": -12}]})");
        checkCaptured(p, 3, 11, 1e-7);
        CHECK(clip(p).fadeIn.length == 0);
        CHECK(clip(p).fadeOut.length == 0);
    }
    SUBCASE("in two pieces of one recording") {
        addRamp(p, 1, 6);
        p.run("item.split", R"({"item": "it_1", "at": 5})");
        checkCaptured(p, 3, 11);
        CHECK(p.app->head().clips.size() == 1);
    }
}

TEST_CASE("several MIDI items of a track are captured as one clip") {
    Project p;
    p.run("fx.add", R"({"track": "tr_1", "plugin": "com.suppleaudio.test.sine"})");
    p.run("item.add", R"({"track": "tr_1", "position": 2,
        "notation": "voice bass; 1: C3:q E3:q G3:q C4:q"})");
    p.run("item.add", R"({"track": "tr_1", "position": 7,
        "notation": "voice bass; 1: A3:q F3:q D3:h"})");
    p.run("item.add", R"({"track": "tr_1", "position": 12,
        "notation": "voice bass; 1: C4:w"})");
    SUBCASE("from a gap, with the last cut at the end") {}
    double tolerance = 0;
    SUBCASE("with gains of their own, which go into the velocities") {
        p.run("item.set", R"({"item": "it_2", "gain_db": -6})");
        tolerance = 1e-3;  // a velocity is a whole number
    }
    SUBCASE("without a muted one") {
        p.run("item.add", R"({"track": "tr_1", "position": 3,
            "notation": "voice bass; 1: B3:w"})");
        p.run("item.set", R"({"item": "it_4", "mute": true})");
    }
    checkCaptured(p, 1, 13, tolerance);
    CHECK(clip(p).mode == model::ClipMode::Loop);
}

TEST_CASE("items that no one clip plays alike are refused in one error that names them") {
    Project p;
    p.run("track.add", R"({"name": "Pad"})");
    addRamp(p, 0, 1);  // it_1
    addRamp(p, 4, 1);  // it_2
    auto other = j(R"({"track": "tr_2", "position": 2})");
    other["audio_file"] = p.ramp("pad.wav", 96000).string();
    p.runArgs("item.add", other);  // it_3, beats 2 to 6
    const auto refusal = [&](double start, double end) {
        const json::Value r =
            p.runArgs("region.add", json::Value::object({{"start", start}, {"end", end}}));
        const std::string before = model::serializeProject(p.app->head());
        auto result =
            p.bus->execute({"scene.capture",
                            json::Value::object({{"region", r.find("id")->asString()}}), kOrigin});
        REQUIRE_FALSE(result);
        CHECK(model::serializeProject(p.app->head()) == before);
        CHECK(result.error().path == "/args/region");
        return result.error();
    };
    const auto names = [](const Error& e, std::vector<const char*> ids) {
        return std::all_of(ids.begin(), ids.end(), [&](const char* text) {
            return e.message.find(text) != std::string::npos &&
                   e.hint.find(text) != std::string::npos;
        });
    };
    SUBCASE("two recordings on a track") {
        const Error e = refusal(0, 8);
        CHECK(e.code == "scene.capture.items");
        CHECK(names(e, {"it_1", "it_2"}));
    }
    SUBCASE("and a fade that would start inside the clip on another") {
        p.run("item.set", R"({"item": "it_3", "fade_in": 0.1})");
        const Error e = refusal(0, 8);
        CHECK(e.code == "scene.capture.items");
        CHECK(names(e, {"it_1", "it_2", "it_3"}));
    }
    SUBCASE("a fade that the section cuts") {
        p.run("item.set", R"({"item": "it_3", "fade_in": 1, "fade_out": 0.5})");
        CHECK(refusal(3, 4).code == "scene.capture.fade");
        p.run("item.set", R"({"item": "it_3", "fade_in": 0, "fade_out": 1.2})");
        CHECK(refusal(2, 4).code == "scene.capture.fade");
    }
    SUBCASE("effects of a take that would hear what the item leaves out") {
        p.run("take.set", R"({"take": "tk_3", "start_offset": 0.5})");
        p.run("fx.add", R"({"take": "tk_3", "plugin": "com.suppleaudio.test.sine"})");
        const Error e = refusal(1, 3);
        CHECK(e.code == "scene.capture.items");
        CHECK(names(e, {"it_3"}));
    }
}

TEST_CASE("a capture that shares MIDI shares it with a cut item, and writes merged notes anew") {
    Project p;
    p.run("item.add", R"({"track": "tr_1", "position": 0,
        "notation": "voice bass; 1: C3:q E3:q G3:q C4:q"})");
    p.run("region.add", R"({"start": 1, "end": 3})");
    p.run("scene.capture", R"({"region": "rg_1", "pooled": true})");
    const auto source = [&](model::Id take) { return *p.app->head().takes.find(take)->source; };
    CHECK(source(clip(p).takes.front()) == source(id("tk_1")));
    CHECK(p.app->head().midi.find(source(id("tk_1")))->pooled);

    p.run("item.add", R"({"track": "tr_1", "position": 4, "notation": "voice bass; 1: C3:w"})");
    p.run("region.add", R"({"start": 0, "end": 8})");
    p.run("scene.capture", R"({"region": "rg_2", "pooled": true})");
    const model::Id merged = source(clip(p, "cl_2").takes.front());
    CHECK(merged != source(id("tk_1")));
    CHECK_FALSE(p.app->head().midi.find(merged)->pooled);
    CHECK(p.app->head().midi.find(merged)->sequence.notes.size() == 5);
}

TEST_CASE("a captured item that follows the chords and starts later sounds as before") {
    Project p;
    p.run("fx.add", R"({"track": "tr_1", "plugin": "com.suppleaudio.test.sine"})");
    p.run("clip.add", R"({"track": "tr_1", "scene": "sc_1",
        "notation": "voice bass; 1: C3:q E3:q G3:q C4:q",
        "context": "1: key C major {C}:w"})");
    p.run("clip.set", R"({"clip": "cl_1", "follow": "chords"})");
    p.run("key.set", R"({"at": 0, "tonic": "C", "scale": "major"})");
    p.run("chord.set", R"({"at": 0, "symbol": "C"})");
    p.run("chord.set", R"({"at": 5, "symbol": "Fm"})");
    p.run("scene.insert", R"({"scene": "sc_1", "bar": 2, "bars": 1})");
    p.run("region.remove", R"({"id": "rg_1"})");
    SUBCASE("whole") {}
    SUBCASE("trimmed") { p.run("take.set", R"({"take": "tk_2", "start_offset": 1})"); }
    checkLaunched(p, 2, 10, p.render(5, {}));
    CHECK(clip(p, "cl_2").follow == model::ClipFollow::Chords);
}

TEST_CASE("a sweep of a plug-in with a scale of its own begins where the section cuts it") {
    Project p(std::vector<fs::path>{FIXTURE_VST3_PATH});
    p.run("item.add", R"({"track": "tr_1", "position": 0,
                          "notation": "voice bass; 1: C3:w | D3:w"})");
    p.run("fx.add", R"({"take": "tk_1", "plugin": "Test VST3 Stepped Echo"})");
    p.run("env.add", R"({"fx": "fx_1", "param": "Drive", "points": [{"beat": 0, "value": -24},
                                                                    {"beat": 8, "value": 24}]})");
    DummyBackend backend({.mode = DummyBackend::Mode::Manual});
    REQUIRE(p.app->startEngine(backend, {.sampleRate = 48000, .blockSize = 256}, {}));
    p.run("region.add", R"({"start": 2, "end": 8})");
    p.run("scene.capture", R"({"region": "rg_1"})");
    const model::Session s = p.app->head();
    p.app->stopEngine();
    const model::Id fx = s.takes.find(clip(p).takes.front())->chain.front();
    const auto lane = std::ranges::find_if(
        s.envelopes, [&](const auto& e) { return e.value->target.object == fx; });
    REQUIRE(lane != s.envelopes.end());
    const auto& points = (*lane).value->points;
    REQUIRE(points.size() == 2);
    // A quarter of the way up, of which the plug-in makes the cube.
    CHECK(points[0].pos == 0);
    CHECK(points[0].value == doctest::Approx(-24 + 48 * .25 * .25 * .25));
    CHECK(points[1].pos == doctest::Approx(6));
    CHECK(points[1].value == doctest::Approx(24));
}
