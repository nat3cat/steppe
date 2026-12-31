// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// A transport loop on a track that waits for another's latency (docs/specs/realtime.md): what the
// loop repeats is the same as without the wait, to the last frame of each pass.
#include <map>

#include "launcher/clip_player_support.h"
#include "playback/chase_fixture.h"

namespace {

using namespace chase_fixture;
using namespace clip_player_test;

// Notes and controllers before the loop [2, 4), in it and across its edges.
Song loopedSong(Where where) {
    Song song{.where = where};
    song.notes = {{1800, 90, 0, 50, 100, 0}, {1900, 200, 0, 52, 90, 0}, {2400, 480, 0, 60, 100, 0},
                  {3600, 230, 0, 64, 80, 0}, {3830, 400, 0, 67, 70, 0}, {3835, 2, 0, 69, 60, 0},
                  {3839, 30, 0, 71, 50, 0}};
    song.controls = {{1000, midi::ControlKind::CC, 0, 1, 20},
                     {3000, midi::ControlKind::CC, 0, 1, 60},
                     {3836, midi::ControlKind::CC, 0, 1, 90}};
    return song;
}

OfflineResult looped(const model::Session& session, double from, double seconds,
                     std::uint32_t block) {
    auto pool = makePool();
    OfflineSettings settings{
        .startSeconds = from, .endSeconds = from + seconds, .blockSize = block};
    settings.loop = {1.0, 2.0};
    return requireValue(renderOffline(session, pool, settings));
}

// The first frame where they differ, or -1.
std::int64_t apart(const OfflineResult& a, const OfflineResult& b) {
    REQUIRE(a.audio.frames() == b.audio.frames());
    for (std::size_t t = 0; t < a.audio.frames(); ++t)
        for (std::size_t side = 0; side < 2; ++side)
            if (a.audio.channels[side][t] != b.audio.channels[side][t]) return std::int64_t(t);
    return -1;
}

}  // namespace

TEST_CASE("a loop's passes end the same on a track that waits for another's latency") {
    for (const double from : {0.0, 1.0, 1.5}) {
        CAPTURE(from);
        for (const std::uint32_t block : {512u, 48u}) {
            CAPTURE(block);
            const auto plain = looped(songSession(loopedSong(Where::Track)), from, 4, block);
            CHECK(apart(looped(songSession(loopedSong(Where::Waiting)), from, 4, block), plain) ==
                  -1);
            const auto take = looped(songSession(loopedSong(Where::Take)), from, 4, block);
            CHECK(apart(looped(songSession(loopedSong(Where::LateTake)), from, 4, block), take) ==
                  -1);
        }
    }
}

TEST_CASE("a take's instrument is fresh in every pass of a loop that has a gap for it") {
    // The volume, which nothing but a reset puts back, is turned down in each pass. An item ends
    // before the loop does, or begins after it, or both, by less than a block or by more.
    struct Gap {
        double before, after;  // ticks
        bool fresh = true;
    };
    for (const Where where : {Where::Take, Where::LateTake})
        for (const Gap gap : {Gap{0, 12}, Gap{12, 0}, Gap{3, 5}, Gap{0, 60}, Gap{0, 0, false}}) {
            CAPTURE(int(where));
            CAPTURE(gap.before);
            CAPTURE(gap.after);
            Song song{.where = where};
            song.position = gap.before ? 2 + gap.before / 960 : 0;
            song.length = 4 - gap.after / 960 - song.position;
            song.offset = song.position;
            song.notes = {{2400, 480, 0, 60, 100, 0}, {3600, 300, 0, 64, 80, 0}};
            song.controls = {{3000, midi::ControlKind::CC, 0, 7, 30}};
            const auto session = songSession(song);
            const auto want = looped(session, 1.0, 2.2, 512);
            // At a beat and a half in the second pass, before the volume goes down again.
            CHECK((want.audio.channels[1][48000 + 20000] == want.audio.channels[1][20000]) ==
                  gap.fresh);
            CHECK(want.audio.channels[1][40000] != want.audio.channels[1][20000]);
            for (const std::uint32_t block : {1024u, 48u, 16u}) {
                CAPTURE(block);
                CHECK(apart(looped(session, 1.0, 2.2, block), want) == -1);
            }
        }
}

namespace {

// loopedSong, sent to the instrument's track from behind an effect that is late (`late`), and to a
// track that needs it early for its own late effect (`branched`: then the first send waits).
model::Session sentLate(bool late, bool branched) {
    const auto session = songSession(loopedSong(Where::Sent));
    model::EditTxn t(session, session.version + 1);
    Id from;
    for (const auto& route : session.routes)
        if (route.value->midi) from = *route.value->from.track;
    REQUIRE(from != Id{});
    if (branched) {
        const Id other = engine_fixture::addChannel(t);
        engine_fixture::addFx(t, other, engine_fixture::fxOf("com.suppleaudio.test.gain", late));
        model::Route send;
        send.from.track = from;
        send.to.track = other;
        send.midi = model::MidiRouting{};
        t.create(send);
    } else {
        engine_fixture::addFx(t, from, engine_fixture::fxOf("com.suppleaudio.test.gain", late));
    }
    return requireValue(t.commit());
}

}  // namespace

TEST_CASE("a loop's passes end the same on a track whose notes wait in a send") {
    for (const bool branched : {false, true})
        for (const double from : {0.0, 1.0, 1.5})
            for (const std::uint32_t block : {512u, 48u}) {
                CAPTURE(branched);
                CAPTURE(from);
                CAPTURE(block);
                CHECK(apart(looped(sentLate(true, branched), from, 4, block),
                            looped(sentLate(false, branched), from, 4, block)) == -1);
            }
}

namespace {

constexpr std::int64_t kRenderBlock = 64;
const std::array<EngineOptions, 2> kFineGrained{
    kInCallback, EngineOptions{.renderBlock = kRenderBlock, .workers = 0}};

}  // namespace

TEST_CASE("a new plan loses no note whose end waits in a send" * doctest::description("rt")) {
    // Notes a few frames long, and long ones that end while the plan is taken, on a track or made
    // by an effect of it.
    for (const model::Tap tap : {model::Tap::PreFx, model::Tap::PostFader})
        for (const bool made : {false, true}) {
            if (made && tap == model::Tap::PreFx) continue;
            CAPTURE(int(tap));
            CAPTURE(made);
            const auto song = sentLate(true, false);
            model::EditTxn t(song, song.version + 1);
            for (const auto& route : song.routes) {
                if (!route.value->midi) continue;
                t.modify<model::Route>(route.id, [&](model::Route& r) { r.tap = tap; });
                if (made)
                    engine_fixture::addFx(t, *route.value->from.track,
                                          engine_fixture::fxOf("com.suppleaudio.test.note-echo"));
            }
            const auto session = requireValue(t.commit());
            model::EditTxn more(session, session.version + 1);
            engine_fixture::addChannel(more);
            const auto edited = requireValue(more.commit());
            // The renderer hands over between two of its blocks, which are counted from where the
            // song starts. For the frames between them that is a little later.
            std::map<std::int64_t, OfflineResult> want;
            for (std::int64_t late = 0; late < kRenderBlock; late += 16)
                want[late] = rendered(session, 1.75 + double(late) / 48000, 2.5);
            for (const EngineOptions& options : kFineGrained) {
                INFO(std::string(nameOf(options)));
                // The notes at 1.9948 s and 1.9974 s are 50 and 750 frames long.
                const auto edits = [&](Playing& live, std::int64_t late, std::int64_t at) {
                    live.engine.seek(1.75 + double(late) / 48000);
                    live.engine.play();
                    return live.loadAfter(at, edited);
                };
                Playing trial(session, options, 16, 0);
                const std::int64_t ahead = edits(trial, 0, 9600) - 9600;
                for (std::int64_t at = 11680; at < 12160; at += 16) {
                    CAPTURE(at);
                    const std::int64_t late = at % kRenderBlock;
                    Playing live(session, options, 16, 24000);
                    CHECK(edits(live, late, at - late - ahead) == at - late);
                    live.run(22000 - live.asked);
                    live.heard(live.began(), want[late], 20000);
                }
            }
        }
}

namespace {

// loopedSong as a clip of its track, on the track's instrument or on one of its own.
struct Launched {
    model::Session session;
    LaunchRequest request;
};
Launched launchedSong(bool ownInstrument) {
    const auto song = songSession(loopedSong(ownInstrument ? Where::Take : Where::Track));
    model::EditTxn t(song, song.version + 1);
    const auto& item = *song.items.begin();
    model::Clip clip;
    clip.track = item.value->track;
    clip.scene = t.create(model::Scene{"A", "", 0});
    clip.length = 4;
    clip.takes = item.value->takes;
    clip.activeTake = item.value->activeTake;
    t.remove<model::Item>(item.id);
    const Id made = t.create(clip);
    return {requireValue(t.commit()), {.track = clip.track, .clip = made}};
}

// A plan that takes over in the loop's second pass or shortly before it, on the wrap itself too,
// changes nothing in what is heard of `song`, also where all of it waits for 256 frames: then the
// renderer, whose blocks begin anew at a wrap, hands over as well while the end of the pass is
// still to be played.
void newPlanAtWrap(const model::Session& song, const LaunchRequest* launched = nullptr) {
    for (const int waits : {0, 4}) {
        CAPTURE(waits);
        model::EditTxn later(song, song.version + 1);
        const Id other = engine_fixture::addChannel(later);
        for (int i = 0; i < waits; ++i)
            engine_fixture::addFx(later, other,
                                  engine_fixture::fxOf("com.suppleaudio.test.gain", true));
        const auto session = requireValue(later.commit());
        model::EditTxn t(session, session.version + 1);
        engine_fixture::addChannel(t);
        const auto edited = requireValue(t.commit());
        constexpr std::int64_t kFrames = 64000, kWrap = 48000;
        std::optional<OfflineResult> want;
        for (const EngineOptions& options : kFineGrained) {
            INFO(std::string(nameOf(options)));
            const auto turned = [&](Playing& live, std::int64_t at) {
                live.engine.setLoop(1.0, 2.0, true);
                live.engine.seek(1.0);
                if (launched)
                    REQUIRE(
                        live.engine.launch(std::span(launched, 1), model::LaunchQuantize::None));
                live.engine.play();
                return live.loadAfter(at, edited);
            };
            Playing trial(session, options, 16, 0);
            const std::int64_t ahead = turned(trial, 24000) - 24000;
            const std::int64_t step = options.anticipative || waits > 0 ? kRenderBlock : 16;
            for (std::int64_t at = kWrap - 64; at <= kWrap + std::max(1, waits) * 64; at += step) {
                CAPTURE(at);
                Playing live(session, options, 16, kFrames + 4000);
                CHECK(turned(live, at - ahead) == at);
                live.run(kFrames + 2000 - live.asked);
                live.engine.service();
                if (!want) {
                    auto pool = makePool();
                    OfflineSettings settings{.startSeconds = 1.0, .endSeconds = 2.5};
                    settings.loop = {1.0, 2.0};
                    settings.launches = live.engine.launchLog();
                    CHECK(settings.launches.size() == (launched ? 1 : 0));
                    want = requireValue(renderOffline(session, pool, settings));
                }
                live.heard(live.began(), *want, kFrames);
            }
        }
    }
}

}  // namespace

TEST_CASE("a waiting loop's notes play as they are rendered" * doctest::description("rt")) {
    std::vector<model::Session> songs{sentLate(true, false), sentLate(true, true)};
    for (const Where where : {Where::Waiting, Where::LateTake})
        songs.push_back(songSession(loopedSong(where)));
    constexpr std::int64_t kFrames = 4 * 48000;
    for (const model::Session& session : songs) {
        CAPTURE(&session - songs.data());
        const auto want = looped(session, 1.5, 4, 512);
        for (const EngineOptions& options : kBothExecutors) {
            CAPTURE(nameOf(options));
            CAPTURE(options.workers);
            Playing live(session, options, 48, kFrames + 4000);
            live.engine.setLoop(1.0, 2.0, true);
            live.engine.seek(1.5);
            live.engine.play();
            live.run(kFrames + 2000);
            live.heard(live.began(), want, kFrames);
        }
    }
}

TEST_CASE("a new plan plays the end of a pass that is still to be heard" *
          doctest::description("rt")) {
    for (const Where where : {Where::Track, Where::Take, Where::LateTake, Where::Sent,
                              Where::Relayed, Where::Waiting}) {
        CAPTURE(int(where));
        newPlanAtWrap(songSession(loopedSong(where)));
    }
    for (const bool branched : {false, true}) {
        CAPTURE(branched);
        newPlanAtWrap(sentLate(true, branched));
    }
    for (const bool ownInstrument : {false, true}) {
        CAPTURE(ownInstrument);
        const Launched song = launchedSong(ownInstrument);
        newPlanAtWrap(song.session, &song.request);
    }
}

namespace {

// What a loop repeats on tr_1, and what else hangs on it.
struct Content {
    std::string name;
    void (*build)(Project&);
    std::vector<LaunchLogEntry> launches = {};
};

void rampItem(Project& p) {
    p.runArgs("item.add",
              json::Value::object({{"track", "tr_1"},
                                   {"position", 0},
                                   {"audio_file", p.ramp("ramp.wav", 240000).string()}}));
}
// A gain in `take`'s own chain; its id.
std::string takeEffect(Project& p, const std::string& take) {
    auto fx = j(R"({"plugin": "com.suppleaudio.test.gain"})");
    fx["take"] = take;
    auto patch = j(R"({"patch": {"params": {"gain": -6}}})");
    patch["fx"] = p.runArgs("fx.add", fx)["fx"];
    p.runArgs("fx.patch.merge", patch);
    return patch["fx"].asString();
}
// A step in the loop's last 32 frames, a ramp from its start on.
constexpr const char* kPoints = R"([{"beat": 0, "value": -20}, {"beat": 2, "value": -6},
    {"beat": 3, "value": 0, "shape": "square"}, {"beat": 3.999, "value": -12, "shape": "square"},
    {"beat": 4, "value": 0}])";
json::Value envelope(json::Value args, const char* param) {
    args["param"] = param;
    args["points"] = j(kPoints);
    return args;
}
void clips(Project& p) {
    rampItem(p);
    auto args = j(R"({"track": "tr_1", "scene": "sc_1"})");
    args["audio_file"] = p.ramp("clip.wav", 48000).string();
    p.runArgs("clip.add", args);
    p.run("clip.set", R"({"clip": "cl_1", "length": 0.3})");
    args["scene"] = "sc_2";
    p.runArgs("clip.add", args);
    p.run("clip.set", R"({"clip": "cl_2", "mode": "once", "length": 0.5})");
}

const std::vector<Content> kContents{
    {"an item", rampItem},
    {"an item with its own effect",
     [](Project& p) {
         rampItem(p);
         takeEffect(p, "tk_1");
     }},
    {"envelopes of the strip",
     [](Project& p) {
         rampItem(p);
         p.runArgs("env.add", envelope(j(R"({"track": "tr_1"})"), "volume"));
         p.runArgs("env.add", envelope(j(R"({"track": "tr_1"})"), "pan"));
     }},
    {"envelopes of an effect and a send",
     [](Project& p) {
         rampItem(p);
         p.run("fx.add", R"({"track": "tr_1", "plugin": "com.suppleaudio.test.gain"})");
         p.runArgs("env.add", envelope(j(R"({"fx": "fx_1"})"), "gain"));
         p.run("track.add", R"({"name": "Send", "type": "buss"})");
         auto send = j("{}");
         send["route"] = p.run("route.add", R"({"from": "tr_1", "to": "tr_2"})")["id"];
         p.runArgs("env.add", envelope(send, "volume"));
     }},
    {"a master's envelope",
     [](Project& p) {
         rampItem(p);
         p.runArgs("env.add", envelope(j(R"({"track": "tr_0"})"), "volume"));
     }},
    {"a send from ahead of a late effect",
     [](Project& p) {
         rampItem(p);
         auto late = p.run("fx.add", R"({"track": "tr_1", "plugin": "com.suppleaudio.test.gain"})");
         auto patch = j(R"({"patch": {"params": {"latency": "short"}}})");
         patch["fx"] = late["fx"];
         p.runArgs("fx.patch.merge", patch);
         p.run("track.add", R"({"name": "Send", "type": "buss"})");
         auto send = j("{}");
         send["route"] =
             p.run("route.add", R"({"from": "tr_1", "to": "tr_2", "tap": "pre_fx"})")["id"];
         p.runArgs("env.add", envelope(send, "volume"));
     }},
    {"a rack that hears a track's notes", [](Project& p) { rackFollows(p, false); }},
    {"a rack whose plug-in is late",
     [](Project& p) {
         rackFollows(p, false);
         p.run("module.add", R"({"rack": "rk_1", "plugin": "com.suppleaudio.test.sine"})");
         auto late =
             p.run("module.add", R"({"rack": "rk_1", "plugin": "com.suppleaudio.test.gain"})");
         for (const char* cable : {R"({"from": "mo_2.pitch", "to": "mo_3.pitch"})",
                                   R"({"from": "mo_2.gate", "to": "mo_3.gate"})",
                                   R"({"from": "mo_3.out_l", "to": "mo_4.in_l"})",
                                   R"({"from": "mo_4.out_l", "to": "mo_1.r"})"})
             p.run("cable.add", cable);
         auto patch = j(R"({"patch": {"params": {"latency": "short"}}})");
         patch["fx"] = late["fx"];
         p.runArgs("fx.patch.merge", patch);
     }},
    {"a frozen track",
     [](Project& p) {
         rampItem(p);
         p.run("track.freeze", R"({"track": "tr_1"})");
     }},
    // In the loop's first pass, and in the last frames of its second.
    {"a clip that loops", clips, {launch(30000, "cl_1"), launch(95980, "cl_1")}},
    {"a clip that plays once", clips, {launch(60000, "cl_2"), launch(100000, "cl_2")}},
    {"a clip and the song after it",
     clips,
     {launch(30000, "cl_1"), back(95990, LaunchLogEntry::Action::Arrangement)}},
    {"a clip with its own effect",
     [](Project& p) {
         clips(p);
         takeEffect(p, takeOf(p, "cl_1"));
     },
     {launch(30000, "cl_1")}},
    {"a clip's notes",
     [](Project& p) {
         p.run("fx.add", R"({"track": "tr_1", "plugin": "com.suppleaudio.test.sine"})");
         p.run("item.add",
               R"({"track": "tr_1", "bar": 1, "notation": "voice bass; 1: G3:h A3:h | B3:w"})");
         p.run(
             "clip.add",
             R"({"track": "tr_1", "scene": "sc_1", "notation": "voice bass; 1: C3:e E3:q. G3:h"})");
     },
     {launch(30000, "cl_1")}},
    {"a clip with its own late instrument",
     [](Project& p) {
         p.run("clip.add",
               R"({"track": "tr_1", "scene": "sc_1", "notation": "voice bass; 1: C3:h D3:h"})");
         auto sine = j(R"({"plugin": "com.suppleaudio.test.sine"})");
         sine["take"] = takeOf(p, "cl_1");
         p.runArgs("fx.add", sine);
         auto late = j(R"({"patch": {"params": {"latency": "short"}}})");
         late["fx"] = takeEffect(p, takeOf(p, "cl_1"));
         p.runArgs("fx.patch.merge", late);
     },
     {launch(30000, "cl_1")}},
};

OfflineResult looped(Project& p, const Content& content, double seconds, std::uint32_t block,
                     std::pair<double, double> loop = {1.0, 2.0}) {
    auto pool = makePool();
    OfflineSettings settings{.endSeconds = seconds, .blockSize = block};
    settings.loop = loop;
    settings.projectDir = p.app->projectDir();
    settings.launches = content.launches;
    return requireValue(renderOffline(p.app->head(), pool, settings));
}

// How far apart two are that heard `frames` frames, each its own latency late.
double apart(const Live& a, const Live& b, std::int64_t frames) {
    const auto n = frames - std::max(a.latency, b.latency);
    return maxDiff(a.left, a.latency, std::vector<float>(b.left.begin() + b.latency, b.left.end()),
                   n);
}

// Another track's effects, each 64 frames late, hold the rest of the song up.
void wait(Project& p, int effects = 1) {
    const auto other = p.run("track.add", R"({"name": "Other"})")["track"].asString();
    auto fx = j(R"({"plugin": "com.suppleaudio.test.gain",
                    "patch": {"schema": "supple.test-gain-patch/1.0",
                              "params": {"latency": "short"}}})");
    fx["track"] = other;
    while (effects-- > 0) p.runArgs("fx.add", fx);
}

// Loops shorter than what waits is late, by several passes. (Multiples of a step of an effect's
// envelopes, whose grid is the transport's.)
const std::vector<std::pair<double, double>> kShorterLoops{{1.0, 1.0 + 32.0 / 48000},
                                                           {1.0, 1.0 + 320.0 / 48000}};

}  // namespace

TEST_CASE("whatever a loop repeats is the same where it waits for another's latency") {
    for (const Content& content : kContents) {
        CAPTURE(content.name);
        Project p;
        content.build(p);
        const auto plain = looped(p, content, 4, 512);
        CHECK(std::ranges::any_of(plain.audio.channels[0], [](float x) { return x != 0; }));
        std::vector<OfflineResult> shorter;
        for (const auto& loop : kShorterLoops)
            shorter.push_back(looped(p, content, 1.1, 512, loop));
        for (const int effects : {1, 9}) {  // 64 frames, then 640
            wait(p, effects);
            for (const std::uint32_t block : {512u, 48u}) {
                CAPTURE(effects);
                CAPTURE(block);
                if (effects == 1) CHECK(apart(looped(p, content, 4, block), plain) == -1);
                for (std::size_t i = 0; i < shorter.size(); ++i)
                    CHECK(apart(looped(p, content, 1.1, block, kShorterLoops[i]), shorter[i]) ==
                          -1);
            }
        }
    }
}

TEST_CASE("a loop is the same where a take's or a clip's own effect is late") {
    for (const bool clip : {false, true}) {
        CAPTURE(clip);
        Project p;
        Content content{"", clip ? clips : rampItem, {}};
        if (clip) content.launches = {launch(30000, "cl_1")};
        content.build(p);
        const std::string take = clip ? takeOf(p, "cl_1") : "tk_1";
        const std::string first = takeEffect(p, take);
        std::vector<std::string> late(10);
        for (std::string& fx : late) fx = takeEffect(p, take);
        if (!clip) p.runArgs("env.add", envelope(j(R"({"fx": ")" + first + "\"}"), "gain"));
        const auto plain = looped(p, content, 4, 512);
        std::vector<OfflineResult> shorter;
        for (const auto& loop : kShorterLoops)
            shorter.push_back(looped(p, content, 1.1, 512, loop));
        for (const std::string& fx : late)
            p.run("fx.patch.merge",
                  R"({"fx": ")" + fx + R"(", "patch": {"params": {"latency": "short"}}})");
        for (const bool waiting : {false, true}) {
            CAPTURE(waiting);
            if (waiting) wait(p);
            for (const std::uint32_t block : {512u, 48u}) {
                CAPTURE(block);
                CHECK(apart(looped(p, content, 4, block), plain) == -1);
                for (std::size_t i = 0; i < shorter.size(); ++i)
                    CHECK(apart(looped(p, content, 1.1, block, kShorterLoops[i]), shorter[i]) ==
                          -1);
            }
        }
    }
}

TEST_CASE("an item's envelopes are the same in a short loop, however late its effects are") {
    // The item fills only a part of a loop of 640 frames: a pass of it is over while the passes
    // that follow are on their way through its effects.
    const std::pair<double, double> loop{1.0, 1.0 + 640.0 / 48000};
    for (const auto& [from, to] : {std::pair{0, 416}, {192, 640}, {192, 416}, {-4800, 9600}}) {
        CAPTURE(from);
        CAPTURE(to);
        Project p;
        p.runArgs("item.add",
                  json::Value::object({{"track", "tr_1"},
                                       {"position", 2 + from / 24000.0},
                                       {"length", (to - from) / 24000.0},
                                       {"audio_file", p.ramp("ramp.wav", 48000).string()}}));
        const std::string first = takeEffect(p, "tk_1");
        std::vector<std::string> late(30);
        for (std::string& fx : late) fx = takeEffect(p, "tk_1");
        auto args = json::Value::object({{"fx", first}, {"param", "gain"}});
        args["points"] = j(R"([{"beat": 1.9, "value": -3}, {"beat": 2, "value": -12},
                               {"beat": 2.01, "value": 0}, {"beat": 2.0266, "value": -9}])");
        p.runArgs("env.add", args);
        const Content content{"", {}, {}};
        const auto plain = looped(p, content, 1.2, 512, loop);
        CHECK(std::ranges::any_of(plain.audio.channels[0], [](float x) { return x != 0; }));
        for (const std::string& fx : late)
            p.run("fx.patch.merge",
                  R"({"fx": ")" + fx + R"(", "patch": {"params": {"latency": "short"}}})");
        for (const std::uint32_t block : {512u, 48u}) {
            CAPTURE(block);
            CHECK(apart(looped(p, content, 1.2, block, loop), plain) == -1);
        }
    }
}

TEST_CASE("an effect of a take that keeps time itself starts with it, whatever the blocks") {
    // An oscillator that runs on by itself, times what comes in.
    const std::vector<std::uint8_t> state{26, CLAP_PROCESS_CONTINUE, 0, 0};
    for (const double rate : {1.0, 0.9}) {
        CAPTURE(rate);
        Project p;
        rampItem(p);
        p.run("item.set", R"({"item": "it_1", "position": 0.7013, "length": 2.5})");
        p.runArgs("transport.playrate.set",
                  json::Value::object({{"rate", rate}, {"preserve_pitch", false}}));
        model::EditTxn t(p.app->head(), p.app->head().version + 1);
        model::FxInstance fx;
        fx.plugin.id = "com.suppleaudio.test.edge";
        fx.state = "sha256:oscillator";
        t.putBlob(*fx.state, std::make_shared<const model::Blob>(model::Blob{state}));
        const model::Id id = t.create(fx);
        t.modify<model::Take>(*model::Id::parse("tk_1"), [&](auto& x) { x.chain = {id}; });
        const auto session = requireValue(t.commit());
        // From the start; from behind the item, which the loop then enters in its middle.
        for (const auto& [from, loop] :
             {std::pair{0.0, std::pair{0.0, 0.0}}, {0.0, {0.2, 1.3}}, {1.7, {1.0, 2.0}}}) {
            if (rate != 1 && loop.second > 0) continue;  // no render follows both
            CAPTURE(from);
            const auto render = [&, start = from, round = loop](std::uint32_t block) {
                auto pool = makePool();
                OfflineSettings settings{
                    .startSeconds = start, .endSeconds = start + 3, .blockSize = block};
                if (round.second > 0) settings.loop = round;
                settings.projectDir = p.app->projectDir();
                return requireValue(renderOffline(session, pool, settings));
            };
            const auto want = render(512);
            CHECK(std::ranges::any_of(want.audio.channels[0], [](float x) { return x != 0; }));
            for (const std::uint32_t block : {37u, 48u, 1024u}) {
                CAPTURE(block);
                CHECK(apart(render(block), want) == -1);
            }
        }
    }
}

TEST_CASE("a loop is the same where a clip's own instrument is late") {
    // One note over the loop's end, one at its start.
    Project p;
    p.run("item.add", R"({"track": "tr_1", "bar": 1, "notation": "voice bass; 1: G3:w"})");
    p.run(
        "clip.add",
        R"({"track": "tr_1", "scene": "sc_1", "notation": "voice bass; 1: C3:h D3:e E3:q G3:e"})");
    const std::string take = takeOf(p, "cl_1");
    auto sine = j(R"({"plugin": "com.suppleaudio.test.sine"})");
    sine["take"] = take;
    p.runArgs("fx.add", sine);
    const std::string late = takeEffect(p, take);
    const Content content{"", {}, {launch(30000, "cl_1")}};
    const auto plain = looped(p, content, 4, 512);
    p.run("fx.patch.merge",
          R"({"fx": ")" + late + R"(", "patch": {"params": {"latency": "short"}}})");
    for (const bool waiting : {false, true}) {
        CAPTURE(waiting);
        if (waiting) wait(p);
        for (const std::uint32_t block : {512u, 48u, 16u}) {
            CAPTURE(block);
            CHECK(apart(looped(p, content, 4, block), plain) == -1);
        }
    }
}

TEST_CASE("a waiting loop plays as it is rendered" * doctest::description("rt")) {
    for (const Content& content : kContents) {
        CAPTURE(content.name);
        Project p;
        content.build(p);
        wait(p);
        for (const bool live : {false, true}) {
            CAPTURE(live);
            // An armed track plays in the callback, whatever renders the others ahead.
            if (live && content.name == "a frozen track") continue;  // it can't be armed
            if (live) p.run("track.set", R"({"track": "tr_1", "armed": true, "monitor": "on"})");
            for (const EngineOptions& options : kBothExecutors) {
                if (live && !options.anticipative) continue;
                CAPTURE(nameOf(options));
                std::vector<Step> steps;
                for (const LaunchLogEntry& e : content.launches) {
                    LaunchRequest ask;
                    ask.track = e.track;
                    ask.action = e.action;
                    ask.clip = e.clip;
                    steps.push_back({e.runningFrame / 256, {ask}, model::LaunchQuantize::None});
                }
                const Live played = playLive(p.app->head(), p.app->projectDir(), options, 256,
                                             4 * 48000, steps, std::pair{1.0, 2.0});
                CHECK(played.log.size() == content.launches.size());
                Content heard = content;
                heard.launches = played.log;
                const auto want = looped(p, heard, 4, 512);
                CHECK(maxDiff(played.left, played.latency, want.audio.channels[0],
                              4 * 48000 - played.latency) == 0.0);
            }
        }
    }
}

TEST_CASE("a loop changed again and again while its passes are on their way is heard as they were" *
          doctest::description("rt")) {
    // At 96000, 96960 and 97888 the song goes back, each time in another loop, and then on past
    // them all, before the first of it is heard. (All of them on the grid of an effect's
    // envelopes, which is the transport's, and so far ahead that no change needs a new epoch.)
    constexpr std::uint32_t kBlock = 32;
    constexpr std::int64_t kFrames = 120000;
    const std::vector<std::pair<std::int64_t, LoopRange>> changes{{2000, {95072, 96000, true}},
                                                                  {96064, {94848, 96032, true}},
                                                                  {97024, {94784, 95776, true}},
                                                                  {97952, {}}};
    for (const Content& content : kContents) {
        CAPTURE(content.name);
        std::vector<Step> steps;
        if (!content.launches.empty()) {
            const LaunchLogEntry& e = content.launches.front();
            LaunchRequest ask;
            ask.track = e.track;
            ask.action = e.action;
            ask.clip = e.clip;
            // (On a beat, wherever the renderer is as it is asked for.)
            steps.push_back({e.runningFrame / kBlock, {ask}, model::LaunchQuantize::Beat});
        }
        for (const auto& [at, loop] : changes) {
            Step step{at / kBlock, {}};
            step.loop = loop;
            steps.push_back(step);
        }
        std::ranges::stable_sort(steps, {}, &Step::cycle);
        for (EngineOptions options : kBothExecutors) {
            CAPTURE(nameOf(options));
            options.renderBlock = 64;
            options.renderAheadMs = 10;
            std::vector<Live> played;
            for (const int late : {0, 32}) {
                Project p;
                content.build(p);
                if (late > 0) wait(p, late);
                played.push_back(
                    playLive(p.app->head(), p.app->projectDir(), options, kBlock, kFrames, steps));
            }
            CHECK(played[1].latency == 2048);
            CHECK(apart(played[1], played[0], kFrames) == 0.0);
        }
    }
}

TEST_CASE("under a playrate a loop's passes end the same where they wait" *
          doctest::description("rt")) {
    for (const Content& content : kContents) {
        CAPTURE(content.name);
        if (content.name == "a frozen track") continue;  // it plays at unity only
        std::vector<Live> played;
        for (const bool waiting : {false, true}) {
            Project p;
            content.build(p);
            p.run("transport.playrate.set", R"({"rate": 1.25, "preserve_pitch": false})");
            if (waiting) wait(p);
            std::vector<Step> steps;
            for (const LaunchLogEntry& e : content.launches) {
                LaunchRequest ask;
                ask.track = e.track;
                ask.action = e.action;
                ask.clip = e.clip;
                steps.push_back({e.runningFrame / 256, {ask}, model::LaunchQuantize::None});
            }
            played.push_back(playLive(p.app->head(), p.app->projectDir(), kInCallback, 256,
                                      4 * 48000, steps, std::pair{1.0, 2.0}));
        }
        CHECK(played[0].log.size() == content.launches.size());
        CHECK(apart(played[1], played[0], 4 * 48000) == 0.0);
    }
}

TEST_CASE("a first playrate plays the end of a pass that is still to be heard" *
          doctest::description("rt")) {
    // An envelope that is at one everywhere: the song's clock begins, and nothing else changes. The
    // track waits for 256 frames.
    model::Session session = songSession(loopedSong(Where::Track));
    model::EditTxn late(session, session.version + 1);
    const Id other = engine_fixture::addChannel(late);
    for (int i = 0; i < 4; ++i)
        engine_fixture::addFx(late, other, engine_fixture::fxOf("com.suppleaudio.test.gain", true));
    session = requireValue(late.commit());
    model::EditTxn t(session, session.version + 1);
    model::Envelope rate;
    rate.target = {model::kMaster, "playrate"};
    rate.points = {{0, 1, model::PointShape::Square}, {100, 1, model::PointShape::Square}};
    t.create(rate);
    const auto edited = requireValue(t.commit());
    constexpr std::int64_t kFrames = 64000;
    auto pool = makePool();
    OfflineSettings settings{.startSeconds = 1.0, .endSeconds = 2.5};
    settings.loop = {1.0, 2.0};
    const auto want = requireValue(renderOffline(session, pool, settings));
    for (const EngineOptions& options :
         {kInCallback, EngineOptions{.renderBlock = 64, .workers = 0}}) {
        INFO(std::string(nameOf(options)));
        // Loads the playrate `at` frames into the song; the frame that the clock begins at.
        const auto rated = [&](Playing& live, std::int64_t at) {
            live.engine.setLoop(1.0, 2.0, true);
            live.engine.seek(1.0);
            live.engine.play();
            live.run(at);
            // What may be rendered ahead is, so the clock begins as far from `at` each time.
            if (options.anticipative) engine_fixture::settle(live.engine);
            REQUIRE(live.engine.load(edited));
            return EngineTestAccess::preparedHand(live.engine);
        };
        Playing trial(session, options, 64, 0);
        const std::int64_t ahead = rated(trial, 24000) - 24000;
        // The loop turns at 48000, and what the track still has to play of the pass is heard until
        // 48256.
        for (std::int64_t begins = 48000 - 64; begins <= 48000 + 256; begins += 64) {
            CAPTURE(begins);
            Playing live(session, options, 64, kFrames + 8000);
            CHECK(rated(live, begins - ahead) == begins);
            live.run(kFrames + 4000 - (begins - ahead));
            live.engine.service();
            live.heard(live.began(), want, kFrames);
        }
    }
}

TEST_CASE("arming what waits as a loop turns is not heard" * doctest::description("rt")) {
    // The track goes to the live executor, or comes back from there, with the end of the pass still
    // to play. So do its notes and controllers, and its audio with what plays through effects of
    // its own.
    const auto check = [](const model::Session& song, const std::filesystem::path& folder,
                          Id track) {
        model::EditTxn keyed(song, song.version + 1);
        model::Route keys;
        keys.from.midiDevice = "key";
        keys.to.track = track;
        keys.midi = model::MidiRouting{1, 0};
        const Id input = keyed.create(keys);
        keyed.modify<model::Track>(track, [&](model::Track& x) {
            x.record.input = input;
            x.record.monitor = model::Monitor::On;
        });
        const auto free = requireValue(keyed.commit());
        model::EditTxn t(free, free.version + 1);
        t.modify<model::Track>(track, [](model::Track& x) { x.record.armed = true; });
        const auto armed = requireValue(t.commit());
        constexpr std::int64_t kFrames = 52000;
        auto pool = makePool();
        OfflineSettings settings{.startSeconds = 1.0, .endSeconds = 2.25};
        settings.loop = {1.0, 2.0};
        settings.projectDir = folder;
        const auto want = requireValue(renderOffline(free, pool, settings));
        CHECK(peakOf(want.audio.channels[1], 47000, 48000) > 0);
        for (const bool back : {false, true}) {
            CAPTURE(back);
            const model::Session& was = back ? armed : free;
            model::Session is = back ? free : armed;
            is.version = was.version + 1;
            // Loads the new plan `at` frames into the song; the frame that the track moves at.
            const auto turned = [&](Playing& live, std::int64_t at) {
                REQUIRE(live.engine.load(was, folder));
                REQUIRE(live.engine.awaitPlan());
                live.engine.setLoop(1.0, 2.0, true);
                live.engine.seek(1.0);
                live.engine.play();
                return live.loadAfter(at, is, folder);
            };
            const EngineOptions options{.renderBlock = 64, .workers = 0};
            const auto nothing = model::Session::create(model::Project::linear());
            Playing trial(nothing, options, 64, 0);
            const std::int64_t ahead = turned(trial, 24000) - 24000;
            for (std::int64_t moves = 48000 - 64; moves <= 48000 + 256; moves += 64) {
                CAPTURE(moves);
                Playing live(nothing, options, 64, kFrames + 4000);
                CHECK(turned(live, moves - ahead) == moves);
                live.run(kFrames + 2000 - (moves - ahead));
                live.engine.service();
                live.heard(live.began(), want, kFrames);
            }
        }
    };
    for (const Where where : {Where::Track, Where::LateTake, Where::Sent}) {
        CAPTURE(int(where));
        const auto song = songSession(loopedSong(where));
        const Id track = (*song.items.begin()).value->track;
        model::EditTxn t(song, song.version + 1);
        const Id other = engine_fixture::addChannel(t);
        for (int i = 0; i < 4; ++i)
            engine_fixture::addFx(t, other,
                                  engine_fixture::fxOf("com.suppleaudio.test.gain", true));
        check(requireValue(t.commit()), {}, track);
    }
    for (const Content& content : kContents) {
        if (content.name != "an item with its own effect" &&
            content.name != "envelopes of an effect and a send")
            continue;
        CAPTURE(content.name);
        Project p;
        content.build(p);
        wait(p, 4);
        check(p.app->head(), p.app->projectDir(), id("tr_1"));
    }
}
