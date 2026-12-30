// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A performance's controllers on the timeline: what launch.commit lays down holds, wherever a clip
// began, wrapped or was left, what the instrument held there while it was played. The state
// instrument sounds the notes and controllers it holds, so equal samples are equal MIDI.
#include <supple/test/result.h>

#include "launcher/clip_player_support.h"

using namespace supple;
using namespace supple::engine;
using namespace clip_player_test;

namespace {

using Kind = midi::ControlKind;
constexpr const char* kState = "com.suppleaudio.test.midi-state";
constexpr std::int64_t kTick = std::int64_t(kBeat) / 960;

midi::Sequence sequence(double beats, std::vector<midi::Note> notes,
                        std::vector<midi::Control> controls) {
    midi::Sequence seq;
    seq.ppq = 960;
    seq.length = std::llround(beats * 960);
    seq.notes = std::move(notes);
    seq.controls = std::move(controls);
    seq.canonicalize();
    return seq;
}

// Sixteen beats of the arrangement: a sweep, a pedal down from beat 3 to 7, a program with its
// bank, and two notes held long.
midi::Sequence arrangement16() {
    std::vector<midi::Control> controls = {
        {0, Kind::CC, 0, 7, 90},          {480, Kind::CC, 0, 0, 2},
        {480, Kind::CC, 0, 32, 5},        {480, Kind::ProgramChange, 0, 0, 11},
        {2880, Kind::CC, 0, 64, 127},     {6720, Kind::CC, 0, 64, 0},
        {9000, Kind::PitchBend, 0, 0, 77}};
    for (std::int64_t beat = 0; beat < 16; ++beat)
        controls.push_back({beat * 960 + 200, Kind::CC, 0, 74, std::int32_t(10 + 5 * beat)});
    return sequence(16, {{0, 6000, 0, 48, 100, 0}, {8000, 6000, 0, 52, 80, 0}}, controls);
}

// Four beats: a pedal down at 2.5 that nothing lifts before the next pass's first beat, a wheel and
// a bend left away from rest, a key's pressure, a registered parameter.
midi::Sequence pedalled(bool parameter = true) {
    midi::Sequence seq =
        sequence(4, {{0, 900, 0, 60, 100, 0}, {960, 2400, 0, 64, 90, 0}, {2880, 900, 0, 67, 80, 0}},
                 {{960, Kind::CC, 0, 64, 0},
                  {2400, Kind::CC, 0, 64, 127},
                  {1200, Kind::CC, 0, 1, 40},
                  {3000, Kind::CC, 0, 1, 99},
                  {1500, Kind::PolyPressure, 0, 64, 55},
                  {3300, Kind::PitchBend, 0, 0, 2000}});
    if (parameter)
        for (const midi::Control& c :
             {midi::Control{1700, Kind::CC, 0, 101, 0}, midi::Control{1700, Kind::CC, 0, 100, 0},
              midi::Control{1701, Kind::CC, 0, 6, 12}})
            seq.controls.push_back(c);
    seq.canonicalize();
    return seq;
}

struct Clip {
    midi::Sequence notes = pedalled();
    double length = 4;
    bool looped = false;
    double offset = 0;
    model::ClipMode mode = model::ClipMode::Loop;
    bool ownInstrument = false;
    std::optional<std::pair<double, double>> window = {};  // from where and how long it loops
};

struct Stage {
    Project p;
    bool arranged = false;
    explicit Stage(bool arrangement = true) {
        p.run("fx.add", R"({"track": "tr_1", "plugin": ")" + std::string(kState) + R"("})");
        if (!arrangement) return;
        edit([&](model::EditTxn& t) {
            model::Item item;
            item.track = id("tr_1");
            item.length = 16;
            item.takes = {t.create(take(t, arrangement16()))};
            item.activeTake = item.takes.front();
            t.create(item);
        });
    }
    template <class Edit>
    void edit(Edit&& change) {
        auto txn = requireValue(p.app->beginTransaction(kOrigin, "Setup"));
        change(p.app->txn());
        REQUIRE(p.app->commitTransaction(txn));
    }
    static model::Take take(model::EditTxn& t, midi::Sequence notes) {
        model::Take take;
        take.source = t.create(model::MidiSource{std::move(notes), false});
        return take;
    }
    // The clips are cl_1, cl_2, ... in turn.
    Stage& clip(const Clip& c) {
        edit([&](model::EditTxn& t) {
            model::Take made = take(t, c.notes);
            made.startOffset = c.offset;
            if (c.ownInstrument) made.chain = {t.create(engine_fixture::fxOf(kState))};
            model::Clip clip;
            clip.track = id("tr_1");
            clip.scene = id(clips++ ? "sc_2" : "sc_1");
            clip.length = c.length;
            if (c.looped) clip.loop = {true, 0, double(c.notes.length) / 960};
            if (c.window) clip.loop = {true, c.window->first, c.window->second};
            clip.mode = c.mode;
            clip.takes = {t.create(made)};
            clip.activeTake = clip.takes.front();
            t.create(clip);
        });
        return *this;
    }
    int clips = 0;
};

// A launch at a beat of running time; the anchor is the song's beat there.
struct Move {
    double at;
    const char* what;  // a clip, "stop" or "arrangement"
};
struct Performance {
    double start = 0, length = 16;  // beats
    std::optional<std::pair<double, double>> loop = {};
    std::vector<Move> moves;
    bool pooled = false;
    double heardFrom = 0;   // compared from here on
    std::int64_t fade = 0;  // frames around a stop or a return, whose fades aren't compared
};

double songBeat(const Performance& perf, double at) {
    double beat = perf.start + at;
    if (perf.loop)
        while (beat >= perf.loop->second) beat -= perf.loop->second - perf.loop->first;
    return beat;
}

using Sound = std::vector<std::vector<float>>;
Sound sounds(Project& p, double from, double beats, std::vector<LaunchLogEntry> log = {},
             std::optional<std::pair<double, double>> loop = {}) {
    InstancePool pool = makePool();
    OfflineSettings settings;
    settings.startSeconds = from / 2;
    settings.endSeconds = (from + beats) / 2;
    settings.projectDir = p.app->projectDir();
    settings.track = id("tr_1");
    settings.tap = model::Tap::PreFader;
    settings.launches = std::move(log);
    if (loop) settings.loop = std::pair{loop->first / 2, loop->second / 2};
    return requireValue(renderOffline(p.app->head(), pool, settings)).audio.channels;
}

// Plays the performance, commits it, and plays what that laid down. They are the same over the
// capture, but for a tick before each launch, where a piece writes what comes after it.
// Returns launch.commit's answer.
json::Value committed(Stage& stage, const Performance& perf) {
    Project& p = stage.p;
    std::vector<LaunchLogEntry> log;
    json::Value launches = json::Value::array();
    for (const Move& move : perf.moves) {
        const std::string what = move.what;
        const double beat = songBeat(perf, move.at);
        const auto frame = std::llround(move.at * kBeat);
        LaunchLogEntry entry = what == "stop" ? back(frame, LaunchLogEntry::Action::Stop)
                               : what == "arrangement"
                                   ? back(frame, LaunchLogEntry::Action::Arrangement)
                                   : launch(frame, move.what);
        entry.anchorSample = std::llround(beat * kBeat);
        entry.anchorBeat = beat;
        log.push_back(entry);
        json::Value one = json::Value::object({{"frame", frame},
                                               {"track", "tr_1"},
                                               {"action", std::string(actionName(entry.action))},
                                               {"anchor", entry.anchorSample},
                                               {"anchor_beat", beat}});
        if (entry.action == LaunchLogEntry::Action::Clip) one["clip"] = what;
        launches.push_back(std::move(one));
    }
    const Sound played = sounds(p, perf.start, perf.length, log, perf.loop);
    json::Value captured = json::Value::object({{"sample_rate", 48000},
                                                {"start", std::llround(perf.start * kBeat)},
                                                {"frames", std::llround(perf.length * kBeat)},
                                                {"launches", launches}});
    if (perf.loop)
        captured["loop"] = json::Value::object({{"start", std::llround(perf.loop->first * kBeat)},
                                                {"end", std::llround(perf.loop->second * kBeat)}});
    json::Value args = json::Value::object({{"performance", captured}});
    if (perf.pooled) args["pooled"] = true;
    const json::Value done = p.runArgs("launch.commit", args);
    const Sound laid = sounds(p, perf.start, perf.length);
    struct Edge {
        std::int64_t at, fade = 0;
    };
    std::vector<Edge> edges = {{std::llround(perf.length * kBeat)}};
    for (const LaunchLogEntry& e : log)
        edges.push_back({e.runningFrame, e.action != LaunchLogEntry::Action::Clip ? perf.fade : 0});
    // A wrap that silences a one-shot is such an edge too.
    const model::Session s = p.app->view();
    if (perf.loop && s.clips.find(id("cl_1"))->mode == model::ClipMode::Once)
        for (double at = perf.loop->second - perf.start; at < perf.length;
             at += perf.loop->second - perf.loop->first)
            edges.push_back({std::llround(at * kBeat)});
    for (const std::size_t side : {0u, 1u}) {
        std::int64_t first = -1;
        for (std::int64_t t = std::llround(perf.heardFrom * kBeat);
             t < edges.front().at && first < 0; ++t) {
            if (std::any_of(edges.begin(), edges.end(), [&](const Edge& edge) {
                    return t >= edge.at - std::max(kTick, edge.fade) && t < edge.at + edge.fade;
                }))
                continue;
            if (played[side].at(std::size_t(t)) != laid[side].at(std::size_t(t))) first = t;
        }
        const auto at = std::size_t(std::max<std::int64_t>(first, 0));
        INFO("side " << side << ", first difference at beat " << double(first) / kBeat << ": "
                     << double(played[side].at(at)) * 0x1p26 << ", laid "
                     << double(laid[side].at(at)) * 0x1p26);
        CHECK(first < 0);
    }
    return done;
}

}  // namespace

TEST_CASE("a committed piece that begins inside a clip's pass holds that pass's controllers") {
    for (const double from : {2.6, 4.0, 6.5, 7.75, 4.0 + 1.0 / 7})
        for (const bool parameter : {false, true}) {
            CAPTURE(from);
            CAPTURE(parameter);
            // Launched on beat 1, before the capture began.
            Stage stage(false);
            stage.clip({.notes = pedalled(parameter)});
            const Performance perf{.start = from, .length = 9, .moves = {{0, "cl_1"}}};
            Project& p = stage.p;
            LaunchLogEntry begun = launch(kBeat, "cl_1");
            const Sound played = sounds(p, 0, from + perf.length, {begun});
            json::Value captured = json::Value::object(
                {{"sample_rate", 48000},
                 {"start", std::llround(from * kBeat)},
                 {"frames", std::llround(perf.length * kBeat)},
                 {"launches", j(R"([{"frame": 0, "track": "tr_1", "action": "clip", "clip": "cl_1",
                                 "anchor": 24000, "anchor_beat": 1}])")}});
            p.runArgs("launch.commit", json::Value::object({{"performance", captured}}));
            const Sound laid = sounds(p, 0, from + perf.length);
            for (const std::size_t side : {0u, 1u}) {
                CAPTURE(side);
                std::int64_t first = -1;
                // A parameter's value comes a tick after its number, and where the capture began
                // between two ticks they all wait for the next.
                const int late =
                    (side && parameter ? 1 : 0) + (from * 960 != std::floor(from * 960) ? 1 : 0);
                for (auto t = std::llround(from * kBeat) + late * kTick;
                     t < std::llround((from + perf.length) * kBeat) - kTick && first < 0; ++t)
                    if (played[side][std::size_t(t)] != laid[side][std::size_t(t)]) first = t;
                INFO("first difference at beat " << double(first) / kBeat);
                CHECK(first < 0);
            }
        }
}

TEST_CASE("a clip's performance across a loop's wraps commits with its controllers") {
    const Clip clips[] = {{},
                          {.looped = true},
                          {.length = 6, .looped = true},
                          {.length = 6, .looped = true, .offset = 1.25},
                          {.length = 3},
                          {.mode = model::ClipMode::Once}};
    for (const Clip& clip : clips) {
        CAPTURE(clip.length);
        CAPTURE(clip.looped);
        CAPTURE(clip.offset);
        for (const auto& loop : {std::pair{0.0, 6.5}, std::pair{2.0, 5.0}, std::pair{1.0, 9.0}}) {
            CAPTURE(loop.first);
            for (const bool pooled : {false, true}) {
                CAPTURE(pooled);
                Stage stage;
                stage.clip(clip);
                committed(stage, {.length = 18,
                                  .loop = loop,
                                  .moves = {{1, "cl_1"}, {17, "stop"}},
                                  .pooled = pooled});
            }
        }
    }
}

TEST_CASE("a clip that repeats a part of its content commits as it was heard") {
    // An item for each pass of the part, with the notes and controllers that the pass had.
    const Clip clips[] = {
        {.window = std::pair{1., 2.}},
        {.length = 3, .window = std::pair{.5, 1.25}},
        {.length = 5, .window = std::pair{0., 1.}},
        {.offset = 1.25, .window = std::pair{.25, 1.5}},
        {.length = 6, .mode = model::ClipMode::Once, .window = std::pair{2.25, .75}},
        {.length = 2, .window = std::pair{1., 3.}},
        {.length = 3, .ownInstrument = true, .window = std::pair{.5, 1.25}}};
    for (const Clip& clip : clips) {
        CAPTURE(clip.length);
        CAPTURE(clip.window->first);
        CAPTURE(clip.window->second);
        for (const auto& loop : {std::optional<std::pair<double, double>>{}, {{1.0, 6.5}}})
            for (const bool pooled : {false, true}) {
                CAPTURE(loop.has_value());
                CAPTURE(pooled);
                Stage stage;
                stage.clip(clip);
                committed(stage, {.length = 14,
                                  .loop = loop,
                                  .moves = {{1, "cl_1"},
                                            {7.3, loop ? "stop" : "arrangement"},
                                            {9, "cl_1"},
                                            {13, "stop"}},
                                  .pooled = pooled,
                                  .fade = clip.ownInstrument ? 2 * kFade : 0});
            }
    }
}

TEST_CASE("what a clip left on is put back where playing put it back") {
    Stage stage;
    stage.clip({}).clip(
        {.notes = sequence(4, {{0, 3000, 0, 72, 70, 0}},
                           {{1000, Kind::CC, 0, 11, 30}, {1500, Kind::CC, 0, 74, 1}})});
    SUBCASE("a return to the arrangement") {
        committed(
            stage,
            {.moves = {{1, "cl_1"}, {3.75, "arrangement"}, {8, "cl_2"}, {13, "arrangement"}}});
    }
    SUBCASE("a stop, and a return later on") {
        committed(stage, {.moves = {{1, "cl_1"}, {7.5, "stop"}, {10, "arrangement"}}});
    }
    SUBCASE("a stop while the arrangement's pedal is down") {
        committed(stage, {.moves = {{4, "stop"}, {5, "arrangement"}, {12, "stop"}, {13, "cl_1"}}});
    }
    SUBCASE("another clip, and its own launch anew") {
        committed(
            stage,
            {.moves = {{1, "cl_1"}, {4.9, "cl_2"}, {9.5, "cl_1"}, {11.75, "cl_1"}, {13, "stop"}}});
    }
    SUBCASE("a clip launched while the arrangement's pedal is down, and one after it") {
        committed(stage, {.moves = {{5, "cl_2"}, {9, "cl_1"}, {13.5, "arrangement"}}});
    }
    SUBCASE("a launch from the arrangement in a later pass of the loop") {
        committed(stage, {.length = 14,
                          .loop = std::pair{0.0, 4.0},
                          .moves = {{10.5, "cl_2"}, {13, "stop"}},
                          .heardFrom = 10.5});  // the arrangement's passes aren't laid
    }
    SUBCASE("the capture's end, after which the arrangement goes on as it was") {
        // A parameter that the arrangement never sets keeps the clip's value, as while playing.
        stage.edit([](model::EditTxn& t) {
            t.modify<model::MidiSource>(
                *t.preview().takes.find(*t.preview().clips.find(id("cl_1"))->activeTake)->source,
                [](model::MidiSource& x) { x.sequence = pedalled(false); });
        });
        const Sound before = sounds(stage.p, 0, 16);
        committed(stage, {.length = 12, .moves = {{2, "cl_1"}}});
        const Sound after = sounds(stage.p, 0, 16);
        CHECK(std::equal(after[1].begin() + std::ptrdiff_t(12 * kBeat), after[1].end(),
                         before[1].begin() + std::ptrdiff_t(12 * kBeat)));
    }
}

TEST_CASE("a once clip's pedal goes up where playing left the clip") {
    for (const char* then : {"arrangement", "stop"}) {
        CAPTURE(then);
        Stage stage;
        stage.clip({.mode = model::ClipMode::Once});
        committed(stage, {.moves = {{2, "cl_1"}, {11, then}}});
    }
}

TEST_CASE("a clip's pedal goes up at whatever sample playing leaves the clip") {
    // A tick may lie less than a sample before the end, or on it but for a rounding, and there an
    // item plays nothing. Beats at tempos that round so, and all the samples of a tick.
    std::vector<std::pair<int, std::int64_t>> stops;
    for (const int bpm : {76, 113, 174})
        stops.emplace_back(bpm, std::llround(12 * 48000 * 60.0 / bpm));
    for (std::int64_t k = 0; k < 24; ++k)
        stops.emplace_back(130, std::llround(12 * 48000 * 60.0 / 130) + k);
    for (const auto& [bpm, ends] : stops)
        // A clip that has played out, and one that plays there.
        for (const bool once : {true, false}) {
            INFO("once " << once << ", to sample " << ends << " at " << bpm << " bpm");
            const double beat = 48000 * 60.0 / bpm;
            Stage stage(false);
            stage.clip({.notes = sequence(4, {{0, 900, 0, 60, 100, 0}},
                                          {{100, Kind::CC, 0, 1, 99}, {200, Kind::CC, 0, 64, 127}}),
                        .mode = once ? model::ClipMode::Once : model::ClipMode::Loop});
            Project& p = stage.p;
            p.run("tempo.set", R"({"points": [{"beat": 0, "bpm": )" + std::to_string(bpm) + "}]}");
            auto args = j(R"({"performance": {"sample_rate": 48000, "start": 0}})");
            json::Value launches = json::Value::array();
            const auto move = [&](std::int64_t frame, const char* action, const char* clip) {
                auto one = json::Value::object({{"frame", frame},
                                                {"track", "tr_1"},
                                                {"action", action},
                                                {"anchor", frame},
                                                {"anchor_beat", double(frame) / beat}});
                if (clip) one["clip"] = clip;
                launches.push_back(std::move(one));
            };
            move(std::llround(4 * beat), "clip", "cl_1");
            move(ends, "stop", nullptr);
            args["performance"]["launches"] = launches;
            args["performance"]["frames"] = ends + 24000;
            p.runArgs("launch.commit", args);
            // Also at a rate that the project has only later.
            for (const double rate : {48000.0, 44100.0}) {
                CAPTURE(rate);
                stage.edit([&](model::EditTxn& t) {
                    auto project = t.project();
                    project.sampleRate = rate;
                    t.setProject(project);
                });
                const Sound laid = sounds(p, 0, double(ends + 9600) / 24000);
                const auto at = std::size_t(std::llround(double(ends) / 48000 * rate));
                CHECK(laid[1][at - 200] != 0.f);
                CHECK(laid[1][at + 10] == 0.f);
            }
        }
}

TEST_CASE("a clip with an instrument of its own commits with its controllers") {
    for (const auto& loop :
         {std::optional<std::pair<double, double>>{}, std::optional{std::pair{0.0, 6.5}}})
        for (const double length : {4.0, 3.0}) {
            CAPTURE(length);
            CAPTURE(loop.has_value());
            Stage stage;
            stage.clip({.notes = pedalled(false), .length = length, .ownInstrument = true});
            committed(
                stage,
                {.length = 14, .loop = loop, .moves = {{4, "cl_1"}, {13.5, "stop"}}, .fade = 240});
            // Its last piece isn't cut off in what it sounds.
            const auto left = sounds(stage.p, 0, 14)[0];
            const auto stop = std::size_t(13.5 * kBeat);
            CHECK(std::abs(left[stop - 1]) > 0);
            CHECK(std::abs(left[stop - 1]) < std::abs(left[stop - 241]) / 100);
        }
}

TEST_CASE("an arrangement's own instrument fades out where a committed clip takes over") {
    Stage stage(false);
    stage.edit([&](model::EditTxn& t) {
        model::Take take = Stage::take(t, arrangement16());
        take.chain = {t.create(engine_fixture::fxOf(kState))};
        model::Item item;
        item.track = id("tr_1");
        item.length = 16;
        item.takes = {t.create(take)};
        item.activeTake = item.takes.front();
        t.create(item);
    });
    stage.clip({.notes = sequence(4, {{0, 900, 0, 60, 100, 0}}, {})});
    stage.p.runArgs("launch.commit",
                    json::parse(R"({"performance": {"sample_rate": 48000, "start": 0,
                        "frames": 192000, "launches": [{"frame": 48000, "track": "tr_1",
                        "action": "clip", "clip": "cl_1", "anchor": 48000, "anchor_beat": 2}]}})")
                        .value());
    const auto left = sounds(stage.p, 0, 2)[0];
    CHECK(std::abs(left[47999]) > 0);
    CHECK(std::abs(left[47999]) < std::abs(left[47759]) / 100);
}

TEST_CASE("a committed clip is written with no more than it needs") {
    // Nothing to put right: one looped item of the clip's own notes and controllers.
    Stage stage(false);
    stage.clip({.notes = sequence(4, {{0, 900, 0, 60, 100, 0}},
                                  {{100, Kind::CC, 0, 1, 40}, {3000, Kind::CC, 0, 1, 0}})});
    json::Value done = committed(stage, {.moves = {{0, "cl_1"}, {12, "stop"}}});
    REQUIRE(done["items"].asArray().size() == 1);
    const model::Session s = stage.p.app->view();
    const model::Item& item = *s.items.find(id(done["items"].asArray()[0].asString().c_str()));
    CHECK(item.loop);
    CHECK(s.midi.find(*s.takes.find(*item.activeTake)->source)->sequence.controls.size() == 2);
}

TEST_CASE("notes that no item or clip uses are not left behind where controllers are written") {
    Stage stage(false);
    stage.clip({});
    const json::Value done = committed(stage, {.moves = {{0, "cl_1"}, {11, "stop"}}});
    const model::Session s = stage.p.app->view();
    CHECK(s.items.size() == 2);
    CHECK(s.midi.size() == s.items.size() + s.clips.size());
}

TEST_CASE("clips' shared notes stay as they are where a committed piece needs controllers") {
    Stage stage(false);
    stage.clip({});
    committed(stage, {.moves = {{0, "cl_1"}, {11, "stop"}}, .pooled = true});
    const model::Session s = stage.p.app->view();
    const auto source = *s.takes.find(*s.clips.find(id("cl_1"))->activeTake)->source;
    CHECK(s.midi.find(source)->sequence == pedalled());
    // The last pass, which puts the pedal up, has notes of its own; the others share.
    std::size_t shared = 0, own = 0;
    for (const auto& e : s.items)
        ++(s.takes.find(*e.value->activeTake)->source == source ? shared : own);
    CHECK(shared == 1);
    CHECK(own == 1);
    CHECK(s.midi.size() == 2);
}
