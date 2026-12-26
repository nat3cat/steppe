// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The gain of a MIDI item, take and clip: on the velocities, or on the sound of an instrument that
// the take has for itself.
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include <algorithm>
#include <cmath>
#include <vector>

#include "launcher/clip_player_support.h"
#include "playback/plan_compile.h"

using namespace supple;
using namespace supple::engine;
using namespace clip_player_test;

namespace {
constexpr const char* kSine = R"({"track":"tr_1","plugin":"com.suppleaudio.test.sine"})";

float peak(const std::vector<float>& audio) {
    float top = 0;
    for (const float x : audio) top = std::max(top, std::abs(x));
    return top;
}
// The strengths of the notes that tr_1's items strike.
std::vector<double> strikes(const Project& p) {
    std::vector<double> out;
    for (const auto& e : detail::compileTrackEvents(p.app->head(), id("tr_1"), 0, 48000))
        if (e.event.kind == host::Event::Kind::NoteOn) out.push_back(e.event.velocity);
    return out;
}
double after(int velocity, double db) { return velocity * std::pow(10.0, db / 20) / 127; }
}  // namespace

TEST_CASE("the gain of a MIDI item and of its take is on its velocities") {
    Project p;
    p.run("item.add", R"({"track":"tr_1","notation":"voice a; 1: C4:q:100 E4:q:20 G4:h:127"})");
    CHECK(strikes(p) == std::vector<double>{100 / 127.0, 20 / 127.0, 1});
    p.run("item.set", R"({"item":"it_1","gain_db":-6})");
    p.run("take.set", R"({"take":"tk_1","gain_db":-2})");
    auto now = strikes(p);
    REQUIRE(now.size() == 3);
    CHECK(now[0] == doctest::Approx(after(100, -8)));
    CHECK(now[1] == doctest::Approx(after(20, -8)));
    // Not past the hardest, nor so soft that MIDI would read a note-off.
    p.run("item.set", R"({"item":"it_1","gain_db":24})");
    CHECK(strikes(p) == std::vector<double>{1, 1, 1});
    p.run("item.set", R"({"item":"it_1","gain_db":-90})");
    CHECK(strikes(p) == std::vector<double>{1 / 127.0, 1 / 127.0, 1 / 127.0});
    p.run("item.set", R"({"item":"it_1","gain_db":-150})");
    CHECK(strikes(p).empty());
}

TEST_CASE("a MIDI take's own instrument takes the gain on its sound, once") {
    Project p;
    p.run("item.add", R"({"track":"tr_1","notation":"voice a; 1: C4:w:100"})");
    SUBCASE("the track's instrument") { p.run("fx.add", kSine); }
    SUBCASE("the take's") {
        p.run("fx.add", R"({"take":"tk_1","plugin":"com.suppleaudio.test.sine"})");
    }
    const double whole = double(peak(p.render(1, {})));
    REQUIRE(whole > .1);
    p.run("item.set", R"({"item":"it_1","gain_db":-6})");
    CHECK(double(peak(p.render(1, {}))) ==
          doctest::Approx(whole * std::pow(10.0, -.3)).epsilon(.001));
}

TEST_CASE("a MIDI clip's gain is that of the item it is laid as") {
    Project p;
    p.run("clip.add",
          R"({"track":"tr_1","scene":"sc_1","notation":"voice a; 1: C4:h:100 G4:h:60"})");
    p.run("clip.set", R"({"clip":"cl_1","gain_db":-6})");
    SUBCASE("the track's instrument") { p.run("fx.add", kSine); }
    SUBCASE("the take's") {
        p.run("fx.add", R"({"take":"tk_1","plugin":"com.suppleaudio.test.sine"})");
    }
    const auto launched = p.render(2, {launch(0, "cl_1")});
    p.run("clip.set", R"({"clip":"cl_1","gain_db":0})");
    const double whole = double(peak(p.render(2, {launch(0, "cl_1")})));
    CHECK(double(peak(launched)) == doctest::Approx(whole * std::pow(10.0, -.3)).epsilon(.001));
    p.run("history.undo", "{}");
    p.run("item.add", R"({"track":"tr_1","position":0,"clip":"cl_1"})");
    // The launch fades a take with an instrument in, and its level is applied to
    // its audio, whose rounding may differ.
    const auto laid = p.render(2, {});
    double most = 0;
    for (std::size_t k = kFade; k < launched.size(); ++k)
        most = std::max(most, std::abs(double(laid[k]) - double(launched[k])));
    CHECK(most < 1e-7);
}
