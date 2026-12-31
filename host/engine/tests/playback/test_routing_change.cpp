// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Edits of the ways a sound takes while it plays: tracks, sends, keys and effects that come and
// go. No click, and none of it where the sound stays.
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

#include "playback/playback_fixture.h"
#include "playback/playing_rig.h"

using namespace playing_rig;

namespace {
using Steps = std::vector<std::pair<const char*, const char*>>;
const double kHalf = std::pow(10, -6 / 20.);

// tr_1 plays the wave, tr_2 and tr_3 are busses. What is heard is `from` times it before the edit
// and `to` times it after.
struct Edit {
    const char* name;
    Steps before, edit;
    double from, to;
};

const Edit kEdits[] = {
    {"a track removed", {}, {{"track.remove", R"({"track": "tr_1"})"}}, 1, 0},
    {"a removed track brought back",
     {{"track.remove", R"({"track": "tr_1"})"}},
     {{"history.undo", "{}"}},
     0,
     1},
    {"a track's creation undone",
     {{"track.duplicate", R"({"tracks": ["tr_1"]})"}},
     {{"history.undo", "{}"}},
     2,
     1},
    {"a send added", {}, {{"route.add", R"({"from": "tr_1", "to": "tr_2"})"}}, 1, 2},
    {"a send removed",
     {{"route.add", R"({"from": "tr_1", "to": "tr_2"})"}},
     {{"route.remove", R"({"route": "sd_1"})"}},
     2,
     1},
    {"a send from before the fader to behind it",
     {{"track.set", R"({"track": "tr_1", "volume_db": -6})"},
      {"route.add", R"({"from": "tr_1", "to": "tr_2", "tap": "pre_fader"})"}},
     {{"route.set", R"({"route": "sd_1", "tap": "post_fader"})"}},
     1 + kHalf,
     2 * kHalf},
    {"a send to another track",
     {{"track.set", R"({"track": "tr_2", "volume_db": -6})"},
      {"route.add", R"({"from": "tr_1", "to": "tr_2"})"}},
     {{"route.set", R"({"route": "sd_1", "to": "tr_3"})"}},
     1 + kHalf,
     2},
    {"a send's polarity",
     {{"route.add", R"({"from": "tr_1", "to": "tr_2"})"}},
     {{"route.set", R"({"route": "sd_1", "phase_invert": true})"}},
     2,
     0},
    {"a send's channels",
     {{"route.add", R"({"from": "tr_1", "to": "tr_2"})"}},
     {{"route.set", R"({"route": "sd_1", "channels": {"from": [1], "to": [2]}})"}},
     2,
     1},
    {"the way to the parent taken away",
     {},
     {{"track.set", R"({"track": "tr_1", "parent_send": false})"}},
     1,
     0},
    {"a key added",
     {{"fx.add", R"({"track": "tr_2", "plugin": "Test Key Mix"})"}},
     {{"route.add", R"({"from": "tr_1", "fx": "fx_1"})"}},
     1,
     2},
    {"a key removed",
     {{"fx.add", R"({"track": "tr_2", "plugin": "Test Key Mix"})"},
      {"route.add", R"({"from": "tr_1", "fx": "fx_1"})"}},
     {{"route.remove", R"({"route": "sd_1"})"}},
     2,
     1},
    {"the level of a key whose pan is drawn",
     {{"fx.add", R"({"track": "tr_2", "plugin": "Test Key Mix"})"},
      {"route.add", R"({"from": "tr_1", "fx": "fx_1"})"},
      {"env.add", R"({"route": "sd_1", "param": "pan", "points": [{"beat": 0, "value": 0}]})"}},
     {{"route.set", R"({"route": "sd_1", "volume_db": -6})"}},
     2,
     1 + kHalf},
    // The effect's third channel, which the key brings, is what is heard besides.
    {"the level of a key's third channel",
     {{"track.set", R"({"track": "tr_2", "channels": 6})"},
      {"fx.add", R"({"track": "tr_2", "plugin": "Surround Key Mix"})"},
      {"fx.set", R"({"fx": "fx_1", "pins": {"in": [1, 2, 3], "out": [1, 2, 3]}})"},
      {"route.add", R"({"from": "tr_1", "fx": "fx_1", "channels": {"from": [1], "to": [3]}})"},
      {"route.add", R"({"from": "tr_2", "to": "tr_3", "channels": {"from": [3], "to": [1]}})"}},
     {{"route.set", R"({"route": "sd_1", "volume_db": -6})"}},
     2,
     1 + kHalf},
    {"one of two keys removed",
     {{"fx.add", R"({"track": "tr_2", "plugin": "Test Key Mix"})"},
      {"route.add", R"({"from": "tr_1", "fx": "fx_1"})"},
      {"route.add", R"({"from": "tr_1", "fx": "fx_1", "tap": "pre_fx"})"}},
     {{"route.remove", R"({"route": "sd_1"})"}},
     3,
     2},
    {"a keying track removed",
     {{"fx.add", R"({"track": "tr_2", "plugin": "Test Key Mix"})"},
      {"route.add", R"({"from": "tr_1", "fx": "fx_1"})"}},
     {{"track.remove", R"({"track": "tr_1"})"}},
     2,
     0},
    {"a track into a folder",
     {{"track.set", R"({"track": "tr_2", "volume_db": -6})"}},
     {{"track.move", R"({"track": "tr_1", "parent": "tr_2"})"}},
     1,
     kHalf},
    {"a track out of its folder",
     {{"track.set", R"({"track": "tr_2", "volume_db": -6})"},
      {"track.move", R"({"track": "tr_1", "parent": "tr_2"})"}},
     {{"track.move", R"({"track": "tr_1", "parent": "tr_0"})"}},
     kHalf,
     1},
    {"a folder's child removed",
     {{"track.set", R"({"track": "tr_2", "volume_db": -6})"},
      {"track.move", R"({"track": "tr_1", "parent": "tr_2"})"}},
     {{"track.remove", R"({"track": "tr_1"})"}},
     kHalf,
     0},
    {"a track into a folder at 0 dB",
     {},
     {{"track.move", R"({"track": "tr_1", "parent": "tr_2"})"}},
     1,
     1},
    {"a master with an output of its own removed",
     {{"track.add", R"({"type": "master"})"},
      {"track.set", R"({"track": "tr_4", "hw_output": [1, 2]})"},
      {"route.add", R"({"from": "tr_1", "to": "tr_4"})"}},
     {{"track.remove", R"({"track": "tr_4"})"}},
     2,
     1},
    {"a master's output",
     {{"track.add", R"({"type": "master"})"},
      {"track.set", R"({"track": "tr_4", "hw_output": [1, 2]})"},
      {"route.add", R"({"from": "tr_1", "to": "tr_4"})"}},
     {{"track.set", R"({"track": "tr_4", "hw_output": [3, 4]})"}},
     2,
     1},
    {"an effect added",
     {},
     {{"fx.add", R"({"track": "tr_1", "plugin": "Test Gain", "patch": {"params": {"gain": -6}}})"}},
     1,
     kHalf},
    {"an effect removed",
     {{"fx.add", R"({"track": "tr_1", "plugin": "Test Gain", "patch": {"params": {"gain": -6}}})"}},
     {{"fx.remove", R"({"fx": "fx_1"})"}},
     kHalf,
     1},
    {"the first of two effects removed",
     {{"fx.add", R"({"track": "tr_1", "plugin": "Test Gain", "patch": {"params": {"gain": -6}}})"},
      {"fx.add", R"({"track": "tr_1", "plugin": "Test Key Mix"})"}},
     {{"fx.remove", R"({"fx": "fx_1"})"}},
     2 * kHalf,
     2},
    {"an effect before another",
     {{"fx.add", R"({"track": "tr_1", "plugin": "Test Key Mix"})"}},
     {{"fx.add",
       R"({"track": "tr_1", "plugin": "Test Gain", "index": 0, "patch": {"params": {"gain": -6}}})"}},
     2,
     2 * kHalf},
    {"effects in another order",
     {{"fx.add", R"({"track": "tr_1", "plugin": "Test Gain", "patch": {"params": {"gain": -6}}})"},
      {"fx.add", R"({"track": "tr_1", "plugin": "Test Key Mix"})"}},
     {{"fx.move", R"({"fx": "fx_1", "index": 1})"}},
     2 * kHalf,
     2 * kHalf},
    {"an effect moved to another track",
     {{"fx.add", R"({"track": "tr_1", "plugin": "Test Gain", "patch": {"params": {"gain": -6}}})"}},
     {{"fx.move", R"({"fx": "fx_1", "track": "tr_2", "index": 0})"}},
     kHalf,
     1},
    {"an effect moved here from another track",
     {{"fx.add", R"({"track": "tr_2", "plugin": "Test Gain", "patch": {"params": {"gain": -6}}})"}},
     {{"fx.move", R"({"fx": "fx_1", "track": "tr_1", "index": 0})"}},
     1,
     kHalf},
    {"an effect on the master",
     {},
     {{"fx.add", R"({"track": "tr_0", "plugin": "Test Gain", "patch": {"params": {"gain": -6}}})"}},
     1,
     kHalf},
    {"an effect removed from the master",
     {{"fx.add", R"({"track": "tr_0", "plugin": "Test Gain", "patch": {"params": {"gain": -6}}})"}},
     {{"fx.remove", R"({"fx": "fx_1"})"}},
     kHalf,
     1},
};

// `live`: tr_1 is armed, for a keyboard that nobody plays. The plan of each step is taken before
// the next comes, all of them at one frame.
std::vector<float> heard(const EngineOptions& options, const Steps& before, const Steps& edit,
                         bool live = false) {
    Playing f;
    f.run("track.add", "{}");
    if (live)
        f.run("track.set",
              R"({"track": "tr_1", "record_midi": "Keyboard", "monitor": "on", "armed": true})");
    for (int i = 0; i < 2; ++i) f.run("track.add", R"({"type": "buss"})");
    f.add("tr_1", 0);
    const auto run = [&](const Steps& steps) {
        for (const auto& [name, args] : steps) {
            std::string text = args;  // its input is the first route then
            if (const auto at = text.find("sd_1"); live && at != text.npos) text[at + 3] = '2';
            f.run(name, text.c_str());
            if (f.app->engine()) f.settle();
        }
    };
    run(before);
    f.play(options);
    f.to(kSecond);
    run(edit);
    f.to(kSecond * 3 / 2);
    return f.stop();
}
}  // namespace

TEST_CASE("an edit of the ways a sound takes makes no step" * doctest::description("rt")) {
    // Where tr_1 is live, the busses are the renderer's until a way leads there.
    for (const EngineOptions& options : kExecutors)
        for (const bool live : {false, true})
            for (const Edit& edit : kEdits) {
                INFO(std::string(edit.name)
                     << ", anticipative " << options.anticipative << ", workers " << options.workers
                     << ", live " << live);
                const auto out = heard(options, edit.before, edit.edit, live);
                REQUIRE(out.size() >= std::size_t(kSecond * 3 / 2));
                const auto off = [&](std::int64_t i, double times) {
                    return std::fabs(double(out[std::size_t(i)]) -
                                     times * wave(double(i) / kSecond));
                };
                CHECK(off(kSecond - 1, edit.from) < 1e-3);
                CHECK(off(kSecond * 3 / 2 - 1, edit.to) < 1e-3);
                float step = 0;
                double beside = 0;
                for (std::int64_t i = kSecond / 2; i < kSecond * 3 / 2; ++i) {
                    step = std::max(step, std::fabs(out[std::size_t(i)] - out[std::size_t(i - 1)]));
                    const double at = wave(double(i) / kSecond);
                    const auto [low, high] = std::minmax({edit.from * at, edit.to * at});
                    beside = std::max({beside, low - double(out[std::size_t(i)]),
                                       double(out[std::size_t(i)]) - high});
                }
                CHECK(step < 0.5 * 1.6 / 144);  // 3 ms
                CHECK(beside < 1e-3);           // no dip on the way
            }
}

TEST_CASE("a send into a buss that was made just before makes no step" *
          doctest::description("rt")) {
    // Where tr_1 is live the renderer has nothing to play but the new buss, and that not yet. The
    // send waits there for the effect of tr_1, so what it brings begins amid what the buss plays.
    for (const EngineOptions& options : kExecutors)
        for (const bool live : {false, true}) {
            INFO("anticipative " << options.anticipative << ", workers " << options.workers
                                 << ", live " << live);
            const auto out =
                heard(options,
                      {{"track.remove", R"({"track": "tr_2"})"},
                       {"track.remove", R"({"track": "tr_3"})"},
                       {"fx.add", R"({"track": "tr_1", "plugin": "Test Gain",
                                      "patch": {"params": {"latency": "short"}}})"}},
                      {{"track.add", R"({"type": "buss"})"},
                       {"route.add", R"({"from": "tr_1", "to": "tr_4", "tap": "pre_fx"})"}},
                      live);
            CHECK(std::fabs(double(out.at(kSecond - 1)) - wave(1)) < 1e-3);
            CHECK(std::fabs(double(out.at(kSecond * 3 / 2 - 1)) - 2 * wave(1.5)) < 5e-3);
            float step = 0;
            for (std::size_t i = kSecond / 2; i < kSecond * 3 / 2; ++i)
                step = std::max(step, std::fabs(out[i] - out[i - 1]));
            CHECK(step < 0.5 * 1.6 / 144);
        }
}

TEST_CASE("a lane that comes or goes makes no step" * doctest::description("rt")) {
    const char* const down = R"({"track": "tr_1", "volume_db": -6})";
    const char* const lane =
        R"({"track": "tr_1", "param": "volume", "points": [{"beat": 0, "value": -6}]})";
    const char* const pan =
        R"({"track": "tr_1", "param": "pan", "points": [{"beat": 0, "value": 0}]})";
    const Edit edits[] = {
        {"a lane at another level than the fader", {}, {{"env.add", lane}}, 1, kHalf},
        {"its end", {{"env.add", lane}}, {{"env.remove", R"({"env": "en_1"})"}}, kHalf, 1},
        // The fader is still on its way when the lane takes it.
        {"a fader and at once its lane", {}, {{"track.set", down}, {"env.add", lane}}, 1, kHalf},
        {"a lane of the mute",
         {},
         {{"env.add",
           R"({"track": "tr_1", "param": "mute", "points": [{"beat": 0, "value": 1}]})"}},
         1,
         0},
        {"a lane of a send",
         {{"route.add", R"({"from": "tr_1", "to": "tr_2"})"}},
         {{"env.add",
           R"({"route": "sd_1", "param": "volume", "points": [{"beat": 0, "value": -6}]})"}},
         2,
         1 + kHalf},
        {"other values in a lane",
         {{"env.add", R"({"track": "tr_1", "param": "volume", "points": [
             {"beat": 0, "value": -6}, {"beat": 9, "value": -6}]})"}},
         {{"env.points.set", R"({"env": "en_1", "points": [
             {"beat": 0, "value": 0}, {"beat": 9, "value": 0}]})"}},
         kHalf,
         1},
        {"other values where the song is, at once after an edit elsewhere",
         {{"env.add", R"({"track": "tr_1", "param": "volume", "points": [
             {"beat": 0, "value": 0}, {"beat": 1, "value": 0}, {"beat": 9, "value": 0}]})"}},
         {{"env.points.set", R"({"env": "en_1", "points": [
             {"beat": 0, "value": 0}, {"beat": 1, "value": 0}, {"beat": 9, "value": 0},
             {"beat": 12, "value": -3}]})"},
          {"env.points.set", R"({"env": "en_1", "points": [
             {"beat": 0, "value": 0}, {"beat": 1, "value": 0}, {"beat": 1.5, "value": -6},
             {"beat": 9, "value": -6}]})"}},
         1,
         kHalf},
        {"the fader of a track whose pan is drawn",
         {{"env.add", pan}},
         {{"track.set", down}},
         1,
         kHalf},
        {"a send whose pan is drawn",
         {{"route.add", R"({"from": "tr_1", "to": "tr_2"})"},
          {"env.add", R"({"route": "sd_1", "param": "pan", "points": [{"beat": 0, "value": 0}]})"}},
         {{"route.set", R"({"route": "sd_1", "volume_db": -6})"}},
         2,
         1 + kHalf},
    };
    for (const EngineOptions& options : kExecutors)
        for (const Edit& edit : edits) {
            INFO(std::string(edit.name)
                 << ", anticipative " << options.anticipative << ", workers " << options.workers);
            const auto out = heard(options, edit.before, edit.edit);
            const auto off = [&](std::int64_t i, double times) {
                return std::fabs(double(out.at(std::size_t(i))) -
                                 times * wave(double(i) / kSecond));
            };
            CHECK(off(kSecond - 1, edit.from) < 1e-3);
            CHECK(off(kSecond * 3 / 2 - 1, edit.to) < 1e-3);
            float step = 0;
            for (std::size_t i = kSecond / 2; i < kSecond * 3 / 2; ++i)
                step = std::max(step, std::fabs(out[i] - out[i - 1]));
            CHECK(step < 0.5 * 1.6 / 480);  // 10 ms
        }
}

TEST_CASE("a lane that is drawn as it once was makes no step" * doctest::description("rt")) {
    // The edit is ahead of the song, and undone after the song has come to it.
    for (const EngineOptions& options : kExecutors) {
        INFO("anticipative " << options.anticipative << ", workers " << options.workers);
        Playing f;
        f.run("track.add", "{}");
        f.add("tr_1", 0);
        f.run("env.add", R"({"track": "tr_1", "param": "volume", "points": [
            {"beat": 0, "value": 0}, {"beat": 1.5, "value": 0}, {"beat": 9, "value": 0}]})");
        f.play(options);
        f.to(kSecond / 2);
        f.run("env.points.set", R"({"env": "en_1", "points": [
            {"beat": 0, "value": 0}, {"beat": 1.5, "value": 0}, {"beat": 1.75, "value": -6},
            {"beat": 9, "value": -6}]})");
        f.settle();
        f.to(kSecond);
        f.run("history.undo", "{}");
        f.settle();
        f.to(kSecond * 3 / 2);
        const auto out = f.stop();
        const auto off = [&](std::int64_t i, double times) {
            return std::fabs(double(out.at(std::size_t(i))) - times * wave(double(i) / kSecond));
        };
        CHECK(off(kSecond - 1, kHalf) < 1e-3);
        CHECK(off(kSecond * 3 / 2 - 1, 1) < 1e-3);
        float step = 0;
        for (std::size_t i = kSecond / 4; i < kSecond * 3 / 2; ++i)
            step = std::max(step, std::fabs(out[i] - out[i - 1]));
        CHECK(step < 0.5 * 1.6 / 480);  // 10 ms
    }
}

TEST_CASE("an edit of ways that nothing takes is not heard" * doctest::description("rt")) {
    // tr_2, tr_3 and what is made here are silent, and an effect at 0 dB changes nothing.
    const Edit edits[] = {
        {"a silent track",
         {},
         {{"track.add", "{}"}, {"track.remove", R"({"track": "tr_2"})"}},
         1,
         1},
        {"its order", {}, {{"track.move", R"({"track": "tr_1", "index": 1})"}}, 1, 1},
        {"a silent send",
         {},
         {{"route.add", R"({"from": "tr_2", "to": "tr_3"})"},
          {"route.remove", R"({"route": "sd_1"})"}},
         1,
         1},
        {"a muted send",
         {},
         {{"route.add", R"({"from": "tr_1", "to": "tr_3", "mute": true})"},
          {"route.remove", R"({"route": "sd_1"})"}},
         1,
         1},
        {"a silent key",
         {{"fx.add", R"({"track": "tr_1", "plugin": "Test Key Mix"})"},
          {"route.add", R"({"from": "tr_2", "fx": "fx_1"})"}},
         {{"route.add", R"({"from": "tr_3", "fx": "fx_1"})"},
          {"route.remove", R"({"route": "sd_1"})"}},
         1,
         1},
        {"effects of a silent track",
         {{"fx.add", R"({"track": "tr_2", "plugin": "Test Gain"})"}},
         {{"fx.add", R"({"track": "tr_2", "plugin": "Test Gain"})"},
          {"fx.remove", R"({"fx": "fx_1"})"}},
         1,
         1},
        {"an effect at 0 dB",
         {},
         {{"fx.add", R"({"track": "tr_1", "plugin": "Test Gain"})"},
          {"fx.remove", R"({"fx": "fx_1"})"}},
         1,
         1},
        {"a folder at 0 dB", {}, {{"track.move", R"({"track": "tr_3", "parent": "tr_2"})"}}, 1, 1},
        {"a silent child",
         {{"track.move", R"({"track": "tr_1", "parent": "tr_2"})"},
          {"track.move", R"({"track": "tr_3", "parent": "tr_2"})"}},
         {{"track.move", R"({"track": "tr_3", "parent": "tr_0"})"},
          {"track.remove", R"({"track": "tr_3"})"}},
         1,
         1},
    };
    for (const EngineOptions& options : kExecutors)
        for (const Edit& edit : edits) {
            INFO(std::string(edit.name)
                 << ", anticipative " << options.anticipative << ", workers " << options.workers);
            const auto plain = heard(options, edit.before, {});
            const auto edited = heard(options, edit.before, edit.edit);
            REQUIRE(plain.size() == edited.size());
            CHECK((plain == edited));  // too long to print
        }
}

TEST_CASE("a wet level that is set fades alike, whatever plan has it" *
          doctest::description("rt")) {
    // It has an envelope of one point, which moves with it: the running plan takes the level as a
    // hand's, and the next has a curve that stands elsewhere.
    for (const EngineOptions& options : kExecutors) {
        INFO("anticipative " << options.anticipative << ", workers " << options.workers);
        const auto played = [&](const Steps& edit) {
            Playing f;
            f.run("track.add", "{}");
            f.add("tr_1", 0);
            f.run("fx.add", R"({"track": "tr_1", "plugin": "Test Key Mix"})");
            f.run("env.add", R"({"fx": "fx_1", "param": "host.wet",
                                 "points": [{"beat": 0, "value": 85}]})");
            f.play(options);
            f.to(kSecond);
            // The renderer is as far as it goes, so that all of it comes at one frame.
            engine_fixture::settle(*f.app->engine());
            for (const auto& [name, args] : edit) f.run(name, args);
            f.settle();
            f.to(kSecond * 3 / 2);
            return f.stop();
        };
        const std::pair<const char*, const char*> set = {"fx.set", R"({"fx": "fx_1", "wet": 50})"};
        const auto plain = played({set});
        CHECK((plain != played({})));
        CHECK((plain == played({set, {"track.add", "{}"}})));  // too long to print
    }
}

TEST_CASE("an edit elsewhere on a lane is not heard" * doctest::description("rt")) {
    const Steps drawn = {{"route.add", R"({"from": "tr_1", "to": "tr_2"})"},
                         {"env.add", R"({"track": "tr_1", "param": "volume", "points": [
                             {"beat": 0, "value": -40}, {"beat": 5, "value": 0}]})"},
                         {"env.add", R"({"route": "sd_1", "param": "pan", "points": [
                             {"beat": 0, "value": -100}, {"beat": 5, "value": 100}]})"}};
    const Steps edit = {{"env.points.set", R"({"env": "en_1", "points": [
                             {"beat": 0, "value": -40}, {"beat": 5, "value": 0},
                             {"beat": 7, "value": -9}]})"},
                        {"env.points.set", R"({"env": "en_2", "points": [
                             {"beat": 0, "value": -100}, {"beat": 5, "value": 100},
                             {"beat": 7, "value": 0}]})"}};
    for (const EngineOptions& options : kExecutors)
        CHECK(heard(options, drawn, edit) == heard(options, drawn, {}));
}

TEST_CASE("an effect with latency comes and goes without a step" * doctest::description("rt")) {
    // tr_1 plays the wave and tr_2 a copy of it, which every latency on tr_1 has to stay in time
    // with.
    for (const EngineOptions& options : kExecutors)
        for (const bool added : {true, false})
            for (const char* track : {"tr_1", "tr_0", "tr_3"}) {
                INFO(std::string(added ? "added to " : "removed from ")
                     << std::string(track) << ", anticipative " << options.anticipative
                     << ", workers " << options.workers);
                Playing f;
                for (int i = 0; i < 3; ++i) f.run("track.add", "{}");
                f.add("tr_1", 0);
                f.add("tr_2", 0);
                f.run("track.set", R"({"track": "tr_3", "type": "buss"})");
                f.run("track.move", R"({"track": "tr_1", "parent": "tr_3"})");
                const std::string add =
                    std::string(R"({"plugin": "Test Gain", "patch": {"params": {"gain": 0,
                                    "latency": "short"}}, "track": ")") +
                    track + "\"}";
                if (!added) f.run("fx.add", add);
                f.play(options);
                f.to(kSecond);
                if (added)
                    f.run("fx.add", add);
                else
                    f.run("fx.remove", R"({"fx": "fx_1"})");
                f.settle();
                f.to(kSecond * 3 / 2);
                const auto out = f.stop();
                const auto off = [&](std::int64_t i) {
                    return std::fabs(double(out.at(std::size_t(i))) -
                                     2 * wave(double(i) / kSecond));
                };
                CHECK(off(kSecond - 1) < 5e-3);  // the master's own latency is heard later
                CHECK(off(kSecond * 3 / 2 - 1) < 5e-3);
                float step = 0;
                for (std::size_t i = kSecond / 2; i < kSecond * 3 / 2; ++i)
                    step = std::max(step, std::fabs(out[i] - out[i - 1]));
                CHECK(step < 0.5 * 1.6 / 144);
            }
}

TEST_CASE("effects of different latency come beside each other without a step" *
          doctest::description("rt")) {
    // What each had before waits, or no longer does, as long as it is quicker than the slowest.
    struct Group {
        bool first, second;  // fx_2 is beside fx_1, before the edit and from it on
        bool third[2];       // and fx_3 beside those
        double from, to;
    };
    for (const EngineOptions& options : kExecutors)
        for (const bool slowFirst : {true, false})
            for (const Group& group : {Group{false, true, {false, false}, kHalf, 1 + kHalf},
                                       Group{true, false, {false, false}, 1 + kHalf, kHalf},
                                       Group{true, true, {false, true}, 1 + kHalf, 2 + kHalf},
                                       Group{true, true, {true, false}, 2 + kHalf, 1 + kHalf}}) {
                INFO("anticipative " << options.anticipative << ", workers " << options.workers
                                     << ", the first is the slowest " << slowFirst << ", from "
                                     << group.from << " to " << group.to);
                Playing f;
                f.run("track.add", "{}");
                f.add("tr_1", 0);
                const char* const latency[] = {"short", "short", "none"};
                for (int i = 0; i < 3; ++i)
                    f.run("fx.add", std::string(R"({"track": "tr_1", "plugin": "Test Gain",
                                          "patch": {"params": {"gain": )") +
                                        (i == 0 ? "-6" : "0") + R"(, "latency": ")" + latency[i] +
                                        "\"}}}");
                f.run("fx.set", slowFirst ? R"({"fx": "fx_1", "oversampling": 2})"
                                          : R"({"fx": "fx_2", "oversampling": 2})");
                const auto beside = [&](const char* fx, bool is) {
                    f.run("fx.set", std::string(R"({"fx": ")") + fx + R"(", "parallel": )" +
                                        (is ? "true}" : "false}"));
                };
                if (group.first) beside("fx_2", true);
                if (group.third[0]) beside("fx_3", true);
                f.play(options);
                f.to(kSecond);
                if (group.first != group.second) beside("fx_2", group.second);
                if (group.third[0] != group.third[1]) beside("fx_3", group.third[1]);
                f.settle();
                f.to(kSecond * 3 / 2);
                const auto out = f.stop();
                const auto off = [&](std::int64_t i, double times) {
                    return std::fabs(double(out.at(std::size_t(i))) -
                                     times * wave(double(i) / kSecond));
                };
                CHECK(off(kSecond - 1, group.from) < 1e-2);  // (the latency is heard later)
                CHECK(off(kSecond * 3 / 2 - 1, group.to) < 1e-2);
                float step = 0;
                for (std::size_t i = kSecond / 2; i < kSecond * 3 / 2; ++i)
                    step = std::max(step, std::fabs(out[i] - out[i - 1]));
                CHECK(step < 0.5 * 1.6 / 144);
            }
}

TEST_CASE("an effect that starts again with another latency makes no step" *
          doctest::description("rt")) {
    // It is taken out for that, and what it hears passes by it meanwhile. tr_2 has to stay in time.
    // Or it had that latency, and only starts again.
    for (const EngineOptions& options : kExecutors)
        for (const bool had : {false, true})
            for (const char* on :
                 {R"("track": "tr_1")", R"("track": "tr_0")", R"("take": "tk_1")"}) {
                INFO(std::string(on) << ", anticipative " << options.anticipative << ", workers "
                                     << options.workers << ", had " << had);
                Playing f;
                for (int i = 0; i < 2; ++i) f.run("track.add", "{}");
                f.add("tr_1", 0);
                f.add("tr_2", 0);
                f.run(
                    "fx.add",
                    std::string(R"({"plugin": "Test Gain", "patch": {"params": {"gain": -6}}, )") +
                        on + "}");
                const auto late = [&](const char* choice) {
                    f.run("fx.patch.merge",
                          std::string(R"({"fx": "fx_1", "patch": {"params": {"latency": ")") +
                              choice + "\"}}}");
                };
                if (had) late("short");
                f.play(options);
                f.to(kSecond);
                if (had) late("none");
                late("short");
                for (int i = 0; i < 4; ++i) {
                    f.app->tick();
                    f.settle();
                    f.to((f.backend.cycles() + 4) * kBlock);
                }
                f.to(kSecond * 3 / 2);
                const auto out = f.stop();
                const double times =
                    std::string(on).find("tr_0") == std::string::npos ? 1 + kHalf : 2 * kHalf;
                for (const std::int64_t i : {kSecond - 1, kSecond * 3 / 2 - 1})
                    CHECK(std::fabs(double(out.at(std::size_t(i))) -
                                    times * wave(double(i) / kSecond)) < 5e-3);
                float step = 0;
                for (std::size_t i = kSecond / 2; i < kSecond * 3 / 2; ++i)
                    step = std::max(step, std::fabs(out[i] - out[i - 1]));
                CHECK(step < 0.5 * 1.6 / 144);
            }
}

TEST_CASE("a rack comes and goes without a step" * doctest::description("rt")) {
    // Two modules, each of which plays a constant into the rack's Out.
    const Steps rack = {
        {"rack.add", R"({"track": "tr_1"})"},
        {"module.add", R"({"rack": "rk_1", "type": "affine", "params": {"bias_a": 1}})"},
        {"module.add", R"({"rack": "rk_1", "type": "affine", "params": {"bias_a": 0.5}})"},
        {"cable.add", R"({"from": "mo_2.out_a", "to": "mo_1.l"})"},
        {"cable.add", R"({"from": "mo_3.out_a", "to": "mo_1.l"})"}};
    struct Edit {
        const char* name;
        Steps edit;
        double from, to;  // times what both modules play
    };
    const Edit edits[] = {
        {"the rack removed", {{"rack.remove", R"({"rack": "rk_1"})"}}, 1, 0},
        {"brought back", {{"history.undo", "{}"}}, 0, 1},
        {"its track removed", {{"track.remove", R"({"track": "tr_1"})"}}, 1, 0},
        {"a cable removed", {{"cable.remove", R"({"cable": "cb_2"})"}}, 1, 2 / 3.},
        {"a module removed", {{"module.remove", R"({"module": "mo_2"})"}}, 1, 1 / 3.},
        {"nothing", {{"module.add", R"({"rack": "rk_1", "type": "affine"})"}}, 1, 1},
    };
    for (const EngineOptions& options : kExecutors)
        for (const Edit& edit : edits) {
            INFO(std::string(edit.name)
                 << ", anticipative " << options.anticipative << ", workers " << options.workers);
            Playing f;
            f.run("track.add", "{}");
            for (const auto& [name, args] : rack) f.run(name, args);
            if (edit.from == 0) f.run("rack.remove", R"({"rack": "rk_1"})");
            f.play(options);
            f.to(kSecond);
            for (const auto& [name, args] : edit.edit) f.run(name, args);
            f.settle();
            f.to(kSecond * 3 / 2);
            const auto out = f.stop();
            const double before = double(out.at(std::size_t(kSecond - 1))),
                         after = double(out.at(std::size_t(kSecond * 3 / 2 - 1)));
            const double both = edit.from == 0 ? after : before;
            REQUIRE(both > 0.1);
            CHECK(before == doctest::Approx(edit.from * both));
            CHECK(after == doctest::Approx(edit.to * both));
            float step = 0;
            for (std::size_t i = kSecond / 2; i < kSecond * 3 / 2; ++i)
                step = std::max(step, std::fabs(out[i] - out[i - 1]));
            CHECK(step <= both * 1.6 / 144);
        }
}

TEST_CASE("a patch that is edited while its rack plays makes no step" *
          doctest::description("rt")) {
    // What comes out of the rack waits for a late effect on another track: an edit of the patch is
    // heard that much later. Its plug-in starts again with a latency.
    const Edit edits[] = {
        {"a cable removed", {}, {{"cable.remove", R"({"cable": "cb_1"})"}}, 1 + kHalf, 1},
        {"another latency",
         {},
         {{"fx.patch.merge", R"({"fx": "fx_1", "patch": {"params": {"latency": "short"}}})"}},
         1 + kHalf,
         1 + kHalf},
        {"the plug-in offline",
         {},
         {{"fx.set", R"({"fx": "fx_1", "offline": true})"}},
         1 + kHalf,
         2},
        {"the plug-in back",
         {{"fx.set", R"({"fx": "fx_1", "offline": true})"}},
         {{"fx.set", R"({"fx": "fx_1", "offline": false})"}},
         2,
         1 + kHalf},
    };
    for (const EngineOptions& options : kExecutors)
        for (const bool waits : {false, true})
            for (const Edit& edit : edits) {
                INFO(std::string(edit.name)
                     << ", anticipative " << options.anticipative << ", workers " << options.workers
                     << ", waits " << waits);
                Playing f;
                for (int i = 0; i < 3; ++i) f.run("track.add", "{}");
                f.add("tr_1", 0);
                for (const auto& [name, args] : Steps{
                         {"rack.add", R"({"track": "tr_2"})"},
                         {"module.add", R"({"rack": "rk_1", "type": "in"})"},
                         {"module.add", R"({"rack": "rk_1", "plugin": "Test Gain"})"},
                         {"fx.patch.merge", R"({"fx": "fx_1", "patch": {"params": {"gain": -6}}})"},
                         {"route.add", R"({"from": "tr_1", "to": {"module": "mo_2"}})"},
                         {"cable.add", R"({"from": "mo_2.l", "to": "mo_3.in_l"})"},
                         {"cable.add", R"({"from": "mo_2.r", "to": "mo_3.in_r"})"},
                         {"cable.add", R"({"from": "mo_3.out_l", "to": "mo_1.l"})"},
                         {"cable.add", R"({"from": "mo_3.out_r", "to": "mo_1.r"})"}})
                    f.run(name, args);
                if (waits)
                    f.run("fx.add", R"({"track": "tr_3", "plugin": "Test Gain",
                                        "patch": {"params": {"latency": "short"}}})");
                for (const auto& [name, args] : edit.before) f.run(name, args);
                f.play(options);
                f.to(kSecond);
                for (const auto& [name, args] : edit.edit) f.run(name, args);
                for (int i = 0; i < 4; ++i) {
                    f.app->tick();
                    f.settle();
                    f.to((f.backend.cycles() + 4) * kBlock);
                }
                f.to(kSecond * 3 / 2);
                const auto out = f.stop();
                const auto off = [&](std::int64_t i, double times) {
                    return std::fabs(double(out.at(std::size_t(i))) -
                                     times * wave(double(i) / kSecond));
                };
                CHECK(off(kSecond - 1, edit.from) < 5e-3);
                CHECK(off(kSecond * 3 / 2 - 1, edit.to) < 5e-3);
                float step = 0;
                for (std::size_t i = kSecond / 2; i < kSecond * 3 / 2; ++i)
                    step = std::max(step, std::fabs(out[i] - out[i - 1]));
                CHECK(step < 0.5 * 1.6 / 144);
            }
}

TEST_CASE("a rack's plug-in that starts again, and what waits for it, make no step" *
          doctest::description("rt")) {
    // The one before it is late too, so it is heard again before all that the rack takes has gone
    // by. Beside it the same goes through an Align module, whose lane waits longer from then on.
    for (const EngineOptions& options : kExecutors)
        for (const bool aligned : {false, true})
            for (const bool later : {true, false}) {
                INFO((aligned ? "aligned" : "itself")
                     << (later ? ", later" : ", no longer") << ", anticipative "
                     << options.anticipative << ", workers " << options.workers);
                Playing f;
                for (int i = 0; i < 2; ++i) f.run("track.add", "{}");
                f.add("tr_1", 0);
                const char* const late =
                    R"({"fx": "fx_1", "patch": {"params": {"latency": "short"}}})";
                const char* const other =
                    R"({"fx": "fx_2", "patch": {"params": {"latency": "short"}}})";
                for (const auto& [name, args] :
                     Steps{{"rack.add", R"({"track": "tr_2"})"},
                           {"module.add", R"({"rack": "rk_1", "type": "in"})"},
                           {"module.add", R"({"rack": "rk_1", "plugin": "Test Gain"})"},
                           {"module.add", R"({"rack": "rk_1", "plugin": "Test Gain"})"},
                           {"module.add", R"({"rack": "rk_1", "type": "align"})"},
                           {"fx.patch.merge", late},
                           {"route.add", R"({"from": "tr_1", "to": {"module": "mo_2"}})"},
                           {"track.set", R"({"track": "tr_1", "parent_send": false})"},
                           {"cable.add", R"({"from": "mo_2.l", "to": "mo_3.in_l"})"},
                           {"cable.add", R"({"from": "mo_3.out_l", "to": "mo_4.in_l"})"},
                           {"cable.add", R"({"from": "mo_4.out_l", "to": "mo_5.in_1"})"},
                           {"cable.add", R"({"from": "mo_3.out_l", "to": "mo_5.in_2"})"}})
                    f.run(name, args);
                f.run("cable.add", aligned ? R"({"from": "mo_5.out_2", "to": "mo_1.l"})"
                                           : R"({"from": "mo_5.out_1", "to": "mo_1.l"})");
                if (!later) f.run("fx.patch.merge", other);
                f.play(options);
                f.to(kSecond / 4);
                f.run(
                    "fx.patch.merge",
                    later ? other : R"({"fx": "fx_2", "patch": {"params": {"latency": "none"}}})");
                for (int i = 0; i < 4; ++i) {
                    f.app->tick();
                    f.settle();
                    f.to((f.backend.cycles() + 4) * kBlock);
                }
                f.to(kSecond * 3 / 4);
                const auto out = f.stop();
                for (const std::int64_t i : {kSecond / 4 - 1, kSecond * 3 / 4 - 1})
                    CHECK(std::fabs(double(out.at(std::size_t(i))) - wave(double(i) / kSecond)) <
                          5e-3);
                float step = 0;
                for (std::size_t i = kSecond / 8; i < kSecond * 3 / 4; ++i)
                    step = std::max(step, std::fabs(out[i] - out[i - 1]));
                CHECK(step < 0.25 * 1.7 / 144);
            }
}

TEST_CASE("a send to another place in the same rack makes no step" * doctest::description("rt")) {
    // Each In has an output channel of its own, so that the one that goes does not hide behind the
    // one that comes.
    const Steps rack = {{"rack.add", R"({"track": "tr_2"})"},
                        {"module.add", R"({"rack": "rk_1", "type": "in"})"},
                        {"module.add", R"({"rack": "rk_1", "type": "in"})"},
                        {"module.add", R"({"rack": "rk_1", "type": "notes"})"},
                        {"cable.add", R"({"from": "mo_2.l", "to": "mo_1.l"})"},
                        {"cable.add", R"({"from": "mo_3.l", "to": "mo_1.r"})"},
                        {"track.set", R"({"track": "tr_1", "parent_send": false})"},
                        {"route.add", R"({"from": "tr_1", "to": "mo_2"})"}};
    const char* const first = R"({"route": "sd_2", "to": "mo_2"})";
    const char* const second = R"({"route": "sd_2", "to": "mo_3"})";
    const char* const notes = R"({"route": "sd_2", "to": "mo_4", "midi": {}})";
    struct Edit {
        const char* name;
        Steps before, edit;
        double from[2], to[2];  // left and right, times the wave
    };
    const Edit edits[] = {
        {"to the second In", {}, {{"route.set", second}}, {1, 0}, {0, 1}},
        {"back by undo", {{"route.set", second}}, {{"history.undo", "{}"}}, {0, 1}, {1, 0}},
        {"to the Notes", {}, {{"route.set", notes}}, {1, 0}, {0, 0}},
        {"back from them", {{"route.set", notes}}, {{"history.undo", "{}"}}, {0, 0}, {1, 0}},
        {"to where it goes already", {}, {{"route.set", first}}, {1, 0}, {1, 0}},
    };
    for (const EngineOptions& options : kExecutors)
        for (const Edit& edit : edits) {
            INFO(std::string(edit.name)
                 << ", anticipative " << options.anticipative << ", workers " << options.workers);
            Playing f;
            f.run("track.add", "{}");
            f.run("track.add", "{}");
            f.add("tr_1", 0);
            for (const auto& [name, args] : rack) f.run(name, args);
            for (const auto& [name, args] : edit.before) f.run(name, args);
            f.play(options);
            f.to(kSecond);
            for (const auto& [name, args] : edit.edit) f.run(name, args);
            f.settle();
            f.to(kSecond * 3 / 2);
            f.stop();
            const auto heard = f.backend.capture();
            for (const std::size_t side : {0u, 1u}) {
                INFO("side " << side);
                const auto& out = heard.channels.at(side);
                const auto off = [&](std::int64_t i, double times) {
                    return std::fabs(double(out.at(std::size_t(i))) -
                                     times * wave(double(i) / kSecond));
                };
                CHECK(off(kSecond - 1, edit.from[side]) < 1e-3);
                CHECK(off(kSecond * 3 / 2 - 1, edit.to[side]) < 1e-3);
                float step = 0;
                for (std::size_t i = kSecond / 2; i < kSecond * 3 / 2; ++i)
                    step = std::max(step, std::fabs(out[i] - out[i - 1]));
                CHECK(step < 0.25 * 1.6 / 144);
            }
        }
}

TEST_CASE("a track that becomes live, or is no longer, goes on without a step" *
          doctest::description("rt")) {
    // Its input is silent: what is heard of it are its items.
    struct Edit {
        const char* name;
        Steps before, edit;
        double from, to;
        double within = 1e-3;
    };
    const char* const armed = R"({"track": "tr_1", "armed": true})";
    const char* const disarmed = R"({"track": "tr_1", "armed": false})";
    const char* const louder =
        R"({"track": "tr_1", "plugin": "Test Gain", "patch": {"params": {"gain": -6}}})";
    const char* const late = R"({"track": "tr_1", "plugin": "Test Gain",
                                  "patch": {"params": {"gain": -6, "latency": "short"}}})";
    const Edit edits[] = {
        {"armed", {}, {{"track.set", armed}}, 1, 1},
        {"disarmed", {{"track.set", armed}}, {{"track.set", disarmed}}, 1, 1},
        {"armed, with an effect", {{"fx.add", louder}}, {{"track.set", armed}}, kHalf, kHalf},
        {"disarmed, with an effect",
         {{"fx.add", louder}, {"track.set", armed}},
         {{"track.set", disarmed}},
         kHalf,
         kHalf},
        {"armed and its item muted",
         {},
         {{"batch", R"({"steps": [
             {"command": "track.set", "args": {"track": "tr_1", "armed": true}},
             {"command": "item.set", "args": {"item": "it_1", "mute": true}}]})"}},
         1,
         0},
        {"armed, and at once its item muted",
         {},
         {{"track.set", armed}, {"item.set", R"({"item": "it_1", "mute": true})"}},
         1,
         0},
        {"disarmed, and at once its item muted",
         {{"track.set", armed}},
         {{"track.set", disarmed}, {"item.set", R"({"item": "it_1", "mute": true})"}},
         1,
         0},
        // (The change is heard behind the latency.)
        {"armed, and at once its late effect beside another",
         {{"fx.add", R"({"track": "tr_1", "plugin": "Test Gain"})"}, {"fx.add", late}},
         {{"track.set", armed}, {"fx.set", R"({"fx": "fx_2", "parallel": true})"}},
         kHalf,
         1 + kHalf,
         5e-3},
        {"disarmed, and at once its late effect beside another",
         {{"fx.add", R"({"track": "tr_1", "plugin": "Test Gain"})"},
          {"fx.add", late},
          {"track.set", armed}},
         {{"track.set", disarmed}, {"fx.set", R"({"fx": "fx_2", "parallel": true})"}},
         kHalf,
         1 + kHalf,
         5e-3},
        {"armed and its item heard again",
         {{"item.set", R"({"item": "it_1", "mute": true})"}},
         {{"batch", R"({"steps": [
             {"command": "track.set", "args": {"track": "tr_1", "armed": true}},
             {"command": "item.set", "args": {"item": "it_1", "mute": false}}]})"}},
         0,
         1},
        {"disarmed and its item muted",
         {{"track.set", armed}},
         {{"batch", R"({"steps": [
             {"command": "track.set", "args": {"track": "tr_1", "armed": false}},
             {"command": "item.set", "args": {"item": "it_1", "mute": true}}]})"}},
         1,
         0},
        {"disarmed and its item heard again",
         {{"track.set", armed}, {"item.set", R"({"item": "it_1", "mute": true})"}},
         {{"batch", R"({"steps": [
             {"command": "track.set", "args": {"track": "tr_1", "armed": false}},
             {"command": "item.set", "args": {"item": "it_1", "mute": false}}]})"}},
         0,
         1},
        {"armed, with another playrate, and an effect with latency",
         {{"fx.add", louder}},
         {{"batch", R"({"steps": [
             {"command": "track.set", "args": {"track": "tr_1", "armed": true}},
             {"command": "transport.playrate.set",
              "args": {"rate": 1.001, "preserve_pitch": false}}]})"}},
         kHalf,
         kHalf},
        {"armed, with another playrate, and its item muted",
         {{"fx.add", louder}},
         {{"batch", R"({"steps": [
             {"command": "track.set", "args": {"track": "tr_1", "armed": true}},
             {"command": "item.set", "args": {"item": "it_1", "mute": true}},
             {"command": "transport.playrate.set",
              "args": {"rate": 1.001, "preserve_pitch": false}}]})"}},
         kHalf,
         0},
    };
    for (const EngineOptions& options : kExecutors)
        for (const Edit& edit : edits) {
            INFO(std::string(edit.name)
                 << ", anticipative " << options.anticipative << ", workers " << options.workers);
            Playing f;
            f.run("track.add", "{}");
            f.run("track.set", R"({"track": "tr_1", "record_input": [1], "monitor": "on"})");
            f.add("tr_1", 0);
            for (const auto& [name, args] : edit.before) f.run(name, args);
            f.play(options, 1);
            f.to(kSecond);
            for (const auto& [name, args] : edit.edit) {
                // Each is taken before the next comes, and at the same frame: the renderer goes no
                // further meanwhile.
                engine_fixture::settle(*f.app->engine());
                f.run(name, args);
                f.settle();
            }
            f.to(kSecond * 3 / 2);
            const auto out = f.stop();
            const auto off = [&](std::int64_t i, double times) {
                return std::fabs(double(out.at(std::size_t(i))) -
                                 times * wave(double(i) / kSecond));
            };
            CHECK(off(kSecond - 1, edit.from) < edit.within);
            CHECK(off(kSecond * 3 / 2 - 1, edit.to) < edit.within);
            float step = 0;
            for (std::size_t i = kSecond / 2; i < kSecond * 3 / 2; ++i)
                step = std::max(step, std::fabs(out[i] - out[i - 1]));
            CHECK(step < 0.5 * 1.6 / 144);
        }
}

// The renderer has let go of the plug-in, and the callback takes it once what is rendered ahead has
// played: nobody processes it, and yet it is to go on with what it has in its delay line.
TEST_CASE("a plug-in on its way to who plays through it isn't started again there" *
          doctest::description("rt")) {
    const auto delays = [](Playing& f, std::uint8_t frames) {
        // Mode 49: a delay that says how long it is.
        const std::vector<std::uint8_t> state{49, frames, 0, 0};
        const auto hash = "sha256:" + sha256Hex(state);
        auto txn = f.app->beginTransaction({}, "edge");
        REQUIRE(txn);
        f.app->txn().putBlob(hash, std::make_shared<const model::Blob>(model::Blob{state}));
        f.app->txn().modify<model::FxInstance>(model::Id::parse("fx_1").value(),
                                               [&](auto& fx) { fx.state = hash; });
        REQUIRE(f.app->commitTransaction(*txn));
    };
    enum class Edit : std::uint8_t { Rate, State };
    for (const EngineOptions& options : kExecutors)
        for (const Edit edit : {Edit::Rate, Edit::State}) {
            INFO("anticipative " << options.anticipative << ", workers " << options.workers
                                 << ", edit " << int(edit));
            Playing f;
            f.run("track.add", "{}");
            f.run("track.set", R"({"track": "tr_1", "record_input": [1], "monitor": "on"})");
            f.add("tr_1", 0);
            f.run("fx.add", R"({"track": "tr_1", "plugin": "com.suppleaudio.test.edge"})");
            delays(f, 200);
            f.play(options, 1);
            f.to(kSecond);
            engine_fixture::settle(*f.app->engine());
            f.run("track.set", R"({"track": "tr_1", "armed": true})");
            f.settle();
            f.to(kSecond + 4 * kBlock);  // and the renderer goes on, so that the two aren't one
            engine_fixture::settle(*f.app->engine());
            if (edit == Edit::Rate)
                f.run("fx.set", R"({"fx": "fx_1", "oversampling": 2})");
            else
                delays(f, 90);
            f.settle();
            f.to(kSecond * 3 / 2);
            const auto out = f.stop();
            float step = 0;
            for (std::size_t i = kSecond / 2; i < kSecond * 3 / 2; ++i)
                step = std::max(step, std::fabs(out[i] - out[i - 1]));
            CHECK(step < 0.5 * 1.6 / 144);
        }
}

// Nothing of it is rendered ahead, so it doesn't wait until what is has played.
TEST_CASE("a plug-in that someone plays through is off for a moment when it starts again" *
          doctest::description("rt")) {
    for (const EngineOptions& options : kExecutors) {
        INFO("anticipative " << options.anticipative << ", workers " << options.workers);
        Playing f;
        f.run("track.add", "{}");
        f.run("track.set",
              R"({"track": "tr_1", "record_input": [1], "monitor": "on", "armed": true})");
        f.add("tr_1", 0);
        f.run("fx.add",
              R"({"track": "tr_1", "plugin": "Test Gain", "patch": {"params": {"gain": -12}}})");
        f.play(options, 1);
        const std::int64_t frames[] = {kSecond * 3 / 4, kSecond * 5 / 4};  // the wave is loud there
        f.to(frames[0]);
        const char* const choices[] = {"short", "none"};
        for (int i = 0; i < 2; ++i) {
            f.run("fx.patch.merge",
                  std::string(R"({"fx": "fx_1", "patch": {"params": {"latency": ")") + choices[i] +
                      "\"}}}");
            for (auto at = frames[i]; at < frames[i] + kSecond / 2; at += kBlock) {
                f.to(at + kBlock);
                f.app->tick();
            }
        }
        const auto out = f.stop();
        const double quiet = std::pow(10, -12 / 20.);
        std::int64_t without = 0;
        float step = 0;
        for (std::int64_t i = kSecond / 2; i < kSecond * 7 / 4; ++i) {
            const auto at = std::size_t(i);
            without += std::fabs(double(out.at(at)) - quiet * wave(double(i) / kSecond)) > 0.005;
            step = std::max(step, std::fabs(out[at] - out[at - 1]));
        }
        CHECK(without > 0);
        CHECK(without < kSecond * 60 / 1000);  // the fades and two blocks, twice
        CHECK(step < 1.6 * 0.75 * 0.25 / 144);
    }
}

// An effect may play its key, as a vocoder does.
TEST_CASE("what a track someone plays through is keyed by fades where the song stops or jumps" *
          doctest::description("rt")) {
    for (const EngineOptions& options : kExecutors) {
        INFO("anticipative " << options.anticipative << ", workers " << options.workers);
        Playing f;
        for (int i = 0; i < 2; ++i) f.run("track.add", "{}");
        f.add("tr_1", 0);
        f.run("track.set", R"({"track": "tr_1", "parent_send": false})");
        f.run("track.set",
              R"({"track": "tr_2", "record_input": [1], "monitor": "on", "armed": true})");
        f.run("fx.add", R"({"track": "tr_2", "plugin": "Test Key Mix"})");
        f.run("route.add", R"({"from": "tr_1", "fx": "fx_1"})");
        f.play(options, 1);
        f.to(kSecond / 4);
        f.run("transport.seek", R"({"seconds": 1.0})");
        f.to(kSecond / 2);
        f.run("transport.stop");
        f.to(kSecond * 3 / 4);
        const auto out = f.stop();
        CHECK(std::fabs(double(out[kSecond / 4 - 1])) > 0.1);
        CHECK(std::fabs(double(out[kSecond / 2 - 1])) > 0.1);
        CHECK(out[kSecond * 3 / 4 - 1] == 0);
        float step = 0;
        for (std::size_t i = kSecond / 8; i < kSecond * 3 / 4; ++i)
            step = std::max(step, std::fabs(out[i] - out[i - 1]));
        CHECK(step < 0.5 * 1.6 / 144);
    }
}

// Under a playrate every plan waits for its place, and what the plug-in is told doesn't.
TEST_CASE("an effect that gets a latency before it is heard makes no step" *
          doctest::description("rt")) {
    for (const EngineOptions& options : kExecutors) {
        INFO("anticipative " << options.anticipative << ", workers " << options.workers);
        Playing f;
        f.run("track.add", "{}");
        f.add("tr_1", 0);
        f.run("env.add", R"({"track": "tr_0", "param": "playrate",
                             "points": [{"beat": 0, "value": 1.5}]})");
        f.play(options);
        f.to(kSecond / 2);
        f.run("batch", R"({"steps": [
            {"command": "fx.add", "args": {"track": "tr_1", "plugin": "Test Gain"}},
            {"command": "fx.set", "args": {"fx": "fx_1", "oversampling": 2}}]})");
        for (int i = 0; i < 20000 && (i < 3 || f.app->engineStatus().preparingAudio); ++i) {
            f.app->tick();  // the plan with it is on its way
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        f.run("fx.patch.merge", R"({"fx": "fx_1", "patch": {"params": {"latency": "short"}}})");
        while (f.backend.cycles() * kBlock < kSecond) {
            f.to((f.backend.cycles() + 1) * kBlock);
            f.app->tick();
        }
        const auto out = f.stop();
        CHECK(std::fabs(double(out[kSecond / 2])) > 0.1);
        float step = 0;
        for (std::size_t i = kSecond / 4; i < kSecond; ++i)
            step = std::max(step, std::fabs(out[i] - out[i - 1]));
        // (Its filters ring where the first sound arrives.)
        CHECK(step < 0.25 * (1.6 / 144 + 0.02));
    }
}
