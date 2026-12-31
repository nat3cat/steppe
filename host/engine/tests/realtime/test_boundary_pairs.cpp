// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Two boundaries at one frame or a few frames apart: every ordered pair of an edit elsewhere, an
// edit of what sounds, a seek, a stop, a start, a track armed and one disarmed. What is checked is
// what a listener hears and what the plug-ins are asked to do (docs/specs/realtime.md, engine.md).
#include <doctest/doctest.h>
#include <supple/audio/audio_file.h>
#include <supple/engine/offline.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

#include "realtime/boundary_rig.h"

namespace {

using namespace boundary_rig;

constexpr std::int64_t kTo[2] = {2 * kRate, 5 * kRate / 4};  // where the seeks go
constexpr std::int64_t kFade = 144;                          // 3 ms
constexpr std::int64_t kSame = 32;  // frames alike before a sound is taken for the render's
constexpr std::int64_t kAhead = 1024 + 2 * kLongest;  // at most that the renderer had done before
// A click is a step half as large again as the largest in such a fade of the file's last level.
constexpr double kStep = 1.5 * 0.5 * 3.1416 / 2 / double(kFade);

// Where the second boundary comes, and what the renderer has done by then.
struct When {
    enum How : std::uint8_t {
        After,     // `frames` after the first: all it can
        Together,  // likewise: nothing since before the first
        Handed,    // `frames` from where the callback takes the first, an edit, over: all it can
        Meets,     // as it takes the first, an edit; it hands that over before it has placed a jump
    } how;
    std::int64_t frames;
    // Who comes first after that: the renderer, or the callback with a cycle. Within: the renderer
    // does all it can between where that takes its plans and where it plays.
    enum First : std::uint8_t { Renderer, Callback, Within } first = Callback;
};
std::string text(const When& when) {
    constexpr std::array hows = {"after the first", "found together", "from the handover", "met"};
    constexpr std::array firsts = {"", ", then the callback", ", then both at once"};
    return std::string(hows[when.how]) + " " + std::to_string(when.frames) + firsts[when.first];
}

struct Pair {
    Kind first, second;
    When when;
    bool ahead, late, armed, speaks;

    bool has(Kind kind) const { return first == kind || second == kind; }
    bool startsStopped() const {
        return first == Kind::Start || (second == Kind::Start && first != Kind::Stop);
    }
    std::string text() const {
        return std::string(boundary_rig::name(first)) + ", " + boundary_rig::name(second) + ": " +
               ::text(when) + (ahead ? ", rendered ahead" : ", in the callback") +
               (late ? ", late plug-ins" : "") + (armed ? ", armed" : "") +
               (speaks ? ", beside a voice" : "");
    }
};

// What the specs leave to be heard of a pair.
struct Rules {
    bool keyStays = false;  // the player's key and wheel sound all through it
    bool keyMay = false;    // and may still do so after it
    bool wheelMay = false;
    bool noteMay = false;      // the song's note may be missing until the song moves
    bool unheard = true;       // the song goes on as if nothing had been
    int changes = 0;           // how often the song's note may begin or end
    std::uint32_t resets = 0;  // of each plug-in

    explicit Rules(const Pair& p) {
        const bool disarmed = p.armed && p.has(Kind::Disarm);
        // A stop while the song stands ends whatever still sounds.
        const bool silenced = p.first == Kind::Stop && p.second == Kind::Stop;
        keyStays = p.armed && !disarmed && !silenced;
        // Disarmed and armed again before the callback has seen it, it was never let go of.
        keyMay = p.armed && !silenced && (!disarmed || p.second == Kind::Arm);
        // Of a device that a track no longer hears only the notes end.
        wheelMay = p.armed && !silenced;
        // An edit strikes no notes.
        noteMay = p.second == Kind::Cut || (p.first == Kind::Cut && !moves(p.second));
        for (const Kind kind : {p.first, p.second}) {
            const bool arms = kind == Kind::Arm || kind == Kind::Disarm;
            if (kind != Kind::Elsewhere && !arms) {
                unheard = false;
                changes += 2;
            }
            // (In a song that plays on, a track that is armed or disarmed keeps what it holds.)
            if (moves(kind) || (arms && (moves(p.first) || moves(p.second)))) ++resets;
        }
    }
};

// What the engine is known to get wrong in a pair. Each has a test of its own at the end, as the
// smallest case of it; here all else is checked.
struct Known {
    bool clicks = false, resets = false;

    explicit Known(const Pair& p) {
        const bool atOnce = p.ahead ? p.when.how == When::Together : p.when.frames == 0;
        clicks = (p.late && p.first == Kind::Effect && p.second == Kind::Effect && atOnce) ||
                 (p.late && p.armed && p.speaks && p.first == Kind::Disarm &&
                  p.second == Kind::Start && p.when.first == When::Within) ||
                 (p.ahead && p.armed && p.first == Kind::Cut && moves(p.second) &&
                  p.when.how == When::Handed && p.when.frames > 0);
        resets = p.ahead && p.has(Kind::Arm) && (p.startsStopped() || p.first == Kind::Stop);
    }
};

struct Matrix {
    engine_fixture::ProcessTempDir dir{"supple-pairs-", true};
    MediaCache media;
    std::filesystem::path file = dir.path / "rises.wav";
    // What a render gives from kFrom on: the first channel of Tape's outputs, and both of Keys'.
    struct Render {
        std::vector<float> tape, notes, controls;
    };
    std::map<std::tuple<bool, int, bool>, Render> renders;
    std::map<std::tuple<bool, bool, bool, int, int>, std::optional<Song>> songs;

    Matrix() {
        audio::AudioData data;
        data.sampleRate = kRate;
        data.channels.assign(2, std::vector<float>(std::size_t(kFile)));
        for (auto& channel : data.channels)
            for (std::int64_t i = 0; i < kFile; ++i) channel[std::size_t(i)] = float(levelAt(i));
        REQUIRE(audio::writeWav(file, data));
    }
    // The song after those of the first `boundaries` that edit it. None: one of them can't.
    const std::optional<Song>& song(const Pair& p, int boundaries) {
        const auto edit = [&](Kind kind, int at) {
            return at <= boundaries && !moves(kind) ? int(kind) : -1;
        };
        const int first = edit(p.first, 1), second = edit(p.second, 2);
        const auto key = std::tuple(p.late, p.armed, p.speaks, first, second);
        if (const auto it = songs.find(key); it != songs.end()) return it->second;
        std::optional<Song> made = makeSong(file, p.late, p.armed, p.speaks);
        for (const int kind : {first, second})
            if (kind >= 0 && made) made = edited(*made, Kind(kind));
        return songs.emplace(key, std::move(made)).first->second;
    }
    const Render& render(const Song& song) {
        const auto key = std::tuple(song.late, song.effects, song.cut);
        if (const auto it = renders.find(key); it != renders.end()) return it->second;
        const auto of = [&](Id master) {
            auto pool = engine_fixture::makePool();
            return requireValue(renderOffline(song.session, pool,
                                              {.master = master,
                                               .startSeconds = double(kFrom) / double(kRate),
                                               .endSeconds = double(kTo[0]) / double(kRate) + .2,
                                               .media = &media,
                                               .threads = 1}))
                .audio.channels;
        };
        const auto tape = of(kMaster), keys = of(song.session.project->masters.back());
        return renders.emplace(key, Render{tape[0], keys[0], keys[1]}).first->second;
    }
    void play(Rig& rig, const Pair& p);
    void check(const Pair& p);
};

// The song plays, or stands, as somebody holds a key and a wheel.
void begin(Rig& rig, bool playing) {
    rig.device.keys = {{40, {0x90, 67, 80}}, {40, {0xb0, 1, 32}}};
    rig.engine.seek(double(kFrom) / double(kRate));
    rig.render();
    rig.run(kLongest, kLongest);
    rig.engine.play();
    rig.render();
    rig.run(1024, kLongest);
    if (playing) return;
    rig.engine.pause();
    rig.render();
    rig.run(768, kLongest);
}

// Both boundaries, and nothing after the second.
void Matrix::play(Rig& rig, const Pair& p) {
    int done = 0, seeks = 0;
    const auto boundary = [&] {
        const Kind kind = ++done == 1 ? p.first : p.second;
        if (kind == Kind::Seek)
            rig.engine.seek(double(kTo[seeks++]) / double(kRate));
        else if (kind == Kind::Stop)
            rig.engine.pause();
        else if (kind == Kind::Start)
            rig.engine.play();
        else
            REQUIRE(rig.engine.load(song(p, done)->session));
    };
    switch (p.when.how) {
        case When::After:
            boundary();
            rig.render();
            rig.run(p.when.frames);
            boundary();
            break;
        case When::Together:
            boundary();
            if (p.when.frames > 0) rig.cycle(p.when.frames);
            boundary();
            break;
        case When::Handed: {
            boundary();
            rig.render();
            const auto to = Access::latestHandAt(rig.engine) + p.when.frames;
            const auto played = Access::playedStream(rig.engine);
            REQUIRE(to > played);
            rig.run(to - played);
            boundary();
            break;
        }
        case When::Meets:
            boundary();
            rig.renderTo(Rig::Step::Picked);
            boundary();
            rig.cycle();
            rig.renderTo(Rig::Step::Placing);
            break;
    }
}

// The first frame of [from, to) of which `is` is true, else -1.
template <class Is>
std::int64_t firstOf(std::int64_t from, std::int64_t to, Is&& is) {
    for (std::int64_t i = from; i < to; ++i)
        if (is(std::size_t(i))) return i;
    return -1;
}
// The first step in `x` from frame `from` on that is heard as a click.
std::int64_t clickIn(const std::vector<float>& x, std::int64_t from) {
    return firstOf(from, std::int64_t(x.size()), [&](std::size_t i) {
        return std::fabs(double(x[i]) - double(x[i - 1])) > kStep;
    });
}

void Matrix::check(const Pair& p) {
    const Rules rules(p);
    const Known known(p);
    Rig rig(p.ahead, media, *song(p, 0));
    Engine& engine = rig.engine;
    const auto &tape = rig.device.out[0], &right = rig.device.out[1], &notes = rig.device.out[2],
               &controls = rig.device.out[3];
    begin(rig, !p.startsStopped());
    const std::int64_t mark = rig.at();
    std::string faults;
    const auto fault = [&](const char* what, std::int64_t at) {
        if (at >= 0) faults += std::string("\n  ") + what + " at " + std::to_string(at - mark);
    };
    std::map<const host::Instance*, std::uint32_t> resets;
    for (const host::Instance* in : rig.pool.instances()) resets[in] = in->resets();

    play(rig, p);
    const std::int64_t second = rig.at();
    if (p.when.first == When::Callback) rig.cycle();
    rig.within = p.when.first == When::Within;
    for (int i = 0; rig.within && i < 4; ++i) rig.cycle();
    rig.within = false;
    rig.render();
    rig.run(4 * kCycle);
    rig.run(p.ahead ? 7 * kLongest : 3 * kLongest, kLongest);
    const std::int64_t end = rig.at();
    const Song& now = *song(p, 2);

    // Each plug-in is run by one executor, and has begun again no more than it had to.
    for (const host::Instance* in : rig.pool.instances()) {
        if (!in->owner() || !in->processing()) faults += "\n  a plug-in that nobody runs";
        if (const auto n = in->resets() - resets[in]; n > rules.resets && !known.resets)
            faults += "\n  a plug-in reset " + std::to_string(n) + " times";
    }

    // As a render from where the song is: from where that is first heard, at the latest once all
    // that both boundaries set going is over, and for good. (What input was heard waits for the
    // fade before it goes, and what comes then fades in.)
    const bool playing = engine.transport().playing;
    const std::int64_t latency = p.late ? kLate + now.effects * kLater : 0;
    const std::int64_t over = second + 2 * kFade + latency + (p.ahead ? kAhead : 0);
    const std::int64_t position = engine.transport().sample - engine.outputLatency();
    const Render& render = this->render(now);
    const auto rendered = [&](const std::vector<float>& of, std::size_t i) {
        const std::int64_t at = position - (end - std::int64_t(i)) - kFrom;
        return playing && at >= 0 ? of[std::size_t(at)] : 0.f;
    };
    const auto isTape = [&](std::size_t i) {
        const float song = rendered(render.tape, i);
        const auto with = [&](bool speaks) { return tape[i] == song + (speaks ? kVoice : 0.f); };
        return right[i] == tape[i] &&
               (with(now.speaks) || (std::int64_t(i) < over && with(p.speaks)));
    };
    const auto isNotes = [&](std::size_t i) {
        const float song = rendered(render.notes, i);
        const bool key = rules.keyMay || (p.armed && std::int64_t(i) < over);
        const auto with = [&](float played) {
            return notes[i] == song + played || (rules.noteMay && notes[i] == played);
        };
        return (key && with(kPlayed)) || (!rules.keyStays && with(0));
    };
    const auto isControls = [&](std::size_t i) {
        const float song = rendered(render.controls, i);
        return (rules.wheelMay && controls[i] == song + kWheel) ||
               (!rules.keyStays && controls[i] == song);
    };
    std::int64_t from = rules.unheard ? mark : over;
    // (Tape tells where the song is, but not in a hole, nor when it stands.)
    if (!rules.unheard && playing && !p.has(Kind::Cut) && !known.clicks) {
        from = second + latency;
        for (std::int64_t same = 0; from < over && same < kSame; ++from)
            same = isTape(std::size_t(from)) ? same + 1 : 0;
    }
    const auto unlike = [&](const auto& is) {
        return firstOf(from, end, [&](std::size_t i) { return !is(i); });
    };
    fault("not as the render", unlike(isTape));
    fault("notes not as the render", unlike(isNotes));
    fault("controllers not as the render", unlike(isControls));

    // The song's note is there, or not, all along. (Where the player's ends too, that isn't told.)
    int changes = 0;
    const auto sings = [&](std::int64_t i) {
        return notes[std::size_t(i)] - (rules.keyStays ? kPlayed : 0) > kSung / 2;
    };
    for (std::int64_t i = mark; i < end; ++i) changes += sings(i) != sings(i - 1);
    if (rules.keyStays == p.armed && changes > rules.changes)
        faults += "\n  the song's note changes " + std::to_string(changes) + " times";
    // (A new effect that is late is silent until it has filled.)
    if (rules.keyStays && !(p.late && p.has(Kind::Effect)))
        fault("the player is interrupted", firstOf(mark, end, [&](std::size_t i) {
                  return (notes[i] != kPlayed && notes[i] != kPlayed + kSung) ||
                         controls[i] < kWheel;
              }));

    // After the last stop nothing sounds but the player, and nothing once they let go. (Where it
    // stood already, that ends the player's too.)
    engine.pause();
    rig.render();
    rig.run(3 * kLongest, kLongest);
    const float voice = now.speaks ? kVoice : 0;
    fault("hangs after the stop", firstOf(rig.at() - kSame, rig.at(), [&](std::size_t i) {
              const bool key = playing && rules.keyMay && notes[i] != 0;
              const bool wheel = playing && rules.wheelMay && now.armed && controls[i] != 0;
              return tape[i] != voice || notes[i] != (key ? kPlayed : 0) ||
                     controls[i] != (wheel ? kWheel : 0);
          }));
    rig.device.keys.push_back({rig.at(), {0x80, 67, 0}});
    rig.device.keys.push_back({rig.at(), {0xb0, 1, 0}});
    rig.run(2 * kLongest, kLongest);
    fault("hangs at the end", firstOf(rig.at() - kSame, rig.at(), [&](std::size_t i) {
              return tape[i] != voice || notes[i] != 0 || controls[i] != 0;
          }));

    // From the first boundary to the end: no click, and nothing louder than the song.
    const double loudest =
        levelAt((p.has(Kind::Seek) ? kTo[0] : kFrom) + rig.at()) + double(kVoice);
    if (!known.clicks) {
        fault("a click", clickIn(tape, mark));
        fault("too loud", firstOf(mark, rig.at(), [&](std::size_t i) {
                  return std::fabs(double(tape[i])) > loudest;
              }));
    }
    // (What ends at the device in 3 ms does so beside the attack of what begins.)
    std::int64_t louder = 0;
    fault("Keys too loud", firstOf(mark, rig.at(), [&](std::size_t i) {
              const bool more = std::fabs(notes[i]) > kSung + kPlayed + kUnit ||
                                std::fabs(controls[i]) > kMoved + kWheel + kUnit;
              louder = more ? louder + 1 : 0;
              return louder > kFade;
          }));
    if (engine.processErrors() != 0) faults += "\n  process errors";
    if (engine.anticipationMisses() != 0) faults += "\n  anticipation misses";
    const std::string text = p.text();
    CHECK_MESSAGE(faults.empty(), text, faults);
}

void checkPairs(bool ahead) {
    Matrix matrix;
    for (const bool late : {false, true})  // (and then beside a voice)
        for (const Kind first : kKinds)
            for (const Kind second : kKinds)
                for (const bool armed : {false, true}) {
                    // (The first that arms finds Tape and Keys disarmed, and the other way round.)
                    const Kind arms = first == Kind::Arm || first == Kind::Disarm ? first : second;
                    if ((arms == Kind::Arm && armed) || (arms == Kind::Disarm && !armed)) continue;
                    Pair p{first, second, {}, ahead, late, armed, late};
                    if (!matrix.song(p, 2)) continue;
                    std::vector<When> whens{
                        {When::After, 0, When::Renderer}, {When::After, 1}, {When::After, 64}};
                    if (ahead) {
                        whens.insert(whens.end(), {{When::Together, 0, When::Renderer},
                                                   {When::Together, 0},
                                                   {When::Together, 64},
                                                   {When::Together, 0, When::Within}});
                        if (!moves(first) && !p.startsStopped()) {
                            for (const int frames : {-1, 0, 1})
                                whens.push_back({When::Handed, frames});
                            if (moves(second)) whens.push_back({When::Meets, 0});
                        }
                    }
                    for (const When when : whens) {
                        p.when = when;
                        matrix.check(p);
                    }
                }
}

}  // namespace

TEST_CASE("pairs of boundaries: in the callback" * doctest::description("rt")) {
    checkPairs(false);
}

TEST_CASE("pairs of boundaries: rendered ahead" * doctest::description("rt")) { checkPairs(true); }

// The fade in front of the second effect comes out of it after its own latency as a step, and what
// smooths behind it knows only of the latency of both (carryChain).
TEST_CASE("two effects with latency that come at once make no click" * doctest::description("rt") *
          doctest::should_fail()) {
    Matrix matrix;
    const Song song = makeSong(matrix.file, true, false, false);
    Rig rig(false, matrix.media, song);
    begin(rig, true);
    const std::int64_t mark = rig.at();
    REQUIRE(rig.engine.load(edited(*edited(song, Kind::Effect), Kind::Effect)->session));
    rig.run(4 * kLongest);
    CHECK(clickIn(rig.device.out[0], mark) == -1);
}

// The live region is still where it was until the renderer has placed the stop. It goes on taking
// the edit's step off meanwhile, beside the same sound that ends at the device.
TEST_CASE("a stop while what an edit took away still fades ends it once" *
          doctest::description("rt") * doctest::should_fail()) {
    Matrix matrix;
    const Song song = makeSong(matrix.file, false, true, false);
    Rig rig(true, matrix.media, song);
    begin(rig, true);
    REQUIRE(rig.engine.load(edited(song, Kind::Cut)->session));
    rig.render();
    rig.run(Access::latestHandAt(rig.engine) + 1 - Access::playedStream(rig.engine));
    const std::int64_t mark = rig.at();
    rig.engine.pause();
    rig.cycle();
    CHECK(clickIn(rig.device.out[0], mark) == -1);
}

// The live region has begun the start's rise in the strip itself as it lets go of it. The next plan
// has that go on there (CutTail::move), but the renderer has played the strip from the start,
// without one: it comes in at its full level.
TEST_CASE("a track that goes to the renderer in a start's first frames still fades in" *
          doctest::description("rt") * doctest::should_fail()) {
    Matrix matrix;
    const Song song = makeSong(matrix.file, true, true, true);
    Rig rig(true, matrix.media, song);
    begin(rig, false);
    const std::int64_t mark = rig.at();
    REQUIRE(rig.engine.load(edited(song, Kind::Disarm)->session));
    rig.engine.play();
    rig.within = true;
    for (int i = 0; i < 4; ++i) rig.cycle();
    CHECK(clickIn(rig.device.out[0], mark) == -1);
}

// The renderer looks for free plug-ins as its pass begins, and whether the live region still has
// one as it ends (heldByLive). One let go of in between is left out of its first block, and starts
// empty with the second.
TEST_CASE("a plug-in that the live region lets go of at a start plays from the first block on" *
          doctest::description("rt") * doctest::should_fail()) {
    Matrix matrix;
    const Song song = makeSong(matrix.file, true, true, false);
    Rig rig(true, matrix.media, song);
    begin(rig, false);
    rig.engine.seek(double(kTo[1]) / double(kRate));  // (which holds the pass where it matters)
    REQUIRE(rig.engine.load(edited(song, Kind::Disarm)->session));
    rig.engine.play();
    rig.renderTo(Rig::Step::Placed);
    const std::int64_t mark = rig.at();
    rig.cycle();
    rig.render();
    rig.run(4 * kLongest);
    const auto& tape = rig.device.out[0];
    const auto sounds = firstOf(mark, rig.at(), [&](std::size_t i) { return tape[i] > 0; });
    REQUIRE(sounds >= 0);
    CHECK(firstOf(sounds, rig.at(), [&](std::size_t i) { return tape[i] == 0; }) == -1);
}

// Once as the renderer lets go of it, once as the live region takes it, and once more as that finds
// its place.
TEST_CASE("arming a track while the song stands resets its plug-ins once" *
          doctest::description("rt") * doctest::should_fail()) {
    Matrix matrix;
    const Song song = makeSong(matrix.file, false, false, false);
    Rig rig(true, matrix.media, song);
    begin(rig, false);
    std::map<const host::Instance*, std::uint32_t> resets;
    for (const host::Instance* in : rig.pool.instances()) resets[in] = in->resets();
    REQUIRE(rig.engine.load(edited(song, Kind::Arm)->session));
    rig.render();
    rig.run(4 * kLongest);
    for (const host::Instance* in : rig.pool.instances()) CHECK(in->resets() - resets[in] <= 1);
}
