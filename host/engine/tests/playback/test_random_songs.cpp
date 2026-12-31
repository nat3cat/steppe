// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// Random songs, edited while they play (tests/fuzz/README.md).
#include <doctest/doctest.h>
#include <supple/base/files.h>

#include <array>
#include <atomic>
#include <bit>
#include <charconv>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <set>
#include <sstream>
#include <thread>

#include "engine_test_access.h"
#include "playback/playback_fixture.h"
#include "playback/random_song.h"
#include "supple/engine/offline.h"
#include "supple/model/freeze.h"

namespace {

using namespace random_song;

// Everything a test hears of a song once.
struct How {
    const char* name;
    bool ahead = false;
    int workers = 0;
    bool reloaded = false;  // with plans that change nothing between the edits
    bool smooth = false;    // a start, a jump and a stop are faded
};
// What the engine plays between two actions, from `from` on: the song at `song`, or a render from
// where the epoch began, if nothing was edited since.
struct Stretch {
    std::int64_t from = 0, to = 0;  // device frames
    std::int64_t late = 0;          // the latency, which `from` has in it
    std::size_t head = 0;
    double song = 0;  // seconds
    LoopRange loop;
    std::vector<LaunchLogEntry> launches;  // from its start, or as they stand
    std::vector<LaunchLogEntry> later;     // as they stand when the next action comes
    std::size_t action = 0;                // what came before it
    bool silent = false;                   // stopped
    // What an effect that rings still knows of before, a render from there doesn't.
    std::int64_t warm = 0;
    std::uint64_t epoch = 0;  // the one that began there; 0 where none did
};
struct Heard {
    std::vector<std::vector<float>> out;
    std::vector<Stretch> stretches;
    std::vector<Stretch> songs;  // what each action made of the song, from where it was done
    std::string error;
};
struct Failure {
    std::string check, what;
    explicit operator bool() const { return !check.empty(); }
};

// The longest an executor renders ahead, and the longest note, fade and delay after it.
constexpr std::int64_t kAhead = 9600, kSettles = 22000, kLatency = 6000, kWarm = 3000;

struct Player {
    const Song& song;
    std::uint32_t block, renderBlock;

    Heard play(const How& how) const;
    Result<OfflineResult> render(const model::Session& session, const Stretch& played,
                                 std::int64_t frames, std::uint32_t blockSize,
                                 unsigned threads = 1) const;
    bool startsAlike(const Stretch& played) const;
    double rounding(const model::Session& session,
                    const std::vector<std::vector<float>>& audio) const;
    bool played(std::int64_t from, std::int64_t to) const;  // a key is held between them
    bool goesBack() const;
    bool hurries() const;
    Failure check() const;
    Failure loops() const;
    Failure steps(const How& how, const Heard& heard) const;
};

// Whether a fresh start with what is launched in `played` sounds as what was heard since then. A
// clip that plays once is over when the loop turns, and stays so when it is made to repeat, and a
// start doesn't know that it did. And a clip that is launched while the song plays leaves the
// controllers as the arrangement had them, where a start in the middle of it has only its own
// (midi.md). One that plays on over a stop goes by its phase (launcher.md): it has those of the
// pass before, and one that is launched there has none.
bool Player::startsAlike(const Stretch& played) const {
    const auto& session = song.heads[played.head];
    const bool looped = std::ranges::any_of(
        song.actions, [&](const Action& a) { return a.what == Action::Do::Loop && a.on; });
    const bool controls = std::ranges::any_of(
        session.midi, [](const auto& m) { return !m.value->sequence.controls.empty(); });
    return std::ranges::none_of(played.launches, [&](const LaunchLogEntry& entry) {
        if (entry.action == LaunchLogEntry::Action::Arrangement) return false;
        if (controls && (played.warm || (played.epoch && entry.epoch != played.epoch))) return true;
        const auto once = [&](const model::Session& s) {
            const auto* mine = s.clips.find(entry.clip);
            return mine && mine->mode == model::ClipMode::Once;
        };
        return (looped || !once(session)) && std::ranges::any_of(song.heads, once);
    });
}

bool runsFaster(const model::Session& session) {
    return std::ranges::any_of(session.fx,
                               [](const auto& fx) { return fx.value->oversampling > 1; });
}

// What share of what a rack's plug-in plays a cable takes back into the same channel of it: 0 where
// none does. (The gain is the only one the songs do this with.)
double fedBack(const model::Session& session) {
    double share = 0;
    for (const auto& c : session.cables) {
        const auto &from = c.value->from, &to = c.value->to;
        if (from.object != to.object || !from.key.ends_with("_l") || !to.key.ends_with("_l"))
            continue;
        const auto* module = session.modules.find(from.object);
        const auto* fx = module && module->fx ? session.fx.find(*module->fx) : nullptr;
        const auto* params = fx && fx->patch ? std::as_const(*fx->patch).find("params") : nullptr;
        const auto* gain = params ? params->find("gain") : nullptr;
        share = std::max(share, std::pow(10, (gain ? gain->asDouble() : 0) / 20));
    }
    return share;
}

// By how much the last bits of `audio`, which `session` plays, differ where an effect rings with
// all that it has heard, or the filters of one that runs faster do. What goes round a rack's cable
// back dies away, but a sum is rounded to where it is already: a step or two of a float beside
// where it would be from silence.
double Player::rounding(const model::Session& session,
                        const std::vector<std::vector<float>>& audio) const {
    double peak = 1;
    for (const auto& c : audio) peak = std::max(peak, engine_fixture::peakOf(c, 0, c.size()));
    if (song.rings) return 1e-5 * peak;
    double allowed = std::ranges::any_of(song.heads, runsFaster) ? 1e-7 * peak : 1e-18;
    if (fedBack(session) > 0) {
        double loudest = 0;
        for (const auto& c : audio)
            loudest = std::max(loudest, engine_fixture::peakOf(c, 0, c.size()));
        allowed = std::max(allowed, 1e-6 * loudest);
    }
    return allowed;
}

bool Player::played(std::int64_t from, std::int64_t to) const {
    for (std::size_t i = 0; i < song.actions.size(); ++i) {
        const auto& down = song.actions[i];
        if (down.what != Action::Do::Key || down.key[0] != 0x90 || down.at >= to) continue;
        const auto up = std::find_if(
            song.actions.begin() + std::ptrdiff_t(i), song.actions.end(), [&](const Action& a) {
                return a.what == Action::Do::Key && a.key[0] == 0x80 && a.key[1] == down.key[1];
            });
        if (up == song.actions.end() || up->at + kLatency > from) return true;
    }
    return false;
}

bool live(const model::Session& session) {
    return std::ranges::any_of(session.tracks, [](const auto& t) { return t.value->record.armed; });
}

// The frames behind a start in which a strip that someone is heard through may still glide: what
// moves it can know whether the song plays, and the strip plays on through a stop, so that it goes
// there from one step of the modulation to the next, of 32 frames each. The first lies up to one
// behind the start.
std::int64_t glides(const model::Session& session) {
    const bool moved =
        std::ranges::any_of(session.modulations, [](const auto& m) { return m.value->enabled; });
    return live(session) && moved ? 64 : 0;
}

// The frames behind a start in which effects of takes may still fade in: the device's callback
// plays only so many ahead of all of them together.
std::int64_t fadesIn(const model::Session& session) {
    std::int64_t all = 0, longest = 0;
    for (const auto& take : session.takes) {
        std::int64_t late = 0;
        for (const Id& id : take.value->chain) {
            const auto* fx = session.fx.find(id);
            if (!fx) continue;
            if (fx->patch) late += 64;
            const auto blob = fx->state ? session.blobs.find(*fx->state) : session.blobs.end();
            if (blob == session.blobs.end() || blob->second->data.size() < 3) continue;
            const auto& state = blob->second->data;
            if (state[0] == 49) late += state[1] + 256 * std::int64_t(state[2]);
        }
        all += late;
        longest = std::max(longest, late);
    }
    return all > engine::detail::Plan::kCallbackCatchesUp ? longest + 240 : 0;
}

// The song's own clock runs beside the device's.
bool rated(const model::Session& session) {
    return session.project->playrate.rate != 1 ||
           std::ranges::any_of(session.envelopes,
                               [](const auto& e) { return e.value->target.param == "playrate"; });
}

// For a look at a failure: every so many frames of a run.
void print(const char* name, const std::vector<std::vector<float>>& audio) {
    const char* range = std::getenv("SUPPLE_SONGS_HEAR");
    std::int64_t from = 0, to = 0, step = 1;
    if (!range || std::sscanf(range, "%" SCNd64 "-%" SCNd64 "/%" SCNd64, &from, &to, &step) != 3)
        return;
    for (; from <= to; from += std::max<std::int64_t>(1, step)) {
        std::cout << name << " " << from << ":";
        for (const auto& c : audio)
            if (std::size_t(from) < c.size()) std::cout << " " << c[std::size_t(from)];
        std::cout << "\n";
    }
}

// What a run sounded like, to the bit, in one number: two builds that print the same sums play the
// same songs.
void printSum(const char* name, const std::vector<std::vector<float>>& audio) {
    if (!std::getenv("SUPPLE_SONGS_SUMS")) return;
    std::uint64_t sum = 0xcbf29ce484222325u;
    for (const auto& c : audio)
        for (const float x : c) sum = (sum ^ std::bit_cast<std::uint32_t>(x)) * 0x100000001b3u;
    std::cout << "sum " << name << " " << std::hex << sum << std::dec << "\n";
}

Heard Player::play(const How& how) const {
    Heard heard;
    auto pool = engine_fixture::makePool();
    MediaCache media;
    const std::int64_t total = song.actions.empty() ? 0 : song.actions.back().at + 24000;
    std::vector<Action> keys;
    for (const auto& action : song.actions)
        if (action.what == Action::Do::Key) keys.push_back(action);
    DummyBackend backend(
        {.mode = DummyBackend::Mode::Manual,
         .captureFrames = total + 2 * block,
         .midiPorts = {"Keyboard"},
         .midi = [&keys](std::vector<MidiInputEvent>& out, std::uint32_t n, std::int64_t frame) {
             for (const auto& key : keys)
                 if (key.at >= frame && key.at < frame + n) {
                     MidiInputEvent event;
                     event.frame = std::uint32_t(key.at - frame);
                     event.size = 3;
                     for (std::size_t i = 0; i < 3; ++i) event.bytes[i] = std::uint8_t(key.key[i]);
                     out.push_back(event);
                 }
         }});
    std::atomic<std::uint64_t> passes{0};  // that the renderer has begun
    Engine engine(pool, media,
                  {.anticipative = how.ahead,
                   .renderBlock = renderBlock,
                   .workers = how.workers,
                   .smoothTransport = how.smooth});
    EngineTestAccess::whileItMoves(
        engine,
        [](void* count, EngineTestAccess::PassStep at) {
            if (at == EngineTestAccess::PassStep::Begins)
                static_cast<std::atomic<std::uint64_t>*>(count)->fetch_add(1);
        },
        nullptr, &passes);
    const auto fail = [&](std::string why) {
        heard.error = std::move(why);
        engine.stop();
        return heard;
    };
    if (auto began = engine.start(
            backend, {.sampleRate = kRate, .blockSize = block, .midiInputs = !keys.empty()});
        !began)
        return fail("start: " + began.error().message);
    std::int64_t cycle = 0, edited = -1;  // the next, and that of the last edit
    const bool someoneLive = std::ranges::any_of(song.heads, live);
    // The renderer is as far ahead as it goes, so that every run takes a plan at the same frame of
    // both executors; and what the plug-ins ask for is done.
    bool clocked = rated(song.heads[0]);  // then a plan waits for its place in the song that plays
    bool playing = false;
    // The renderer takes a plan at the beginning of a pass, and has to have come to one where that
    // is just as far as it goes.
    const auto looked = [&] {
        engine_fixture::settle(engine);
        for (const auto from = passes.load(); passes.load() < from + 2; std::this_thread::yield())
            EngineTestAccess::wakeRenderer(engine);
    };
    const auto taken = [&] {
        if (clocked && playing) {
            if (how.ahead) looked();
            return true;
        }
        // (A plan that can't take over where the song stands asks the main thread to go there.)
        for (int wait = 0; wait < 600; ++wait, engine.service())
            if (engine.awaitPlan(0.1)) return true;
        return false;
    };
    const auto settle = [&]() -> bool {
        for (int pass = 0; pass < 12; ++pass) {
            if (!taken()) return false;
            engine_fixture::settle(engine);
            const auto generation = engine.planGeneration();
            const auto ahead = engine.renderedAhead();
            engine.service();
            // (It may have waited for a launch that a jump took back to be placed again, here.)
            engine_fixture::settle(engine);
            if (engine.planGeneration() == generation && engine.renderedAhead() == ahead)
                return true;
        }
        return true;
    };
    const auto runTo = [&](std::int64_t frame) {
        while (cycle * block < frame) {
            engine_fixture::settle(engine);
            const auto left = (frame + block - 1) / block - cycle;
            const auto ahead = engine.renderedAhead();
            std::int64_t n = 1;
            // A plug-in that an edit takes from a track that is live to one that isn't is the
            // renderer's as soon as the callback has let go of it, in the middle of a cycle.
            const bool passesOn =
                someoneLive && edited >= 0 && cycle * block < edited * block + kAhead + 2 * block;
            if (how.ahead && engine.transport().playing && (ahead == 0 || passesOn)) {
                // One cycle at a time, and the renderer stands still in it, or it is wherever that
                // is by then. (Without a pre-roll the callback waits for one, and the renderer for
                // the callback.)
                engine.holdRenderer(true);
                while (!engine.awaitRendererHeld()) {
                }
                backend.run(1);
                engine.holdRenderer(false);
            } else {
                n = passesOn ? 1 : std::min(left, std::max<std::int64_t>(1, ahead / block));
                backend.run(n);
            }
            cycle += n;
        }
    };
    // What each track was told in this epoch, and before it what it was told last, from where it
    // was told it. Without the epoch's `course`, as all of it stands. (One that nobody sent back to
    // the arrangement and that is there from the epoch's first frame, or before it as the track is
    // late, as one that is disarmed in a stop is, has nothing to fade from.)
    std::size_t given = 0;  // the actions so far
    const auto sentBack = [&](Id track) {
        for (std::size_t i = given; i-- > 0;)
            if (const Action& a = song.actions[i];
                a.what == Action::Do::Launch && a.launch.track == track)
                return a.launch.action == LaunchLogEntry::Action::Arrangement;
        return false;
    };
    // One that an executor had made ahead of what was `left` with a jump is placed again: nobody
    // heard it.
    std::pair<std::uint64_t, std::int64_t> left{UINT64_MAX, 0};  // an epoch, and how far it came
    const auto launches = [&](bool course) {
        engine.service();
        std::vector<LaunchLogEntry> out;
        for (const auto& logged : engine.launchLog()) {
            auto entry = logged;
            if (entry.epoch != engine.meterClock().epoch)
                entry = EngineTestAccess::playedNow(engine, logged);
            if (entry.epoch == left.first && entry.runningFrame >= left.second) continue;
            const bool starts = entry.action == LaunchLogEntry::Action::Arrangement &&
                                entry.runningFrame <= 0 && !sentBack(entry.track);
            if (!course || starts || entry.epoch != engine.meterClock().epoch) {
                std::erase_if(out, [&](const auto& e) { return e.track == entry.track; });
                entry.runningFrame = 0;
            }
            out.push_back(entry);
        }
        return out;
    };
    std::size_t head = 0;
    if (auto loaded = engine.load(song.heads[0], song.dir); !loaded)
        return fail("load: " + loaded.error().message);
    if (!settle()) return fail("the renderer took no plan");
    bool untouched = false;
    double began = 0;             // where the epoch did, in seconds
    std::uint64_t startedAs = 0;  // the plan it began with
    for (std::size_t i = 0; i <= song.actions.size(); ++i) {
        given = i;
        const bool over = i == song.actions.size();
        const std::int64_t until = over ? total : song.actions[i].at;
        // What comes before it, once the last action is over.
        const std::int64_t here = cycle * block;
        const bool fresh = untouched && playing;
        const std::int64_t settled =
            fresh ? here : here + (how.ahead ? kAhead : 0) + kSettles + kLatency;
        // What the plug-ins ask for is done now and then, in every run at the same frames, and in
        // one that is `reloaded` a plan that changes nothing is loaded there: in the middle of what
        // the action makes fade, and after it. With a playrate every plan is prepared for a place
        // further on, and the next edit waits until then.
        const std::int64_t mid = (until - here) / 2;
        // A loop that an executor refuses is taken once the engine has been told so, before the end
        // of the one that plays (realtime.md).
        const bool looped = i && song.actions[i - 1].what == Action::Do::Loop;
        const std::int64_t early = looped ? block : 2 * block;
        std::int64_t next = early;  // after `here`
        bool halfway = false;
        const auto playTo = [&](std::int64_t frame) -> Status {
            // (The main thread is there at once for a plug-in that starts again.)
            const auto after = [&](std::int64_t at) {
                if (!pool.restartingInstances().empty()) return at + block;
                return at < 480 ? 480 : at < 1200 ? 1200 : at + 2400;
            };
            for (; here + next < frame; next = after(next)) {
                runTo(here + next);
                if (!settle()) return Error("test", "the renderer took no plan");
                const bool half = next >= mid && !std::exchange(halfway, halfway || next >= mid);
                if (!how.reloaded || (next != early && !half)) continue;
                if (clocked &&
                    (next < kAhead + kSettles || until - here - next < kAhead + kSettles))
                    continue;
                // An edit of what is heard at once waits for the renderer to have taken this one.
                if (how.ahead && someoneLive && until - here - next < kAhead + 4 * block) continue;
                if (auto loaded = engine.load(song.heads[head], song.dir); !loaded)
                    return Error("test", "reload: " + loaded.error().message);
                if (!settle()) return Error("test", "the renderer took no plan");
            }
            runTo(frame);
            if (!settle()) return Error("test", "the renderer took no plan");
            return okStatus();
        };
        if (until - settled >= (fresh ? 0 : kWarm) + 3000 && settled >= cycle * block &&
            !how.reloaded) {
            Stretch stretch{.head = head, .action = i ? i - 1 : 0, .silent = !playing};
            if (auto ok = playTo(settled); !ok) return fail(ok.error().message);
            const auto now = engine.transport();
            stretch.song = now.seconds;
            stretch.loop = now.loop;
            stretch.from = cycle * block;
            if (!fresh) stretch.launches = launches(false);
            const auto epoch = engine.meterClock().epoch;
            const bool waits = std::ranges::any_of(engine.launchLog(), [&](const auto& entry) {
                return entry.epoch == epoch && entry.runningFrame > engine.playedStream(epoch);
            });
            if (auto ok = playTo(until); !ok) return fail(ok.error().message);
            stretch.to = cycle * block;
            if (fresh) {
                stretch.song = began;
                stretch.from = cycle * block - engine.playedStream(engine.meterClock().epoch);
                stretch.launches = launches(true);
                stretch.epoch = epoch;
            }
            stretch.from += engine.outputLatency();
            stretch.warm = fresh || !playing ? 0 : kWarm;
            // (One that is launched at a beat may begin only now, though the renderer had it
            // before. And what a plug-in says of its latency only once it has got an edit makes
            // another plan, which comes later.)
            if (fresh ? engine.planGeneration() == startedAs
                      : !waits && launches(false) == stretch.launches)
                heard.stretches.push_back(std::move(stretch));
        } else {
            if (auto ok = playTo(until); !ok) return fail(ok.error().message);
        }
        if (!heard.songs.empty()) heard.songs.back().later = launches(false);
        if (over) break;
        const Action& action = song.actions[i];
        if (playing && (action.what == Action::Do::Stop || action.what == Action::Do::Seek)) {
            const auto epoch = engine.meterClock().epoch;
            left = {epoch, engine.playedStream(epoch)};
        }
        switch (action.what) {
            case Action::Do::Load:
                head = action.head;
                clocked |= rated(song.heads[head]);
                if (auto loaded = engine.load(song.heads[head], song.dir); !loaded)
                    return fail("load " + std::to_string(head) + ": " + loaded.error().message);
                untouched = false;
                edited = cycle;
                break;
            case Action::Do::Play:
                if (playing) break;
                began = engine.transport().seconds;
                engine.play();
                playing = true;
                // What a plug-in has to be told by the main thread for an edit in the same moment
                // comes a little later.
                untouched = edited != cycle;
                break;
            case Action::Do::Stop:
                engine.pause();
                playing = untouched = false;
                break;
            case Action::Do::Seek:
                engine.seek(action.from);
                began = action.from;
                untouched = edited != cycle;
                break;
            case Action::Do::Loop:
                engine.setLoop(action.from, action.to, action.on);
                untouched = false;
                break;
            case Action::Do::Launch:
                // A track that has been frozen or a clip that is gone refuses it.
                (void)engine.launch(std::span(&action.launch, 1), action.quantize);
                break;
            case Action::Do::Key:
                break;
        }
        given = i + 1;
        if (!settle()) return fail("the renderer took no plan");
        startedAs = engine.planGeneration();
        if (how.smooth && action.what != Action::Do::Key) {
            const auto now = engine.transport();
            heard.songs.push_back({.from = cycle * block + engine.outputLatency(),
                                   .late = engine.outputLatency(),
                                   .head = head,
                                   .song = now.seconds,
                                   .loop = now.loop,
                                   .launches = launches(false),
                                   .action = i,
                                   .silent = !playing});
        }
    }
    if (engine.processErrors()) heard.error = "a process error";
    if (engine.anticipationMisses()) heard.error = "an anticipation miss";
    engine.stop();
    heard.out = backend.capture().channels;
    print(how.name, heard.out);
    return heard;
}

Result<OfflineResult> Player::render(const model::Session& session, const Stretch& played,
                                     std::int64_t frames, std::uint32_t blockSize,
                                     unsigned threads) const {
    auto pool = engine_fixture::makePool();
    // Under a playrate more of the song goes by.
    const double seconds = double(frames) / kRate * (rated(session) ? 2 : 1);
    OfflineSettings settings{.startSeconds = played.song,
                             .endSeconds = played.song + seconds,
                             .blockSize = blockSize,
                             .projectDir = song.dir,
                             .threads = threads};
    if (played.loop.active())
        settings.loop = {double(played.loop.start) / kRate, double(played.loop.end) / kRate};
    settings.launches = played.launches;
    return renderOffline(session, pool, settings);
}

// Where `a` from `at` and `b` first differ, and by how much at most.
std::string differs(const std::vector<std::vector<float>>& a, std::int64_t at,
                    const std::vector<std::vector<float>>& b, std::int64_t frames,
                    std::int64_t from = 0, double allowed = 0) {
    std::int64_t first = frames, last = 0, count = 0;
    double most = 0;
    float was = 0, is = 0;
    // A render's length is rounded.
    frames = std::min({frames, std::int64_t(b[0].size()), std::int64_t(a[0].size()) - at});
    for (std::size_t c = 0; c < std::min(a.size(), b.size()); ++c)
        for (std::int64_t i = from; i < frames; ++i) {
            const float x = a[c][std::size_t(at + i)], y = b[c][std::size_t(i)];
            if (std::fabs(double(x) - double(y)) <= allowed) continue;
            ++count;
            most = std::max(most, std::fabs(double(x) - double(y)));
            last = std::max(last, i);
            if (i < first) {
                first = i;
                was = x;
                is = y;
            }
        }
    if (!count) return {};
    std::ostringstream out;
    out << count << " of " << frames << " frames differ, from " << first << " to " << last
        << ", by up to " << most << "; there " << was << " for " << is;
    return out.str();
}

// The song with plug-ins that are as many and as loud, but not late.
model::Session punctual(const model::Session& session) {
    model::EditTxn edit(session, session.version + 1);
    const std::vector<std::uint8_t> state{49, 0, 0, 0};
    const auto hash = "sha256:" + sha256Hex(state);
    edit.putBlob(hash, std::make_shared<const model::Blob>(model::Blob{state}));
    const model::FrozenObjects frozen(session);
    for (const auto& entry : session.fx) {
        const auto& fx = *entry.value;
        if (frozen.owner(entry.id) || frozen.rackHome(entry.id)) continue;
        bool delay = false;
        if (fx.state)
            if (const auto blob = session.blobs.find(*fx.state); blob != session.blobs.end())
                delay = !blob->second->data.empty() && blob->second->data[0] == 49;
        if (!delay && !fx.patch) continue;
        edit.modify<model::FxInstance>(entry.id, [&](model::FxInstance& f) {
            if (delay) f.state = hash;
            if (f.patch) (*f.patch)["params"]["latency"] = "none";
        });
    }
    auto made = edit.commit();
    REQUIRE_MESSAGE(made, (made ? "" : made.error().toString()));
    return std::move(*made);
}

// `session` with the strips as `before` has them, from where an edit has them glide; null where
// they stay. (A send glides with its strip, and by itself as little as it is heard.)
std::optional<model::Session> mixedAs(const model::Session& session, const model::Session& before) {
    model::EditTxn edit(session, session.version + 1);
    bool moves = false;
    for (const auto& entry : session.tracks) {
        const model::Track& now = *entry.value;
        const model::Track* was = before.tracks.find(entry.id);
        if (!was || (was->volumeDb == now.volumeDb && was->pan == now.pan &&
                     was->width == now.width && was->mute == now.mute))
            continue;
        moves = true;
        edit.modify<model::Track>(entry.id, [&](model::Track& t) {
            t.volumeDb = was->volumeDb;
            t.pan = was->pan;
            t.width = was->width;
            t.mute = was->mute;
        });
    }
    if (!moves) return {};
    auto made = edit.commit();
    REQUIRE_MESSAGE(made, (made ? "" : made.error().toString()));
    return std::move(*made);
}

// Whether something of a late plug-in is early, or comes later than elsewhere: what it plays comes
// back to it only behind its latency, and the test's gain turns what it lets out, not what it
// takes in, so its curves come before the sound they are for, and notes don't wait for an effect
// that is ahead of their instrument.
bool otherwise(const model::Session& session) {
    const auto delays = [&](const Id& id) {
        const auto* fx = session.fx.find(id);
        if (!fx) return false;
        if (fx->patch) {
            const auto* params = std::as_const(*fx->patch).find("params");
            const auto* latency = params ? params->find("latency") : nullptr;
            return latency && latency->isString() && latency->asString() != "none";
        }
        const auto blob = fx->state ? session.blobs.find(*fx->state) : session.blobs.end();
        return blob != session.blobs.end() && !blob->second->data.empty() &&
               blob->second->data[0] == 49;
    };
    const auto behind = [&](const std::vector<Id>& chain) {
        bool late = false;
        for (const Id& id : chain) {
            const auto* fx = session.fx.find(id);
            if (late && fx && fx->plugin.id == "com.suppleaudio.test.midi-state") return true;
            late |= delays(id);
        }
        return false;
    };
    return std::ranges::any_of(session.cables,
                               [&](const auto& c) {
                                   const auto* module = session.modules.find(c.value->from.object);
                                   return module && module->fx && delays(*module->fx) &&
                                          c.value->from.object == c.value->to.object;
                               }) ||
           std::ranges::any_of(session.envelopes,
                               [&](const auto& e) { return delays(e.value->target.object); }) ||
           std::ranges::any_of(session.modulations,
                               [&](const auto& m) { return delays(m.value->target.object); }) ||
           std::ranges::any_of(session.tracks,
                               [&](const auto& t) { return behind(t.value->chain); }) ||
           std::ranges::any_of(session.takes,
                               [&](const auto& t) { return behind(t.value->chain); });
}

// In a loop, blocks of any size sound the same, and so do plug-ins that report what they delay
// and those that delay nothing.
Failure Player::loops() const {
    for (const Action& action : song.actions) {
        if (action.what != Action::Do::Loop || !action.on) continue;
        const model::Session& session = song.heads.back();
        if (rated(session)) return {};
        const auto sample = [](double seconds) {
            return std::int64_t(std::llround(seconds * kRate));
        };
        const Stretch in{.song = std::max(0., action.from - 0.2),
                         .loop = {sample(action.from), sample(action.to), true}};
        const auto one = render(session, in, 72000, 512);
        if (!one) return {"render", "in a loop: " + one.error().message};
        const auto other = render(session, in, 72000, 37);
        if (!other) return {"render", "in a loop: " + other.error().message};
        if (auto why = differs(other->audio.channels, 0, one->audio.channels, 72000); !why.empty())
            return {"loop-blocks", why};
        // Entered behind what it repeats.
        auto end = in;
        end.song = std::max(in.song, action.to - 0.02);
        const auto last = render(session, end, 72000, 512), again = render(session, end, 72000, 37);
        if (!last || !again) return {"render", "at the end of a loop"};
        if (auto why = differs(again->audio.channels, 0, last->audio.channels, 72000); !why.empty())
            return {"loop-end-blocks", why};
        // A track that waits for others begins as much earlier in the song, and so does what an
        // effect of it still rings with, or the filters of one that runs faster.
        // What goes round a rack's cable back is weaker by `share` at each frame, or stays for
        // ever. What modulates is read at every 32nd frame, which are others then, and may jump
        // there.
        const double share = fedBack(session);
        if (song.rings || song.runs || share >= 1 || otherwise(session) ||
            !session.modulations.empty())
            return {};
        const auto gone =
            share > 0 ? std::int64_t(std::ceil(std::log(1e-12) / std::log(share))) : 0;
        const bool faster = runsFaster(session);
        const auto early = render(punctual(session), in, 72000, 512);
        if (!early) return {"render", "in a loop: " + early.error().message};
        print("loop", one->audio.channels);
        print("loop-early", early->audio.channels);
        const bool moved = !session.envelopes.empty();  // these are read at such frames too
        if (auto why = differs(one->audio.channels, 0, early->audio.channels, 72000,
                               std::max<std::int64_t>(faster ? 1000 : 0, gone),
                               std::max(moved ? 1e-3 : 0,
                                        share > 0 ? rounding(session, early->audio.channels) : 0));
            !why.empty())
            return {"loop-late", why};
        return {};
    }
    return {};
}

Failure Player::check() const {
    if (auto failure = loops()) return failure;
    // A render doesn't depend on its blocks.
    for (const std::size_t head : {std::size_t{0}, song.heads.size() - 1}) {
        const Stretch all{.song = 0};
        const auto one = render(song.heads[head], all, 96000, 512);
        if (!one) return {"render", "head " + std::to_string(head) + ": " + one.error().message};
        for (const std::uint32_t size : {48u, 7u, 1024u}) {
            const auto other = render(song.heads[head], all, 96000, size, size == 1024 ? 3 : 1);
            if (!other) return {"render", other.error().message};
            if (auto why = differs(other->audio.channels, 0, one->audio.channels, 96000);
                !why.empty())
                return {"blocks", "head " + std::to_string(head) + ", blocks of " +
                                      std::to_string(size) + ": " + why};
        }
        // What was struck before is over a while after a start in the middle; a rack begins there.
        if (song.heads[head].racks.empty() && !rated(song.heads[head]) && !song.runs) {
            const Stretch middle{.song = 0.75};
            const std::int64_t from = 36000, warm = kSettles + kLatency;
            const auto part = render(song.heads[head], middle, 96000 - from, 512);
            if (!part) return {"render", part.error().message};
            if (auto why = differs(one->audio.channels, from, part->audio.channels, 96000 - from,
                                   warm, rounding(song.heads[head], part->audio.channels));
                !why.empty())
                return {"middle", "head " + std::to_string(head) + ": " + why};
        }
        if (song.heads.size() == 1) break;
    }
    const How hows[] = {{.name = "callback"},
                        {.name = "ahead", .ahead = true},
                        {.name = "ahead2", .ahead = true, .workers = 2},
                        {.name = "callback-reloaded", .reloaded = true},
                        {.name = "ahead-reloaded", .ahead = true, .workers = 1, .reloaded = true},
                        {.name = "callback-smooth", .smooth = true},
                        {.name = "ahead-smooth", .ahead = true, .smooth = true}};
    // Under a playrate a new plan is faded in, and the sum of two equal halves is rounded.
    double rounded = 0;
    if (std::ranges::any_of(song.heads, rated)) rounded = 1e-6;
    // The filters of an effect that runs faster know less of what was before when the next plan
    // comes at once, and what is faded begins a little elsewhere.
    if (std::ranges::any_of(song.heads, runsFaster)) rounded = 2e-3;
    std::vector<Heard> heard;
    for (const How& how : hows) {
        heard.push_back(play(how));
        if (!heard.back().error.empty())
            return {std::string(how.name) + "-error", heard.back().error};
        printSum(how.name, heard.back().out);
        if (how.smooth) {
            if (auto failure = steps(how, heard.back())) return failure;
            continue;
        }
        if (how.reloaded && (goesBack() || (how.ahead && hurries()))) continue;
        if (heard.size() == 3 || heard.size() == 5) {
            const auto& as = heard[1];
            if (auto why = differs(heard.back().out, 0, as.out, std::int64_t(as.out[0].size()), 0,
                                   how.reloaded ? rounded : 0);
                !why.empty())
                return {how.name, why};
        } else if (heard.size() == 4) {
            if (auto why = differs(heard.back().out, 0, heard[0].out,
                                   std::int64_t(heard[0].out[0].size()), 0, rounded);
                !why.empty())
                return {how.name, why};
        } else {
            for (const Stretch& stretch : heard.back().stretches) {
                const auto frames = stretch.to - stretch.from;
                std::ostringstream at;
                at << how.name << " from frame " << stretch.from << " to " << stretch.to
                   << ", after action " << stretch.action << ", head " << stretch.head
                   << ", song at " << stretch.song * kRate;
                if (played(stretch.from - kLatency, stretch.to)) continue;
                if (!startsAlike(stretch)) continue;
                // A loop that takes nothing away holds all that ever went into it.
                if (stretch.warm && fedBack(song.heads[stretch.head]) >= 1) continue;
                // What someone is heard through runs on through a stop.
                if (song.runs && (stretch.warm || std::ranges::any_of(song.heads, live))) continue;
                if (stretch.silent) {
                    double peak = 0;
                    for (const auto& c : heard.back().out)
                        peak = std::max(peak, engine_fixture::peakOf(c, std::size_t(stretch.from),
                                                                     std::size_t(stretch.to)));
                    if (peak > 1e-6)
                        return {std::string(how.name) + "-silence",
                                at.str() + ": still " + std::to_string(peak)};
                    continue;
                }
                bool clocked = false;
                for (std::size_t h = 0; h <= stretch.head; ++h) clocked |= rated(song.heads[h]);
                // From a place between two frames, or with a loop, there is no render to compare.
                if (clocked &&
                    (stretch.warm || stretch.loop.active() || !rated(song.heads[stretch.head])))
                    continue;
                const auto want = render(song.heads[stretch.head], stretch, frames, 512);
                if (!want) return {"render", want.error().message};
                const auto& head = song.heads[stretch.head];
                const std::int64_t from =
                    stretch.warm
                        ? stretch.warm
                        : std::max(glides(head), how.ahead && !live(head) ? 0 : fadesIn(head));
                if (auto why =
                        differs(heard.back().out, stretch.from, want->audio.channels, frames, from,
                                stretch.warm ? rounding(head, want->audio.channels) : 0);
                    !why.empty())
                    return {how.name + std::string(stretch.warm ? "-settled" : "-start"),
                            at.str() + ": " + why};
            }
        }
    }
    return {};
}

// A parameter whose curve is gone goes back to its own value once no executor needs the plan with
// the curve, so later where more plans come after it.
bool Player::goesBack() const {
    const auto drawn = [](const model::Session& session) {
        std::set<std::pair<Id, std::string>> out;
        for (const auto& e : session.envelopes)
            if (e.value->active && e.value->target.object.kind == model::Kind::Fx &&
                !model::effectivePoints(session, e.id).empty())
                out.emplace(e.value->target.object, e.value->target.param);
        return out;
    };
    for (std::size_t h = 1; h < song.heads.size(); ++h) {
        const auto now = drawn(song.heads[h]);
        for (const auto& was : drawn(song.heads[h - 1]))
            if (!now.contains(was) && song.heads[h].fx.contains(was.first)) return true;
    }
    return false;
}

// A level that is moved right after another edit is heard with that one, once the renderer has
// taken it, and at once where there was none: where a track is live a frame of its own.
bool Player::hurries() const {
    if (std::ranges::none_of(song.heads, live)) return false;
    std::int64_t last = -2 * block;
    return std::ranges::any_of(song.actions, [&](const Action& action) {
        return action.what == Action::Do::Load &&
               std::exchange(last, action.at) > action.at - 2 * block;
    });
}

// All that a gain in a song may be set by: its knob, what draws it and what moves it.
std::vector<std::pair<const void*, double>> gains(const model::Session& session) {
    std::vector<std::pair<const void*, double>> out;
    for (const auto& fx : session.fx)
        if (fx.value->plugin.id == "com.suppleaudio.test.gain" && fx.value->patch) {
            const auto* params = std::as_const(*fx.value->patch).find("params");
            const auto* gain = params ? params->find("gain") : nullptr;
            out.push_back({nullptr, gain ? gain->asDouble() : 0});
        }
    for (const auto& e : session.envelopes)
        if (e.value->target.param == "gain") out.push_back({e.value.get(), 0});
    for (const auto& m : session.modulations)
        if (m.value->target.param == "gain") out.push_back({m.value.get(), 0});
    return out;
}

// What an edit changes fades: a step is one that the song itself has there, before the edit or
// after it, or a fade's. The files are slow waves, and a fade is no shorter than 3 ms.
Failure Player::steps(const How& how, const Heard& heard) const {
    if (song.noise || song.rings || song.runs) return {};
    // A rack's cables that feed back more than they are fed grow without end, each time otherwise.
    for (const auto& channel : heard.out)
        if (std::ranges::any_of(channel, [](float x) { return std::fabs(x) > 4; })) return {};
    // By how much a latency may move what is heard, or the block a start waits for the renderer.
    // (Behind a disarm it waits for the callback too, where what played fades for a block before
    // that lets go of the track.)
    const bool disarms =
        std::ranges::any_of(song.heads, live) && !std::ranges::all_of(song.heads, live);
    std::int64_t near = std::max<std::int64_t>(400, (disarms ? 2 : 1) * block + 1);
    for (const Stretch& played : heard.songs) near = std::max(near, played.late + 400);
    // The song glides to another playrate, and until it is there no render is at the same place.
    const auto rate = [](const model::Session& head) {
        std::vector<const void*> drawn;
        for (const auto& e : head.envelopes)
            if (e.value->target.param == "playrate") drawn.push_back(e.value.get());
        return std::pair{head.project->playrate.rate, drawn};
    };
    // (Its curve stands in beats, and is elsewhere at another tempo.)
    if (std::ranges::any_of(song.heads, [&](const auto& h) {
            return rate(h) != rate(song.heads[0]) ||
                   (!rate(h).second.empty() && !h.tempo.sameStorage(song.heads[0].tempo));
        }))
        near += 12000;
    constexpr double kFade = 1.7 / 144;    // the steepest frame of a fade
    constexpr std::int64_t kTurns = 4800;  // an edit is heard by then
    auto total = std::int64_t(heard.out[0].size());
    if (!heard.songs.empty() && !heard.songs.back().silent)
        total = std::min(total, heard.songs.back().from + 20000);  // the device stops there
    // What the test's instrument steps by itself.
    std::vector<double> allowed(std::size_t(total), 1e-3);
    // A sostenuto pedal that an edit puts down catches all the notes held then, and each steps.
    const bool catches = std::ranges::any_of(song.heads, [](const auto& head) {
        return std::ranges::any_of(head.midi, [](const auto& m) {
            return std::ranges::any_of(m.value->sequence.controls, [](const auto& c) {
                return c.kind == midi::ControlKind::CC && c.number == 66;
            });
        });
    });
    // The largest of `values` within `near` of each, added to `allowed` from `at` on.
    const auto allow = [&](const std::vector<double>& values, std::int64_t at, double factor) {
        std::vector<std::int64_t> largest;
        std::size_t head = 0;
        const auto count = std::int64_t(values.size());
        for (std::int64_t i = 0; i < count + near; ++i) {
            if (i < count) {
                while (largest.size() > head &&
                       values[std::size_t(largest.back())] <= values[std::size_t(i)])
                    largest.pop_back();
                largest.push_back(i);
            }
            while (head < largest.size() && largest[head] < i - 2 * near) ++head;
            const auto frame = at + i - near;
            if (frame >= 0 && frame < total && head < largest.size())
                allowed[std::size_t(frame)] += factor * values[std::size_t(largest[head])];
        }
    };
    // A stretch converter's window doesn't begin at nothing, which waves as slow as these show: one
    // of 120 ms begins every 30 ms, with what it hears further on.
    constexpr double kWindow = 0.05;
    const std::int64_t lead = (how.ahead ? kAhead : 0) + kSettles;
    bool first = true, clocked = false;
    // Where a gain turns: at an edit, and where its curves or what moves it are elsewhere at once.
    std::vector<char> turns;
    auto set = gains(song.heads.front());
    std::size_t before = 0;
    for (const Stretch& played : heard.songs) {
        const auto now = gains(song.heads[played.head]);
        const auto action = song.actions[played.action].what;
        // (At a new tempo the beat stays, which is at another time then.)
        const bool elsewhere = action == Action::Do::Play || action == Action::Do::Stop ||
                               action == Action::Do::Seek ||
                               !song.heads[played.head].tempo.sameStorage(song.heads[before].tempo);
        before = played.head;
        turns.push_back(now != set || (elsewhere && std::ranges::any_of(now, [](const auto& g) {
                                           return g.first != nullptr;
                                       })));
        set = now;
    }
    for (std::size_t i = 0; i < heard.songs.size(); ++i) {
        Stretch from = heard.songs[i];
        if (catches && song.actions[from.action].what == Action::Do::Load)
            for (auto k = std::max<std::int64_t>(from.from - near, 0);
                 k < std::min(from.from + kAhead + kTurns, total); ++k)
                allowed[std::size_t(k)] += 4e-3;
        // What an edit makes of the song is heard from as much before it as the song is late.
        const auto done = song.actions[from.action].what;
        const double ahead = double(from.late) / kRate;
        const double begins = from.loop.active() ? double(from.loop.start) / kRate : 0;
        // (Behind a loop's end the song goes on, where a render from before it would turn back.)
        if (from.loop.active() && from.song * kRate >= double(from.loop.end)) from.loop = {};
        // Just behind a loop's turn that is the end of the pass before.
        const double turned =
            from.loop.active() && from.song >= begins && from.song - ahead < begins
                ? double(from.loop.end - from.loop.start) / kRate
                : 0;
        if ((done == Action::Do::Load || done == Action::Do::Loop) &&
            !rated(song.heads[from.head]) && from.launches.empty() && from.later.empty() &&
            from.song - ahead + turned >= begins) {
            from.song += turned - ahead;
            from.from -= from.late;
        }
        clocked |= rated(song.heads[from.head]);
        if (from.silent) continue;
        const auto until = i + 1 < heard.songs.size() ? heard.songs[i + 1].from : total;
        const auto frames = std::min(until + lead, total) - from.from;
        if (frames <= 0) continue;
        // A launch comes at a beat of its own, before the next action or behind it.
        auto launched = from;
        launched.launches = from.later;
        std::vector<const Stretch*> all{&from};
        if (from.later != from.launches) all.push_back(&launched);
        // (And what was asked for just before this action may be heard only behind it.)
        auto unheard = from;
        for (std::size_t e = i; e > 0 && from.from - heard.songs[e].from <= lead; --e)
            if (song.actions[heard.songs[e].action].what == Action::Do::Launch)
                unheard.launches = heard.songs[e - 1].launches;
        if (unheard.launches != from.launches) all.push_back(&unheard);
        for (const Stretch* played : all) {
            if (!startsAlike(*played)) return {};
            // (No render follows a playrate through a loop.)
            if (played->loop.active() && rated(song.heads[from.head])) return {};
            const auto want = render(song.heads[from.head], *played, frames, 512);
            if (!want) return {"render", want.error().message};
            const auto& out = want->audio.channels;
            const auto count = std::min(frames, std::int64_t(out[0].size()));
            std::vector<double> step(std::size_t(count), 0.0), peak(std::size_t(count), 0.0);
            for (const auto& c : out)
                for (std::int64_t k = 0; k < count; ++k) {
                    const auto at = std::size_t(k);
                    if (k)
                        step[at] = std::max(step[at], std::fabs(double(c[at]) - double(c[at - 1])));
                    peak[at] = std::max(peak[at], std::fabs(double(c[at])));
                }
            // Nothing is faded where the device plays for the first time.
            if (std::exchange(first, false)) step[0] = 1;
            // (Where a file ends, a converter rings, otherwise between other frames.)
            allow(step, from.from, clocked ? 2 : 1);
            // What an edit begins or ends is heard as loud as the strip was before an edit that the
            // renderer takes with it, until the strip has glided to its new level.
            for (std::size_t e = i; e > 0 && from.from - heard.songs[e].from <= kAhead; --e) {
                const auto gliding =
                    mixedAs(song.heads[from.head], song.heads[heard.songs[e - 1].head]);
                if (!gliding) continue;
                const auto louder = render(*gliding, *played, std::min(count, lead + near), 512);
                if (!louder) return {"render", louder.error().message};
                std::vector<double> steps(std::size_t(count), 0.0), peaks(std::size_t(count), 0.0);
                for (const auto& c : louder->audio.channels)
                    for (std::size_t k = 1; k < std::min(c.size(), steps.size()); ++k) {
                        steps[k] = std::max(steps[k], std::fabs(double(c[k]) - double(c[k - 1])));
                        peaks[k] = std::max(peaks[k], std::fabs(double(c[k])));
                    }
                allow(steps, from.from, clocked ? 2 : 1);
                allow(peaks, from.from, kFade);
            }
            // The filters of an effect that runs faster ring at a sound's first frame.
            allow(peak, from.from, kFade + (runsFaster(song.heads[from.head]) ? 0.01 : 0));
            if (clocked && song.heads[from.head].project->playrate.preservePitch) {
                allow(std::vector<double>(peak.size(), *std::ranges::max_element(peak)), from.from,
                      kWindow);
                // How it rings where a file ends depends on where it began, which after an edit is
                // elsewhere in the render.
                const double loudest = *std::ranges::max_element(peak);
                std::vector<double> ends(step.size(), 0.0);
                for (std::size_t k = 0; k < step.size(); ++k)
                    if (step[k] > kWindow * loudest)
                        for (std::int64_t n = -near; n <= 0; ++n)
                            if (const auto at = std::int64_t(k) + n; at >= 0)
                                ends[k] = std::max(ends[k], peak[std::size_t(at)]);
                allow(ends, from.from, 1);
            }
            // The test's gain turns at once, as no plug-in should, from what it played before to
            // what it does now.
            std::vector<double> turning(std::size_t(count), 0.0);
            for (std::size_t t = 0; t < turns.size(); ++t) {
                if (!turns[t]) continue;
                const std::int64_t at = heard.songs[t].from - from.from;
                // (Under a playrate the next plan waits as long.)
                const std::int64_t end =
                    std::min(count, at + (how.ahead || clocked ? kAhead : 0) + kTurns);
                for (auto k = std::max<std::int64_t>(at - near, 0); k < end; ++k)
                    turning[std::size_t(k)] = peak[std::size_t(k)];
            }
            allow(turning, from.from, 1);
            // The wrap of a loop ends the crossfade of a launch (launcher.md).
            if (played == &launched && played->loop.active()) allow(peak, from.from, 1);
        }
    }
    for (std::size_t c = 0; c < heard.out.size(); ++c)
        for (std::int64_t k = 1; k < total; ++k) {
            const auto at = std::size_t(k);
            const double step = std::fabs(double(heard.out[c][at]) - double(heard.out[c][at - 1]));
            if (step <= allowed[at]) continue;
            std::ostringstream out;
            out << "at frame " << k << " from " << heard.out[c][at - 1] << " to "
                << heard.out[c][at] << ", " << step << " where " << allowed[at] << " is allowed";
            return {std::string(how.name) + "-step", out.str()};
        }
    return {};
}

std::uint64_t setting(const char* key, std::uint64_t otherwise) {
    const char* text = std::getenv(key);
    if (!text) return otherwise;
    std::uint64_t value = 0;
    const auto end = text + std::strlen(text);
    const auto parsed = std::from_chars(text, end, value);
    REQUIRE_MESSAGE((parsed.ec == std::errc{} && parsed.ptr == end),
                    key << " must be an unsigned decimal integer");
    return value;
}

struct Trial {
    std::uint32_t block = 64, renderBlock = 64;
    Failure run(const Rows& rows, Song* made = nullptr) const {
        const auto dir = supple::test::uniqueTempDir("rs-");
        std::filesystem::create_directories(dir);
        Failure failure;
        {
            Stage stage(dir);
            const Song song = stage.build(rows);
            failure = Player{song, block, renderBlock}.check();
            if (made) *made = song;
        }
        std::filesystem::remove_all(dir);
        return failure;
    }
};

std::string text(const Rows& rows) {
    std::string out;
    for (const auto& row : rows) out += json::writeCompact(row.write()) + "\n";
    return out;
}

// Leaves out all that a failure doesn't need: rows, then notes, controllers and points.
Rows shrunk(Rows rows, const Trial& trial, const std::string& check) {
    const auto fails = [&](const Rows& some) { return trial.run(some).check == check; };
    for (std::size_t size = std::max<std::size_t>(1, rows.size() / 2);; size = (size + 1) / 2) {
        for (std::size_t from = 0; from < rows.size();) {
            Rows fewer = rows;
            const auto begin = fewer.begin() + std::ptrdiff_t(from);
            fewer.erase(begin, begin + std::ptrdiff_t(std::min(size, rows.size() - from)));
            if (!fewer.empty() && fails(fewer))
                rows = std::move(fewer);
            else
                from += size;
        }
        if (size == 1) break;
    }
    for (std::size_t i = 0; i < rows.size(); ++i)
        for (const char* key : {"notes", "controls", "points"})
            for (std::size_t k = 0;;) {
                const auto* list = std::as_const(rows[i].args).find(key);
                if (!list || !list->isArray() || k >= list->asArray().size()) break;
                Rows fewer = rows;
                auto& values = fewer[i].args[key].asArray();
                values.erase(values.begin() + std::ptrdiff_t(k));
                if (fails(fewer))
                    rows = std::move(fewer);
                else
                    ++k;
            }
    return rows;
}

}  // namespace

TEST_CASE("random songs sound as they say while they are edited" * doctest::description("rt")) {
    const auto first = setting("SUPPLE_SONGS_SEED", 1);
    const auto count = setting("SUPPLE_SONGS_COUNT", 4);
    const bool shrinks = setting("SUPPLE_SONGS_SHRINK", 0) != 0;
    const bool goesOn = setting("SUPPLE_SONGS_CONTINUE", 0) != 0;
    if (const char* path = std::getenv("SUPPLE_SONGS_REPLAY")) {
        std::ifstream in(path);
        REQUIRE(in);
        std::string line;
        REQUIRE(static_cast<bool>(std::getline(in, line)));
        const auto head = json::parse(line).value();
        const Trial trial{std::uint32_t(head.find("block")->asInt()),
                          std::uint32_t(head.find("render_block")->asInt())};
        Rows rows;
        while (std::getline(in, line))
            if (!line.empty()) rows.push_back(Row::read(json::parse(line).value()));
        auto failure = trial.run(rows);
        if (failure && shrinks) {
            rows = shrunk(rows, trial, failure.check);
            failure = trial.run(rows);
            std::cout << line << "\n" << text(rows) << std::endl;
        }
        CHECK_MESSAGE(!failure, failure.check << ": " << failure.what);
        return;
    }
    std::map<std::string, std::size_t> refused, failed;
    std::size_t rows = 0, done = 0;
    for (std::uint64_t seed = first; seed < first + count; ++seed) {
        Random r{seed * 7919};
        const std::uint32_t blocks[] = {64, 128, 240, 480, 96, 37};
        const std::uint32_t renderBlocks[] = {64, 128, 256, 1024};
        const Trial trial{blocks[r.pick(6)], renderBlocks[r.pick(4)]};
        const auto song = Writer(seed).write();
        if (std::getenv("SUPPLE_SONGS_SUMS")) std::cout << "song " << seed << "\n";
        Song made;
        auto failure = trial.run(song, &made);
        rows += song.size();
        done += made.done;
        for (const auto& [why, message] : made.refused) ++refused[why + ": " + message];
        if (!failure) continue;
        ++failed[failure.check];
        std::cout << "seed " << seed << ": " << failure.check << ": " << failure.what << std::endl;
        if (shrinks) {
            const auto less = shrunk(song, trial, failure.check);
            failure = trial.run(less);
            std::cout << "{\"block\":" << trial.block << ",\"render_block\":" << trial.renderBlock
                      << "}\n"
                      << text(less) << "  " << failure.check << ": " << failure.what << std::endl;
        }
        if (!goesOn) FAIL_CHECK("seed " << seed << ": " << failure.check << ": " << failure.what);
        if (!goesOn) break;
    }
    std::cout << "random songs: " << count << " from " << first << ", rows " << rows << ", done "
              << done << std::endl;
    for (const auto& [check, times] : failed) std::cout << "  " << check << " " << times << "\n";
    if (setting("SUPPLE_SONGS_REFUSED", 0))
        for (const auto& [why, times] : refused) std::cout << times << " x " << why << "\n";
}
