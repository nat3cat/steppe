// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Where a take that is warped with markers, a loop, or something short meets an item of another
// file: what is held over that place goes on as it does in a file that was never cut.
#include <supple/base/files.h>
#include <supple/test/result.h>

#include <numbers>

#include "launcher/clip_player_support.h"
#include "playback/join_sounds.h"

using namespace supple;
using namespace supple::engine;
using namespace clip_player_test;
using namespace join_sounds;

namespace {
// What one item plays: so much of the sound, in a file of its own.
struct Piece {
    double from = 0, to = 1;  // seconds of the sound
    double speed = 1;
    int passes = 1;  // more: it goes round
    // Where in the file, and where in the item, from its start on. None: at that speed.
    std::vector<std::pair<double, double>> markers{};
    bool keep = true;
    double rate = kRate;

    double pass() const { return markers.empty() ? (to - from) / speed : markers.back().second; }
    double lasts() const { return pass() * passes; }
};

struct Row : Project {
    std::vector<double> begins;
    std::vector<model::Id> items, takes;

    Row(const std::vector<Piece>& pieces, const Sound& sound, std::string recording = "") {
        begins.push_back(0);
        for (const Piece& piece : pieces) add(piece, sound, recording);
    }
    void add(const Piece& piece, const Sound& sound, const std::string& recording = "") {
        audio::AudioData a;
        a.sampleRate = piece.rate;
        a.channels.resize(1);
        const auto from = std::llround(piece.from * piece.rate),
                   to = std::llround(piece.to * piece.rate);
        for (std::int64_t k = from; k < to; ++k)
            a.channels[0].push_back(float(sound(double(k) / piece.rate)));
        const auto path = root / (std::to_string(items.size()) + ".wav");
        REQUIRE(audio::writeWav(path, a, {.format = audio::SampleFormat::Float32}));
        auto txn = requireValue(app->beginTransaction(kOrigin, "Piece"));
        model::EditTxn& t = app->txn();
        model::MediaSource file{pathToUtf8(path), "", "wav", piece.rate, 1, to - from};
        file.recording = recording;
        model::Take take;
        take.source = t.create(std::move(file));
        take.playrate = piece.speed;
        take.preservePitch = piece.keep;
        for (const auto& [source, at] : piece.markers)
            take.stretchMarkers.push_back({source, at, 0});
        model::Item item;
        item.track = id("tr_1");
        item.position = begins.back() * 2;
        item.length = piece.lasts() * 2;
        item.loop = piece.passes > 1;
        takes.push_back(t.create(take));
        item.takes = {takes.back()};
        item.activeTake = takes.back();
        items.push_back(t.create(item));
        REQUIRE(app->commitTransaction(txn));
        begins.push_back(begins.back() + piece.lasts());
    }
    // Once more what the last one plays.
    void again(const Piece& piece) {
        auto txn = requireValue(app->beginTransaction(kOrigin, "Again"));
        model::EditTxn& t = app->txn();
        model::Item item = *app->head().items.find(items.back());
        takes.push_back(t.create(model::Take(*app->head().takes.find(takes.back()))));
        item.position = begins.back() * 2;
        item.takes = {takes.back()};
        item.activeTake = takes.back();
        items.push_back(t.create(item));
        REQUIRE(app->commitTransaction(txn));
        begins.push_back(begins.back() + piece.lasts());
    }
    Samples heard() {
        InstancePool pool = makePool();
        OfflineSettings settings;
        settings.endSeconds = begins.back() + .1;
        settings.projectDir = app->projectDir();
        settings.track = id("tr_1");
        settings.tap = model::Tap::PreFader;
        return requireValue(renderOffline(app->head(), pool, settings)).audio.channels[0];
    }
    std::int64_t join(std::size_t i) const { return std::llround(begins[i] * kRate); }
};

// The loudest click within `side` seconds of a join.
double clicks(const Samples& y, std::int64_t at, double side = .3) {
    double most = -200;
    for (std::int64_t k = at - frames(side); k <= at + frames(side); k += 480)
        if (k >= 5000 && k + 5000 < std::ssize(y)) most = std::max(most, click(y, k));
    return most;
}
// Sounds that a file of half a second has whole periods of.
double rounded(double t) { return .4 * std::sin(2 * std::numbers::pi * 220 * t + .7); }
double roundedChord(double t) {
    double y = 0;
    for (const double hz : {196., 246., 294., 392., 588., 1174.})
        y += .1 * std::sin(2 * std::numbers::pi * hz * t + hz);
    return y;
}
double roundedBass(double t) {
    double y = 0;
    for (int k = 1; k < 14; ++k) y += .3 / k * std::sin(2 * std::numbers::pi * 56. * k * t + k * k);
    return y;
}
}  // namespace

TEST_CASE("what is warped, goes round or is short plays on into another file without a click") {
    struct Case {
        std::string name;
        std::vector<Piece> cut, whole;
        bool round = false;
        double most = -34;  // dB of a click; one that breaks off there is at -20, or louder
    };
    const auto warp = [](double from, double middle, double end) {
        return Piece{.from = from, .to = from + 1, .markers = {{0, 0}, {.5, middle}, {1, end}}};
    };
    const auto file = [](double from, double to, double speed) {
        return Piece{.from = from, .to = to, .speed = speed};
    };
    const auto loop = [](double from, double speed) {
        return Piece{.from = from, .to = from + .5, .speed = speed, .passes = 3};
    };
    const auto warpedLoop = [](double from) {
        return Piece{
            .from = from, .to = from + .5, .passes = 3, .markers = {{0, 0}, {.25, .3}, {.5, .6}}};
    };
    // One file, as far as each of these places lasts so long.
    const auto one = [](std::vector<std::pair<double, double>> markers) {
        const double to = markers.back().first;
        return std::vector<Piece>{{.from = 0, .to = to, .markers = std::move(markers)}};
    };
    Piece tape = warp(0, .5, 1.0001);
    tape.keep = false;
    Piece other = loop(1, 1);
    other.rate = 44100;
    const std::vector<Case> cases = {
        {"two that are warped",
         {warp(0, .6, 1.15), warp(1, .55, 1.25)},
         one({{0, 0}, {.5, .6}, {1, 1.15}, {1.5, 1.7}, {2, 2.4}})},
        {"warped, before one that isn't",
         {warp(0, .6, 1.225), file(1, 2, .8)},
         one({{0, 0}, {.5, .6}, {1, 1.225}, {2, 2.475}})},
        {"warped, behind one that isn't",
         {file(0, 1, .8), warp(1, .55, 1.25)},
         one({{0, 0}, {1, 1.25}, {1.5, 1.8}, {2, 2.5}})},
        {"warped, before a plain one",
         {warp(0, .6, 1.225), file(1, 2, 1)},
         one({{0, 0}, {.5, .6}, {1, 1.225}, {2, 2.225}})},
        {"warped, behind a plain one",
         {file(0, 1, 1), warp(1, .55, 1.25)},
         one({{0, 0}, {1, 1}, {1.5, 1.55}, {2, 2.25}})},
        // (As before a chord whose file is played as it is.)
        {"a tape", {tape, file(1, 2, .8)}, one({{0, 0}, {1, 1.0001}, {2, 2.2501}}), false, -28},
        {"short", {file(0, 1, .8), file(1, 1.2, .8), file(1.2, 2.2, .8)}, {file(0, 2.2, .8)}},
        {"a loop, then a file", {loop(0, .8), file(1.5, 2.5, .8)}, {file(0, 2.5, .8)}, true},
        {"a file, then a loop", {file(0, 1, .8), loop(1, .8)}, {file(0, 2.5, .8)}, true},
        {"a loop of no whole frames, then a file",
         {loop(0, .77), file(1.5, 2.5, .77)},
         {file(0, 2.5, .77)},
         true},
        {"a file, then a loop of no whole frames",
         {file(0, 1, .77), loop(1, .77)},
         {file(0, 2.5, .77)},
         true},
        {"a warped loop, then a file",
         {warpedLoop(0), file(1.5, 2.5, .8)},
         one({{0, 0}, {1.5, 1.8}, {2.5, 3.05}}),
         true},
        {"a file, then a warped loop",
         {file(0, 1, .8), warpedLoop(1)},
         one({{0, 0}, {1, 1.25}, {2.5, 3.05}}),
         true},
        {"a loop that isn't stretched, then a file",
         {loop(0, 1), file(1.5, 2.5, .8)},
         one({{0, 0}, {1.5, 1.5}, {2.5, 2.75}}),
         true},
        {"a file, then a loop that isn't stretched",
         {file(0, 1, .8), other},
         one({{0, 0}, {1, 1.25}, {2.5, 2.75}}),
         true},
    };
    const std::vector<std::pair<std::string, Sound>> sounds = {
        {"sine", sine}, {"chord", chord}, {"bass", bass}, {"voice", voice}, {"drums", drums}};
    const std::vector<std::pair<std::string, Sound>> rounds = {
        {"sine", rounded}, {"chord", roundedChord}, {"bass", roundedBass}};
    for (const auto& [name, cut, whole, round, most] : cases)
        for (const auto& [as, sound] : round ? rounds : sounds) {
            CAPTURE(name);
            CAPTURE(as);
            Row parts(cut, sound), all(whole, sound);
            const Samples y = parts.heard(), u = all.heard();
            for (std::size_t i = 1; i < cut.size(); ++i) {
                const std::int64_t at = parts.join(i);
                CHECK(clicks(y, at) < std::max(clicks(u, at) + 9, most));
                // Nor is it lower there for a moment.
                for (std::int64_t k = at - 2400; k < at + 2400; k += 480)
                    CHECK(dB(rms(y, k - 1200, k + 1200)) > dB(rms(u, k - 1200, k + 1200)) - 6);
            }
        }
}

TEST_CASE("a warped take that lies behind a copy of itself goes on from it") {
    const Piece bar{.from = 0, .to = .5, .markers = {{0, 0}, {.25, .3}, {.5, .6}}};
    Row p({bar}, roundedChord);
    for (int i = 0; i < 3; ++i) p.again(bar);
    const Samples y = p.heard();
    for (std::size_t i = 1; i < 4; ++i) CHECK(clicks(y, p.join(i)) < -34);
}

TEST_CASE("a tape hears the file that lies against it") {
    // Of a constant every frame says so.
    const auto constant = [](double) { return .5; };
    for (const double rate : {kRate, 44100.}) {
        const Piece tape{.from = 0,
                         .to = 1,
                         .markers = {{0, 0}, {.5, .61}, {1, 1.13}},
                         .keep = false,
                         .rate = rate};
        const Piece plain{.from = 1, .to = 2, .keep = false}, slow{.from = 1, .to = 2, .speed = .8};
        for (const auto& pieces : {std::vector{tape, plain}, std::vector{plain, tape},
                                   std::vector{tape, tape}, std::vector{tape, slow}}) {
            Row p(pieces, constant);
            const Samples y = p.heard();
            for (std::int64_t k = p.join(1) - 1000; k < p.join(1) + 1000; ++k)
                REQUIRE(double(y[std::size_t(k)]) == doctest::Approx(.5).epsilon(.01));
        }
    }
}
