// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Printing one item of a row whose items go on into each other: it is heard as before.
#include <supple/test/result.h>

#include <atomic>

#include "disk/slow_disk.h"
#include "launcher/clip_player_support.h"

using namespace supple;
using namespace supple::engine;
using namespace clip_player_test;

namespace {

struct Row {
    std::string name;
    double fileRate = 44100, take = 1;
    bool keep = false;     // the pitch
    double seconds = .25;  // of the file, which each item plays
    bool split = false;    // from one item that loops
    double fadeIn = 0, fadeOut = 0;
    bool neighbourFades = false;
};
const std::vector<Row> kRows = {
    {.name = "as it is", .fileRate = 48000},
    {.name = "44100"},
    {.name = "tape", .fileRate = 48000, .take = .8},
    {.name = "stretched", .fileRate = 48000, .take = .8, .keep = true},
    {.name = "stretched, not in whole frames", .take = .7, .keep = true},
    {.name = "a loop", .split = true},
    {.name = "a stretched loop", .take = 1.25, .keep = true, .split = true},
    {.name = "short ones", .seconds = .0004},
    {.name = "with a fade-in", .fadeIn = .05},
    {.name = "with a fade-out", .fadeOut = .05},
    {.name = "stretched, with fades",
     .fileRate = 48000,
     .take = .8,
     .keep = true,
     .fadeIn = .05,
     .fadeOut = .01},
    {.name = "beside fades", .neighbourFades = true},
};
constexpr int kItems = 5;

struct Printer : Project {
    std::atomic<bool> finished{false};
    double length = 0;  // of an item, in seconds

    explicit Printer(const Row& row) : length(row.seconds / row.take) {
        const auto path = root / "noise.wav";
        REQUIRE(audio::writeWav(path, disk_audio::noise(row.seconds, 1, 9, row.fileRate),
                                {.format = audio::SampleFormat::Float32}));
        for (int i = 0; i < (row.split ? 1 : kItems); ++i) {
            const std::string n = std::to_string(i + 1);
            runArgs("item.add", json::Value::object({{"track", "tr_1"},
                                                     {"audio_file", path.string()},
                                                     {"position", 2 * i * length}}));
            runArgs("take.set", json::Value::object({{"take", "tk_" + n},
                                                     {"playrate", row.take},
                                                     {"preserve_pitch", row.keep}}));
            runArgs("item.set",
                    json::Value::object({{"item", "it_" + n},
                                         {"loop", row.split},
                                         {"length", 2 * length * (row.split ? kItems : 1)}}));
        }
        for (int i = 1; row.split && i < kItems; ++i)  // a little beside where it turns
            runArgs("item.split", json::Value::object({{"item", "it_" + std::to_string(i)},
                                                       {"at", 2 * i * length + .003}}));
        runArgs("item.set",
                json::Value::object(
                    {{"item", "it_3"}, {"fade_in", row.fadeIn}, {"fade_out", row.fadeOut}}));
        if (row.neighbourFades) {
            run("item.set", R"({"item": "it_2", "fade_out": 0.02})");
            run("item.set", R"({"item": "it_4", "fade_in": 0.02})");
        }
    }
    json::Value finish(const std::string& command, const std::string& items) {
        const auto job = run(command, R"({"items": )" + items + "}").find("job")->asString();
        for (;;) {
            bus->flushJobEvents();
            const auto status = requireValue(bus->jobs().status(job));
            const std::string& now = status.find("status")->asString();
            if (now == "done") return *status.find("result");
            REQUIRE_MESSAGE((now == "queued" || now == "running"), json::writeCompact(status));
            std::this_thread::yield();
        }
    }
    // The frames of an item, in the song.
    std::pair<std::int64_t, std::int64_t> frames(const char* item) {
        const auto s = app->head();
        const auto span = model::itemSpan(s, *s.items.find(id(item)));
        return {time::samplesAt(span.startSec, 48000), time::samplesAt(span.endSec, 48000)};
    }
    std::vector<float> all() { return render(kItems * length + .1, {}); }
};

double furthest(const std::vector<float>& a, const std::vector<float>& b, std::int64_t from,
                std::int64_t to, std::int64_t shift = 0) {
    double most = 0;
    for (std::int64_t k = from; k < to; ++k)
        most = std::max(
            most, std::abs(double(a.at(std::size_t(k - shift))) - double(b.at(std::size_t(k)))));
    return most;
}

}  // namespace

TEST_CASE("an item in a row sounds as before once it is printed") {
    for (const Row& row : kRows) {
        CAPTURE(row.name);
        for (const std::string command : {"item.consolidate", "item.render-fx", "item.apply-fx"}) {
            CAPTURE(command);
            Printer p(row);
            const auto before = p.all();
            const auto [from, to] = p.frames("it_3");
            if (command == "item.apply-fx")
                p.run(command, R"({"item": "it_3"})");
            else
                p.finish(command, R"(["it_3"])");
            CHECK(furthest(p.all(), before, from, to) < 1e-6);
        }
        Printer p(row);  // two of them as one
        const auto before = p.all();
        const auto from = p.frames("it_2").first, to = p.frames("it_3").second;
        p.finish("item.consolidate", R"(["it_2", "it_3"])");
        CHECK(furthest(p.all(), before, from, to) < 1e-6);
    }
}

TEST_CASE("an item in a row is mixed to another track as it sounds") {
    for (const Row& row : kRows) {
        CAPTURE(row.name);
        Printer p(row);
        const auto before = p.all();
        const auto [from, to] = p.frames("it_3");
        const auto done = p.finish("item.mix-to-track", R"(["it_3"])");
        const auto file = requireValue(audio::readAudio(done.find("file")->asString()));
        REQUIRE(file.frames() == std::size_t(to - from));
        CHECK(furthest(file.channels[0], before, from, to, from) < 1e-6);
    }
}

TEST_CASE("a print is stale if a neighbour that is heard in it has changed") {
    Printer p({.name = "", .fileRate = 44100});
    const auto fails = [&](const std::string& items, const std::string& command,
                           const std::string& args) {
        const auto job =
            p.run("item.consolidate", R"({"items": )" + items + "}").find("job")->asString();
        p.run(command, args);
        for (;;) {
            p.bus->flushJobEvents();
            const auto status = requireValue(p.bus->jobs().status(job));
            const std::string& now = status.find("status")->asString();
            if (now == "done") return false;
            if (now == "failed") return true;
            REQUIRE((now == "queued" || now == "running"));
            std::this_thread::yield();
        }
    };
    CHECK(fails(R"(["it_3"])", "item.move", R"({"item": "it_4", "position": 40})"));
    CHECK_FALSE(fails(R"(["it_3"])", "item.set", R"({"item": "it_2", "gain_db": -3})"));
    CHECK_FALSE(fails(R"(["it_2"])", "item.move", R"({"item": "it_4", "position": 44})"));
}
