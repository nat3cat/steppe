// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Printing one item of a row whose items go on into each other: all of it is heard as before.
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
    // The same as the engine plays it.
    std::vector<float> live() {
        constexpr std::uint32_t kBlock = 256;
        const auto frames = std::int64_t((kItems * length + .1) * 48000) / kBlock * kBlock;
        const Live played =
            playLive(app->head(), app->projectDir(),
                     engine::test::patient(withoutDeviceFades(kInCallback)), kBlock, frames, {});
        return {played.left.begin() + played.latency, played.left.end()};
    }
};

double furthest(const std::vector<float>& a, const std::vector<float>& b, std::int64_t from,
                std::int64_t to, std::int64_t shift = 0) {
    double most = 0;
    for (std::int64_t k = from; k < to; ++k)
        most = std::max(
            most, std::abs(double(a.at(std::size_t(k - shift))) - double(b.at(std::size_t(k)))));
    return most;
}
// How far `now` is from `before`, in and beside the print that is at [from, to).
struct Apart {
    double in, beside;
};
Apart apart(const std::vector<float>& now, const std::vector<float>& before, std::int64_t from,
            std::int64_t to) {
    const auto all = std::int64_t(std::min(now.size(), before.size()));
    return {furthest(now, before, from, to),
            std::max(furthest(now, before, 0, from), furthest(now, before, to, all))};
}

}  // namespace

TEST_CASE("a row sounds as before once one of its items is printed") {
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
            const Apart now = apart(p.all(), before, from, to);
            CHECK(now.in < 1e-6);
            CHECK(now.beside == 0);
            const Apart live = apart(p.live(), before, from, to);
            CHECK(live.in < 1e-6);
            CHECK(live.beside == 0);
        }
        Printer p(row);  // two of them as one
        const auto before = p.all();
        const auto from = p.frames("it_2").first, to = p.frames("it_3").second;
        p.finish("item.consolidate", R"(["it_2", "it_3"])");
        const Apart now = apart(p.all(), before, from, to);
        CHECK(now.in < 1e-6);
        CHECK(now.beside == 0);
        Printer q(row);  // and at once, each by itself
        q.finish("item.render-fx", R"(["it_3", "it_2"])");
        const Apart each = apart(q.all(), before, from, to);
        CHECK(each.in < 1e-6);
        CHECK(each.beside == 0);
    }
}

TEST_CASE("muted items of a row that are printed at once are printed as each is by itself") {
    // What a file is a print of, and what is in it.
    const auto printOf = [](const Printer& p, const char* item) {
        const auto& s = p.app->head();
        const auto& take = *s.takes.find(*s.items.find(id(item))->activeTake);
        const model::MediaSource& media = *s.media.find(*take.source);
        REQUIRE_FALSE(media.prints.empty());
        return std::pair(media.hash, media.prints);
    };
    for (const Row& row : kRows) {
        CAPTURE(row.name);
        const auto mute = [](Printer& p) {
            p.run("item.set", R"({"item": "it_2", "mute": true})");
            p.run("item.set", R"({"item": "it_3", "mute": true})");
        };
        Printer together(row);
        mute(together);
        together.finish("item.render-fx", R"(["it_2", "it_3", "it_4"])");
        for (const char* item : {"it_2", "it_3", "it_4"}) {
            CAPTURE(item);
            Printer alone(row);
            mute(alone);
            alone.finish("item.render-fx", "[\"" + std::string(item) + "\"]");
            CHECK(bool(printOf(together, item) == printOf(alone, item)));
        }
    }
}

TEST_CASE("a row sounds as before a print under a playrate") {
    for (const Row& row : kRows) {
        // (A fade that is in the file goes through the converter with it.)
        if (row.fadeIn > 0 || row.fadeOut > 0) continue;
        CAPTURE(row.name);
        for (const bool keep : {false, true}) {
            CAPTURE(keep);
            constexpr double kRate = .9;
            Printer p(row);
            p.runArgs("transport.playrate.set",
                      json::Value::object({{"rate", kRate}, {"preserve_pitch", keep}}));
            const auto before = p.all();
            const auto [first, end] = p.frames("it_3");
            const auto from = std::int64_t(std::ceil(double(first) / kRate)),
                       to = std::int64_t(std::ceil(double(end) / kRate));
            p.finish("item.render-fx", R"(["it_3"])");
            const auto after = p.all();
            const Apart now = apart(after, before, from, to);
            CHECK(now.in < 2e-6);
            CHECK(now.beside == 0);
            const auto live = p.live();
            CHECK(furthest(live, after, 0, std::int64_t(std::min(live.size(), after.size()))) == 0);
        }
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

TEST_CASE("what is beside a print goes on into it wherever that is") {
    for (const Row& row : {Row{.name = "44100"}, Row{.name = "a stretch in another phase each time",
                                                     .take = .7,
                                                     .keep = true,
                                                     .split = true}}) {
        CAPTURE(row.name);
        Printer p(row);
        const auto before = p.all();
        const auto [from, to] = p.frames("it_3");
        const auto check = [&](const std::vector<float>& now) {
            const Apart printed = apart(now, before, from, to);
            CHECK(printed.in < 1e-6);
            CHECK(printed.beside == 0);
        };
        const auto stateOf = [&](const char* command) {
            return p.run(command, "{}").find("versions")->at(0).find("version")->asInt();
        };
        // Printed on a branch, which is merged into one that went on.
        p.run("branch.create", R"({"name": "idea"})");
        p.run("branch.switch", R"({"name": "idea"})");
        p.finish("item.render-fx", R"(["it_3"])");
        const auto printed = stateOf("history.list");
        const auto items = [&](double beats) {  // as they are there, so much later
            json::Value list = json::Value::array();
            for (const auto& e : p.app->head().items)
                list.push_back(json::Value::object({{"item", e.id.str()},
                                                    {"track", "tr_1"},
                                                    {"position", e.value->position + beats}}));
            return json::Value::object({{"version", printed}, {"items", list}});
        };
        const json::Value paste = items(40);
        p.run("branch.switch", R"({"name": "main"})");
        p.run("track.add", R"({"name": "Keys"})");
        // What was copied there and is pasted here brings the print's file along.
        p.runArgs("item.paste", paste);
        const auto pasted = p.render(20 + kItems * p.length + .1, {});
        check({pasted.begin() + 20 * 48000, pasted.end()});
        p.run("history.undo", "{}");
        p.run("branch.merge", R"({"from": "idea"})");
        check(p.all());
        // Beside the copy of a print.
        p.run("item.remove", R"({"item": "it_3"})");
        json::Value one = json::Value::array();
        one.push_back(
            json::Value::object({{"item", "it_3"},
                                 {"track", "tr_1"},
                                 {"position", 2 * 2 * p.length + (row.split ? .003 : 0)}}));
        p.runArgs("item.paste", json::Value::object({{"version", printed}, {"items", one}}));
        check(p.all());
    }
}

TEST_CASE("an item that was mixed to another track goes back into its row") {
    Printer p({.name = "", .fileRate = 44100});
    const auto before = p.all();
    const auto [from, to] = p.frames("it_3");
    const auto done = p.finish("item.mix-to-track", R"(["it_3"])");
    p.run("item.remove", R"({"item": "it_3"})");
    p.runArgs("item.move", json::Value::object({{"item", *done.find("item")}, {"track", "tr_1"}}));
    CHECK(apart(p.all(), before, from, to).beside == 0);
}

TEST_CASE("what is beside a print is heard as it should be once the print is changed") {
    const Row row{.name = "", .fileRate = 44100};
    // The same edit of the item itself and of its print.
    for (const auto& [command, args] : std::vector<std::pair<std::string, std::string>>{
             {"item.move", R"({"item": "it_3", "position": 40})"},
             {"item.set", R"({"item": "it_3", "length": 0.4})"},
             {"item.set", R"({"item": "it_3", "fade_in": 0.01, "fade_out": 0.01})"},
             {"item.remove", R"({"item": "it_3"})"},
             {"take.set", R"({"take": "active", "start_offset": 0.1})"},
             {"take.set", R"({"take": "active", "playrate": 0.5})"},
             {"take.set", R"({"take": "active", "pitch": 3})"}}) {
        CAPTURE(command);
        CAPTURE(args);
        std::vector<float> heard[2];
        std::pair<std::int64_t, std::int64_t> frames;
        for (const bool print : {false, true}) {
            Printer p(row);
            frames = p.frames("it_3");
            if (print) p.finish("item.render-fx", R"(["it_3"])");
            const auto now = p.app->head();
            json::Value with = j(args);
            if (with.find("take")) with["take"] = now.items.find(id("it_3"))->activeTake->str();
            p.runArgs(command, with);
            heard[print] = p.all();
        }
        const Apart now = apart(heard[1], heard[0], frames.first, frames.second);
        // At another speed the print no longer stands for what it is a print of. It is a file of
        // another rate that begins and ends a little otherwise, and what lies against it hears that
        // as far as a resampler does.
        const bool faster = command == "take.set" && args.find("start_offset") == args.npos;
        CHECK(now.beside <= (faster ? .05 : 0));
        CHECK(apart(heard[1], heard[0], frames.first - 40, frames.second + 40).beside == 0);
    }
}

TEST_CASE("a stretch keeps the phase it was printed in") {
    // A pass of this one doesn't last whole frames, so each has another.
    Printer p({.name = "", .take = .7, .keep = true, .split = true});
    const auto before = p.all();
    p.finish("item.render-fx", R"(["it_3"])");
    // Without the print the rest would begin anew from what is now the first.
    p.run("item.remove", R"({"item": "it_1"})");
    const auto from = p.frames("it_2").first;
    CHECK(apart(p.all(), before, 0, from).beside == 0);
}

TEST_CASE("a warped row sounds as before one of its items is printed") {
    struct Case {
        bool keep = true, loop = false;
        double rate = 1;     // the master playrate
        bool early = false;  // it begins before its first marker
    };
    for (const Case& c :
         {Case{}, Case{.early = true}, Case{.rate = .9}, Case{.rate = .9, .early = true},
          Case{.keep = false}, Case{.keep = false, .rate = .9}, Case{.loop = true},
          Case{.loop = true, .rate = .9}})
        for (const std::size_t printed : {0U, 1U, 2U}) {
            CAPTURE(c.keep);
            CAPTURE(c.loop);
            CAPTURE(c.rate);
            CAPTURE(c.early);
            CAPTURE(printed);
            Printer p({.name = "", .fileRate = 48000, .keep = c.keep, .seconds = 1});
            for (const char* other : {"it_2", "it_3", "it_4", "it_5"})
                p.runArgs("item.remove", json::Value::object({{"item", other}}));
            const double lead = c.early ? .25 : 0;
            if (c.early) {
                p.runArgs("take.set",
                          json::Value::object({{"take", "tk_1"}, {"start_offset", lead}}));
            }
            for (const auto& [source, item] :
                 {std::pair{.12, .1}, std::pair{.5, .6}, std::pair{.7, .75}})
                p.runArgs("take.stretch.add", json::Value::object({{"take", "tk_1"},
                                                                   {"source_pos", lead + source},
                                                                   {"item_pos", item}}));
            if (c.early)
                p.runArgs("take.set",
                          json::Value::object({{"take", "tk_1"}, {"rebase_seconds", -.2}}));
            p.runArgs("item.set",
                      json::Value::object(
                          {{"item", "it_1"}, {"length", c.loop ? 6 : 2}, {"loop", c.loop}}));
            std::vector<std::string> parts{"it_1"};
            for (const double at : {.55, 1.1})
                parts.emplace_back(
                    p.runArgs("item.split",
                              json::Value::object({{"item", parts.back()}, {"at", at}}))
                        .find("right")
                        ->asString());
            p.runArgs("transport.playrate.set",
                      json::Value::object({{"rate", c.rate}, {"preserve_pitch", false}}));
            const double lasts = c.loop ? 3 : 1.2;
            const auto before = p.render(lasts, {});
            const auto [first, end] = p.frames(parts[printed].c_str());
            const auto from = std::int64_t(std::ceil(double(first) / c.rate)),
                       to = std::min(std::int64_t(std::ceil(double(end) / c.rate)),
                                     std::int64_t(std::ssize(before)));
            p.finish("item.render-fx", "[\"" + parts[printed] + "\"]");
            const Apart now = apart(p.render(lasts, {}), before, from, to);
            CHECK(now.in < 1e-6);
            CHECK(now.beside == 0);
        }
}

TEST_CASE("a print of a print still ends as it faded") {
    for (const Row& row : {Row{.name = "out", .fadeOut = .01}, Row{.name = "in", .fadeIn = .01}}) {
        CAPTURE(row.name);
        Printer p(row);
        const auto before = p.all();
        const auto [from, to] = p.frames("it_3");
        // The fade is in the file from here on, and no longer the item's.
        p.finish("item.consolidate", R"(["it_3"])");
        p.finish("item.render-fx", R"(["it_3"])");
        const Apart now = apart(p.all(), before, from, to);
        CHECK(now.in < 1e-6);
        CHECK(now.beside == 0);
    }
}

TEST_CASE("what is beside a print goes on into it at another rate than it was made for") {
    // 13781.25 frames each at 44.1 kHz: some items are one longer than others, and than the file.
    const Row row{.name = "", .take = .8};
    std::vector<float> heard[2];
    for (const bool print : {false, true}) {
        Printer p(row);
        if (print) p.finish("item.render-fx", R"(["it_3"])");
        auto txn = requireValue(p.app->beginTransaction(kOrigin, "Rate"));
        model::Project project = p.app->txn().project();
        project.sampleRate = 44100;
        p.app->txn().setProject(std::move(project));
        REQUIRE(p.app->commitTransaction(txn));
        heard[print] = p.all();
    }
    const auto at = [&](int item) { return time::samplesAt(item * row.seconds / row.take, 44100); };
    REQUIRE(at(3) - at(2) == 13782);
    CHECK(apart(heard[1], heard[0], at(2), at(3)).beside == 0);
}

TEST_CASE("a print says how loud it was played, for the quiet file beside it") {
    // It doesn't hear a loud file that is turned down far, nor what the print of that one is of.
    for (const std::string command : {"item.consolidate", "item.render-fx"})
        for (const double playrate : {1., 1.25}) {
            CAPTURE(command);
            CAPTURE(playrate);
            Printer p({.name = "", .seconds = 1});
            auto quiet = disk_audio::noise(1, 1, 4, 44100);
            for (float& y : quiet.channels[0]) y *= .05f;
            const auto path = p.root / "quiet.wav";
            REQUIRE(audio::writeWav(path, quiet, {.format = audio::SampleFormat::Float32}));
            p.run("item.remove", R"({"item": "it_3"})");
            p.runArgs("item.add", json::Value::object({{"track", "tr_1"},
                                                       {"audio_file", path.string()},
                                                       {"position", 4},
                                                       {"length", 2}}));
            p.run("item.set", R"({"item": "it_2", "gain_db": -14})");
            p.run("take.set", R"({"take": "tk_2", "gain_db": -6})");
            p.runArgs("transport.playrate.set",
                      json::Value::object({{"rate", playrate}, {"preserve_pitch", false}}));
            const auto before = p.all();
            const auto [from, to] = p.frames("it_2");
            p.finish(command, R"(["it_2"])");
            const auto at = [&](std::int64_t frame) {
                return std::int64_t(std::llround(double(frame) / playrate));
            };
            CHECK(apart(p.all(), before, at(from), at(to)).beside == 0);
        }
}
