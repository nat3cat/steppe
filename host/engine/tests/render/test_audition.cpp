// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// An audition in the device callback (ADR-0094): outputs 1/2, after the
// project's output and outside it, in both executors, stopped or playing; and
// files, which are read from the disk while they play.
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <memory>
#include <thread>
#include <utility>
#include <vector>

#include "../../../../tests/file_platform.h"
#include "app/audition_load.h"
#include "disk/disk_audio.h"
#include "disk/slow_disk.h"
#include "engine_fixture.h"
#include "realtime/realtime_common.h"
#include "supple/audio/audio_file.h"
#include "supple/engine/app.h"

using namespace supple;
using namespace supple::engine;
using namespace engine_fixture;
namespace fs = std::filesystem;

namespace {
// A voice of `frames` that no two frames of share a value: left a rising
// ramp, right a falling one (or none: mono).
std::shared_ptr<AuditionVoice> rampVoice(std::size_t frames, bool stereo = true) {
    auto v = std::make_shared<AuditionVoice>();
    for (std::size_t i = 0; i < frames; ++i) {
        v->left.push_back(0.25f + 0.5f * static_cast<float>(i) / static_cast<float>(frames));
        if (stereo)
            v->right.push_back(-0.25f - 0.5f * static_cast<float>(i) / static_cast<float>(frames));
    }
    return v;
}

constexpr std::uint32_t kBlock = 256;
constexpr std::int64_t kCycles = 120;
constexpr std::uint32_t kFade = 240;  // 5 ms at 48 kHz

// `cycles` device cycles of `session` (played or not) on four outputs. At
// each cycle `step(engine, cycle)` runs first, so what it publishes is taken
// at that cycle's first frame. Returns the capture.
template <class Step>
std::vector<std::vector<float>> run(const model::Session& session, const EngineOptions& options,
                                    bool play, Step step) {
    auto [pool, media, backend, engine] =
        ManualRig(options, {.sampleRate = 48000, .blockSize = kBlock, .outputs = 4},
                  {.captureFrames = kCycles * kBlock});
    REQUIRE(engine.load(session));
    if (play) engine.play();
    for (std::int64_t c = 0; c < kCycles; ++c) {
        if (options.anticipative && play) REQUIRE(engine.awaitRendered((c + 1) * kBlock));
        step(engine, c);
        backend.run(1);
    }
    CHECK(engine.processErrors() == 0);
    engine.stop();
    return backend.capture().channels;
}
}  // namespace

TEST_CASE("audition: a file plays on outputs 1 and 2 over the project, in both executors" *
          doctest::description("rt")) {
    const model::Session silent = model::Session::create(model::Project::linear());
    const model::Session song = synthSession();
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}})
        for (const bool playing : {false, true})
            for (const bool stereo : {true, false}) {
                CAPTURE(options.anticipative);
                CAPTURE(playing);
                CAPTURE(stereo);
                const model::Session& session = playing ? song : silent;
                const auto voice = rampVoice(7000, stereo);  // 27.3 cycles
                const std::int64_t at = 10;                  // the cycle it starts at
                std::vector<AuditionState> states;
                const auto without = run(session, options, playing, [](Engine&, std::int64_t) {});
                const auto with = run(session, options, playing, [&](Engine& e, std::int64_t c) {
                    if (c == at) CHECK(e.audition(voice) != 0);
                    states.push_back(e.auditionState());
                });
                if (playing) CHECK(*std::max_element(without[0].begin(), without[0].end()) > 0.01f);
                const std::size_t from = at * kBlock, to = from + voice->frames();
                const auto& right = stereo ? voice->right : voice->left;
                // The file's samples added to the project's, sample for sample
                // (a gain of exactly 1), from the cycle it was published at.
                for (std::size_t c = 0; c < 4; ++c) {
                    CAPTURE(c);
                    std::size_t wrong = with[c].size();
                    for (std::size_t i = 0; i < with[c].size() && wrong == with[c].size(); ++i) {
                        float expected = without[c][i];
                        if (c < 2 && i >= from && i < to)
                            expected += (c == 0 ? voice->left : right)[i - from];
                        if (with[c][i] != expected) wrong = i;
                    }
                    CHECK(wrong == with[c].size());  // the first frame that differs
                }
                if (!playing) CHECK(*std::max_element(without[0].begin(), without[0].end()) == 0);
                // The state seen before each cycle: none, then the voice
                // from where the callback is, then none once it has ended.
                REQUIRE(states.size() == kCycles);
                CHECK_FALSE(states[at].playing);  // published, not yet taken
                for (std::int64_t c = at + 1; c < kCycles; ++c) {
                    CAPTURE(c);
                    const auto played = static_cast<std::size_t>(c - at) * kBlock;
                    CHECK(states[static_cast<std::size_t>(c)].playing ==
                          (played < voice->frames()));
                    if (played < voice->frames())
                        CHECK(states[static_cast<std::size_t>(c)].position ==
                              static_cast<std::int64_t>(played));
                }
            }
}

TEST_CASE("audition: a stop fades out over 5 ms; a new file starts while the old fades" *
          doctest::description("rt")) {
    const model::Session silent = model::Session::create(model::Project::linear());
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}}) {
        CAPTURE(options.anticipative);
        const auto first = rampVoice(20000), second = rampVoice(3000, false);
        const std::int64_t at = 4, change = 12;
        const std::size_t played = (change - at) * kBlock;  // where the first is
        auto gain = [](std::uint32_t i) {
            return 1.0f - static_cast<float>(i + 1) / static_cast<float>(kFade);
        };
        SUBCASE("stop") {
            const auto out = run(silent, options, false, [&](Engine& e, std::int64_t c) {
                if (c == at) e.audition(first);
                if (c == change) CHECK(e.audition(nullptr) == 0);
            });
            const std::size_t from = change * kBlock;
            for (std::uint32_t i = 0; i < kFade; ++i) {
                CAPTURE(i);
                CHECK(out[0][from + i] == gain(i) * first->left[played + i]);
                CHECK(out[1][from + i] == gain(i) * first->right[played + i]);
            }
            CHECK(out[0][from + kFade - 1] == 0.0f);  // the last frame of the fade
            for (std::size_t i = from + kFade; i < out[0].size(); ++i) {
                CAPTURE(i);
                REQUIRE(out[0][i] == 0.0f);
                REQUIRE(out[1][i] == 0.0f);
            }
        }
        SUBCASE("replace") {
            const auto out = run(silent, options, false, [&](Engine& e, std::int64_t c) {
                if (c == at) e.audition(first);
                if (c == change) e.audition(second);
            });
            const std::size_t from = change * kBlock;
            for (std::uint32_t i = 0; i < second->frames(); ++i) {
                CAPTURE(i);
                // The old fades (added first), the new starts at its first sample.
                const float fading = i < kFade ? gain(i) * first->left[played + i] : 0.0f;
                REQUIRE(out[0][from + i] == (0.0f + fading) + second->left[i]);
            }
            for (std::size_t i = from + second->frames(); i < out[0].size(); ++i)
                REQUIRE(out[0][i] == 0.0f);
        }
    }
}

TEST_CASE("audition: the engine frees a voice once the callback no longer reads it" *
          doctest::description("rt")) {
    const model::Session silent = model::Session::create(model::Project::linear());
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}}) {
        CAPTURE(options.anticipative);
        auto pool = makePool();
        MediaCache media;
        // Blocks of 128: the 240-frame fade spans two cycles.
        DummyBackend backend({.mode = DummyBackend::Mode::Manual, .captureFrames = 4096});
        Engine engine(pool, media, options);
        REQUIRE(engine.start(backend, {.sampleRate = 48000, .blockSize = 128}));
        REQUIRE(engine.load(silent));
        std::weak_ptr<AuditionVoice> first, second;
        {
            auto a = rampVoice(1000), b = rampVoice(100000);
            first = a;
            second = b;
            engine.audition(std::move(a));
            backend.run(1);
            engine.service();
            CHECK_FALSE(first.expired());  // playing
            engine.audition(std::move(b));
        }
        engine.service();
        CHECK_FALSE(first.expired());  // not yet seen to be replaced
        backend.run(1);                // takes the second; the first fades
        engine.service();
        CHECK_FALSE(first.expired());  // 128 of its 240 fade frames
        backend.run(1);                // the fade is done
        engine.service();
        CHECK(first.expired());
        CHECK_FALSE(second.expired());
        engine.audition(nullptr);
        backend.run(2);
        engine.service();
        CHECK(second.expired());
        CHECK_FALSE(engine.auditionState().playing);
        // Stopping the engine drops a voice still playing.
        auto c = rampVoice(100000);
        std::weak_ptr<AuditionVoice> third = c;
        engine.audition(std::move(c));
        backend.run(1);
        CHECK(engine.auditionState().playing);
        engine.stop();
        CHECK(third.expired());
        CHECK_FALSE(engine.auditionState().playing);
    }
}

namespace {
// Audio read from `disk`, of which a voice holds the first `held` frames after
// `start`; reading from frame `broken` on fails.
std::shared_ptr<AuditionVoice> diskVoice(disk_audio::SlowDisk& disk, const audio::AudioData& data,
                                         std::int64_t held, std::int64_t start = 0,
                                         std::int64_t broken = INT64_MAX) {
    struct Source final : detail::PageSource {
        Source(const audio::AudioData& d, std::int64_t b) : data(d), broken(b) {}
        Status read(std::int64_t first, std::size_t count, float* const* out) override {
            if (first + static_cast<std::int64_t>(count) > broken)
                return Error("test.broken", "a bad sector");
            for (std::size_t c = 0; c < data.channels.size(); ++c)
                std::copy_n(data.channels[c].begin() + first, count, out[c]);
            return okStatus();
        }
        const audio::AudioData& data;
        std::int64_t broken;
    };
    auto voice = std::make_shared<AuditionVoice>();
    voice->stream = std::make_shared<detail::DiskStream>(
        disk.reader, std::make_unique<Source>(data, broken), data.channels.size(),
        static_cast<std::int64_t>(data.frames()));
    voice->streamFrames = data.frames();
    voice->start = static_cast<std::size_t>(start);
    voice->entry = std::make_shared<detail::DiskPins>();
    voice->entry->hold(voice->stream, start, held);
    disk.settle();
    return voice;
}

// The first frame where `out` is not `expected`, or their size.
std::size_t firstWrong(const std::vector<float>& out, const std::vector<float>& expected) {
    REQUIRE(out.size() == expected.size());
    return static_cast<std::size_t>(std::mismatch(out.begin(), out.end(), expected.begin()).first -
                                    out.begin());
}
}  // namespace

TEST_CASE("audition: a file the disk is late with falls silent, holds its place and comes back" *
          doctest::description("rt")) {
    const model::Session silent = model::Session::create(model::Project::linear());
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}})
        for (const std::size_t channels : {2, 1}) {
            CAPTURE(options.anticipative);
            CAPTURE(channels);
            disk_audio::SlowDisk disk("audition-late-");
            const audio::AudioData file = disk_audio::noise(0.4, channels, 7);  // 19200 frames
            const auto voice = diskVoice(disk, file, 2 * disk_audio::kPage);    // 8192
            disk.open(false);
            detail::DiskPins rest;
            const std::int64_t at = 5, back = 60;
            const auto out = run(silent, options, false, [&](Engine& e, std::int64_t c) {
                if (c == at) CHECK(e.audition(voice) != 0);
                if (c == back - 1) {
                    CHECK(e.auditionState().playing);  // it waits
                    CHECK(e.auditionState().position == 7936 + kFade);
                }
                if (c == back) {
                    disk.open(true);
                    rest.hold(voice->stream, 0, voice->stream->frames());
                    disk.settle();
                }
            });
            // Whole blocks play as long as the fade after them is there too: up to
            // frame 7936, since 7936 + 256 + 240 is past the 8192 there are.
            for (std::size_t c = 0; c < 2; ++c) {
                CAPTURE(c);
                const auto& audio = file.channels[c % channels];
                std::vector<float> expected(out[c].size());
                std::size_t put = at * kBlock, frame = 0;
                for (; frame < 7936; ++frame) expected[put++] = audio[frame];
                for (std::uint32_t i = 0; i < kFade; ++i)
                    expected[put++] =
                        (1.0f - static_cast<float>(i + 1) / static_cast<float>(kFade)) *
                        audio[frame++];
                put = back * kBlock;
                for (std::uint32_t i = 1; i < kFade; ++i)
                    expected[put++] =
                        (1.0f - static_cast<float>(kFade - i) / static_cast<float>(kFade)) *
                        audio[frame++];
                for (; frame < audio.size(); ++frame) expected[put++] = audio[frame];
                CHECK(firstWrong(out[c], expected) == expected.size());
            }
            CHECK(std::all_of(out[2].begin(), out[2].end(), [](float v) { return v == 0.0f; }));
            CHECK(disk.reader->stats().gaps == 0);
        }
}

TEST_CASE("audition: a file played from the middle fades in; one that cannot be read ends" *
          doctest::description("rt")) {
    const model::Session silent = model::Session::create(model::Project::linear());
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}}) {
        CAPTURE(options.anticipative);
        disk_audio::SlowDisk disk("audition-start-");
        const audio::AudioData file = disk_audio::noise(0.4, 2, 8);
        const std::int64_t start = 1000, broken = 3 * disk_audio::kPage;  // 12288
        const auto voice = diskVoice(disk, file, file.channels[0].size(), start, broken);
        std::vector<AuditionState> states;
        const auto out = run(silent, options, false, [&](Engine& e, std::int64_t c) {
            if (c == 0) CHECK(e.audition(voice) != 0);
            states.push_back(e.auditionState());
        });
        // Whole blocks from frame 1000 on, as long as the next one's fade is there: 43
        // of them, then the fade.
        const std::int64_t whole = (broken - start - kBlock - kFade) / kBlock + 1;
        for (std::size_t c = 0; c < 2; ++c) {
            CAPTURE(c);
            std::vector<float> expected(out[c].size());
            for (std::int64_t i = 0; i < whole * kBlock + kFade; ++i) {
                float gain = 1.0f;
                if (i + 1 < kFade)
                    gain = 1.0f - static_cast<float>(kFade - i - 1) / static_cast<float>(kFade);
                if (i >= whole * kBlock)
                    gain = 1.0f -
                           static_cast<float>(i - whole * kBlock + 1) / static_cast<float>(kFade);
                expected[static_cast<std::size_t>(i)] =
                    gain * file.channels[c][static_cast<std::size_t>(start + i)];
            }
            CHECK(firstWrong(out[c], expected) == expected.size());
        }
        CHECK(states[1].position == start + kBlock);
        CHECK(states[static_cast<std::size_t>(whole)].playing);
        CHECK_FALSE(states[static_cast<std::size_t>(whole) + 1].playing);
        CHECK(voice->stream->failure()->code == "test.broken");
        CHECK(disk.reader->stats().gaps == 0);
    }
}

namespace {
// The app on a device the test runs by hand, whose files are read a few blocks at a
// time by a disk the device waits for.
struct AuditionApp {
    explicit AuditionApp(std::int64_t cycles)
        : backend({.mode = DummyBackend::Mode::Manual, .captureFrames = cycles * kBlock}) {
        MediaCacheTestAccess::defaults().reader = reader;
        AppOptions o;
        o.workdir = folder.path;
        o.chainDir = folder.path / "chains";
        o.presetDir = folder.path / "presets";
        o.templateDir = folder.path / "templates";
        o.projectTemplateDir = folder.path / "project-templates";
        o.pluginPath = {kFixture};
        o.auditionMaxFrames = 12000;  // of audio made in memory: a file has no limit
        app = requireValue(EngineApp::create(o, model::Project::linear()));
        MediaCacheTestAccess::defaults() = before;
        fs::create_directories(app->mediaDir());
    }
    ~AuditionApp() { app->stopEngine(); }

    void start(double rate = 48000) {
        REQUIRE(app->startEngine(backend, {.sampleRate = rate, .blockSize = kBlock, .outputs = 4},
                                 {.anticipative = false})
                    .ok());
    }
    Result<json::Value> call(std::string command, const json::Value& args) {
        cmd::Dispatcher d(registry, *app);
        return d.execute({std::move(command), args, {cmd::Origin::Type::Test, "unit", ""}});
    }
    Result<json::Value> play(const fs::path& file, double from = 0) {
        return call("audition.play",
                    json::Value::object({{"path", file.string()}, {"start", from}}));
    }
    // Opened off this thread: waits on the state, not the clock.
    void decode() {
        while (app->audition().status().decoding) {
            app->tick();
            std::this_thread::yield();
        }
    }
    // Runs until it has ended; what was heard meanwhile.
    std::vector<std::vector<float>> hear() {
        decode();
        CHECK(app->audition().status().playing);  // published, taken at the next cycle
        const auto from = static_cast<std::size_t>(backend.cycles() * kBlock);
        while (app->audition().status().playing) {
            backend.run(1);
            app->tick();
            REQUIRE(static_cast<std::size_t>(backend.cycles() * kBlock) <=
                    backend.capture().channels[0].size());
        }
        std::vector<std::vector<float>> out;
        for (const auto& channel : backend.capture().channels)
            out.emplace_back(channel.begin() + static_cast<std::ptrdiff_t>(from),
                             channel.begin() + backend.cycles() * kBlock);
        return out;
    }

    MediaCacheOptions before = MediaCacheTestAccess::defaults();
    ProcessTempDir folder{"supple-audition-", true};
    std::shared_ptr<detail::DiskReader> reader =
        std::make_shared<detail::DiskReader>(disk_audio::tinyPages());
    EngineRegistry registry;
    DummyBackend backend;
    std::unique_ptr<EngineApp> app;
};

// `audio` from `start` on, and silence for the rest of the cycle it ends in.
void checkHeard(const std::vector<std::vector<float>>& out, const audio::AudioData& audio,
                std::size_t start = 0) {
    const std::size_t frames = audio.frames() - start;
    REQUIRE(out[0].size() == (frames + kBlock - 1) / kBlock * kBlock);
    for (std::size_t c = 0; c < 4; ++c) {
        CAPTURE(c);
        std::vector<float> expected(out[c].size());
        for (std::size_t i = 0; c < 2 && i < frames; ++i) {
            const float gain = start > 0 && i + 1 < kFade
                                   ? 1.0f - static_cast<float>(kFade - i - 1) / float(kFade)
                                   : 1.0f;
            expected[i] = gain * audio.channels[c][start + i];
        }
        CHECK(firstWrong(out[c], expected) == expected.size());
    }
}
}  // namespace

TEST_CASE("audition: a file plays to its end at the device's rate, from any place") {
    // Through the commands. Opened off the model thread: audition.play answers at once
    // (decoding), tick() hands the voice to the engine once its first seconds are
    // there. The files are longer than those seconds, and than what the cap of
    // audio made in memory lets through.
    AuditionApp t(4000);
    auto& app = t.app;
    // Three seconds of stereo, every frame distinct, compressed or not.
    audio::AudioData slow = disk_audio::noise(3, 2, 1, 44100), fast = disk_audio::noise(3, 2, 2);
    const fs::path flac = app->mediaDir() / "take.flac", wav = app->mediaDir() / "fast.wav";
    REQUIRE(audio::writeFlac(flac, slow));
    REQUIRE(audio::writeWav(wav, fast));
    slow = requireValue(audio::readAudio(flac));
    const auto expected = requireValue(audio::resample(slow, 48000));

    CHECK(requireError(t.play(flac)).code == "engine.stopped");
    t.start();
    // Files that are not there or not audio.
    std::ofstream(app->mediaDir() / "notes.txt") << "text";
    for (const char* bad : {"missing.wav", "notes.txt"}) {
        CAPTURE(bad);
        CHECK(requireError(t.play(bad)).code == "audition.file");
    }
    t.backend.run(4);  // the project plays nothing

    auto played = requireValue(t.play(flac));
    CHECK(played.find("seconds")->asDouble() == doctest::Approx(3));
    CHECK(played.find("sample_rate")->asDouble() == 44100.0);
    CHECK(played.find("channels")->asInt() == 2);
    CHECK(app->audition().status().playing);
    // A relative name is in the media folder: the same file.
    auto again = requireValue(t.play("take.flac"));
    CHECK(fs::equivalent(again.find("path")->asString(), flac));
    checkHeard(t.hear(), expected);
    // Heard to the end, it is closed: whoever wants to replace or delete it can.
    t.backend.run(1);
    app->tick();
    CHECK(t.reader->stats().openFiles == 0);

    // From a place in it, at the file's rate and at another.
    requireValue(t.play(flac, 1.25));
    CHECK(app->audition().status().position == 1.25);
    t.decode();
    CHECK(app->audition().status().position == 1.25);
    checkHeard(t.hear(), expected, 60000);
    requireValue(t.play("fast.wav", 0.5));
    checkHeard(t.hear(), fast, 24000);

    // Another place in what plays takes over from it.
    requireValue(t.play(wav));
    t.decode();
    t.backend.run(10);
    requireValue(t.play(wav, 2));
    t.decode();
    const auto from = static_cast<std::ptrdiff_t>(t.backend.cycles() * kBlock);
    t.backend.run(2);
    CHECK(t.backend.capture().channels[0][static_cast<std::size_t>(from) + kBlock] ==
          fast.channels[0][96000 + kBlock]);
    CHECK(app->audition().status().position == doctest::Approx(2 + 2 * kBlock / 48000.0));
    // There is nothing at or past the end, and what plays goes on.
    for (const double end : {3.0, 4.0}) {
        const auto refused = requireError(t.play(wav, end));
        CHECK(refused.code == "audition.start");
        CHECK(refused.path == "/args/start");
    }
    CHECK(app->audition().status().playing);

    // audition.stop ends one that plays; a new project does too.
    auto stopped = requireValue(t.call("audition.stop", json::Value::object()));
    CHECK_FALSE(stopped.find("playing")->asBool());
    CHECK_FALSE(app->audition().status().playing);
    requireValue(t.play(wav));
    t.decode();
    CHECK(app->audition().status().playing);
    REQUIRE(t.call("project.new", json::Value::object()));
    CHECK_FALSE(app->audition().status().playing);
}

TEST_CASE("audition: a file that says more than it holds plays what is there") {
    AuditionApp t(3000);
    auto& app = t.app;
    const auto errors = [&] {
        std::vector<std::string> codes;
        for (const auto& [topic, payload] : app->takeEvents())
            if (topic == "audition.error") codes.push_back(payload.find("code")->asString());
        return codes;
    };
    const audio::AudioData file = disk_audio::noise(6, 2, 3);
    const fs::path flac = app->mediaDir() / "take.flac";
    REQUIRE(audio::writeFlac(flac, file));
    const auto expected = requireValue(audio::readAudio(flac));
    t.start();

    // 2^36 - 1 frames, the most its header can claim, at the lowest five bytes of 21..25.
    const auto patch = [&](bool most) {
        std::fstream io(flac, std::ios::in | std::ios::out | std::ios::binary);
        char bytes[5];
        io.seekg(21).read(bytes, 5);
        if (most) {
            bytes[0] = static_cast<char>(bytes[0] | 0x0f);
            std::fill(bytes + 1, bytes + 5, '\xff');
        }
        io.seekp(21).write(bytes, 5);
    };
    const auto whole = fs::file_size(flac);
    patch(true);
    requireValue(t.play(flac));
    checkHeard(t.hear(), expected);
    CHECK(errors().empty());
    requireValue(t.play(flac, 2));  // it is known by now
    t.decode();
    CHECK(app->audition().status().seconds == 6);
    app->audition().stop();

    // Cut off half way: the message comes instead of silence for the rest.
    REQUIRE(audio::writeFlac(flac, file));
    fs::resize_file(flac, whole / 2);
    requireValue(t.play(flac));
    const auto heard = t.hear();
    CHECK(heard[0].size() > 130000);
    CHECK(heard[0].size() < 160000);
    CHECK(errors() == std::vector<std::string>{"audio.truncated"});
    // As it does for a place that isn't there.
    requireValue(t.play(flac, 5));
    t.decode();
    CHECK_FALSE(app->audition().status().playing);
    CHECK(errors() == std::vector<std::string>{"audio.truncated"});
    // However little is left, it is heard.
    fs::resize_file(flac, whole / 5);
    requireValue(t.play(flac));
    const auto start = t.hear();
    REQUIRE(start[0].size() > 40000);
    CHECK(start[0].size() < 65000);
    CHECK(std::equal(start[0].begin(), start[0].begin() + 40000, expected.channels[0].begin()));
    CHECK(errors() == std::vector<std::string>{"audio.truncated"});
}

TEST_CASE("audition: a short file that doesn't say how long it is has its length while it plays") {
    AuditionApp t(3000);
    auto& app = t.app;
    const fs::path flac = app->mediaDir() / "hit.flac";
    REQUIRE(audio::writeFlac(flac, disk_audio::noise(0.5, 2, 3)));
    {  // as a program writes it that can't go back: no frame count in its header
        std::fstream io(flac, std::ios::in | std::ios::out | std::ios::binary);
        char bytes[5];
        io.seekg(21).read(bytes, 5);
        bytes[0] = static_cast<char>(bytes[0] & 0xf0);
        std::fill(bytes + 1, bytes + 5, '\0');
        io.seekp(21).write(bytes, 5);
    }
    t.start();
    requireValue(t.play(flac));
    t.decode();
    CHECK(app->audition().status().playing);
    CHECK(app->audition().status().seconds == 0.5);
}

TEST_CASE("audition: a file that moves while it plays goes on, and one that is gone says so") {
    AuditionApp t(3000);
    auto& app = t.app;
    const audio::AudioData file = disk_audio::noise(3, 2, 3);
    const fs::path here = t.folder.path / "here", there = t.folder.path / "there";
    fs::create_directories(here);
    REQUIRE(audio::writeWav(here / "take.wav", file));
    const auto errors = [&] {
        std::vector<std::string> codes;
        for (const auto& [topic, payload] : app->takeEvents())
            if (topic == "audition.error") codes.push_back(payload.find("code")->asString());
        return codes;
    };
    t.start();

    // As a first save moves the media of a project.
    requireValue(t.play(here / "take.wav"));
    t.decode();
    const auto from = static_cast<std::size_t>(t.backend.cycles() * kBlock);
    t.backend.run(20);
    app->audition().releaseFile();
    const auto resume = app->media().letGo(here, there);
    CHECK(t.reader->stats().openFiles == 0);
    fs::rename(here, there);
    resume();
    app->audition().moved(here, there);
    CHECK(app->audition().status().path == (there / "take.wav").string());
    const auto rest = t.hear();
    const auto& left = t.backend.capture().channels[0];
    CHECK(std::equal(file.channels[0].begin(), file.channels[0].end(),
                     left.begin() + static_cast<std::ptrdiff_t>(from)));
    CHECK(rest[0].size() == (file.frames() + kBlock - 1) / kBlock * kBlock - 20 * kBlock);
    CHECK(errors().empty());

    // Its start is in memory, and the rest is gone by the time it is read.
    requireValue(t.play(there / "take.wav"));
    t.decode();
    const auto goOn = app->media().letGo(there, there);
    fs::remove_all(there);
    goOn();
    const auto heard = t.hear();
    CHECK(heard[0].size() >= 90000);  // most of the two seconds
    CHECK(heard[0].size() < 100000);
    CHECK(errors() == std::vector<std::string>{"audio.open"});
    CHECK_FALSE(app->audition().status().playing);
}

TEST_CASE("audition: audio made in memory is prepared without an engine") {
    audio::AudioData sound;
    sound.sampleRate = 48000;
    sound.channels = {{0.1f, 0.2f, 0.3f, 0.4f}, {0.5f, 0.6f, 0.7f, 0.8f}, {1, 1, 1, 1}};

    // At the device's rate: the first two channels, sample for sample.
    auto same = requireValue(prepareAudition(sound, 48000));
    CHECK(same.voice->left == sound.channels[0]);
    CHECK(same.voice->right == sound.channels[1]);
    CHECK(same.deviceRate == 48000);
    CHECK(same.info.path.empty());
    CHECK(same.info.channels == 3);
    CHECK(same.info.sampleRate == 48000);
    CHECK(same.info.seconds == doctest::Approx(4 / 48000.0));
    CHECK_FALSE(same.info.truncated);

    // One channel stays mono.
    audio::AudioData mono = sound;
    mono.channels.resize(1);
    CHECK(requireValue(prepareAudition(mono, 48000)).voice->right.empty());

    // The cap counts at the higher of the two rates, on either side.
    for (const double rate : {24000.0, 96000.0}) {
        CAPTURE(rate);
        audio::AudioData longer;
        longer.sampleRate = rate;
        longer.channels.assign(2, std::vector<float>(1000));
        for (std::size_t i = 0; i < 1000; ++i)
            longer.channels[0][i] = 0.5f * static_cast<float>(std::sin(0.01 * double(i)));
        auto capped = requireValue(prepareAudition(longer, 48000, 400));
        const std::size_t kept = rate < 48000 ? 200 : 400;
        CHECK(capped.info.truncated);
        CHECK(capped.info.seconds == doctest::Approx(static_cast<double>(kept) / rate));
        CHECK(capped.voice->frames() <= 400);
        for (auto& channel : longer.channels) channel.resize(kept);
        const auto expected = requireValue(audio::resample(longer, 48000));
        CHECK(capped.voice->left == expected.channels[0]);
        CHECK(capped.voice->right == expected.channels[1]);
    }

    // What the callback could not read safely is refused, at equal rates too.
    auto refused = [](audio::AudioData audio, double rate) {
        return requireError(prepareAudition(std::move(audio), rate)).code;
    };
    audio::AudioData ragged = sound;
    ragged.channels[1].pop_back();
    CHECK(refused(ragged, 48000) == "audition.audio");
    audio::AudioData none;
    CHECK(refused(none, 48000) == "audition.audio");
    CHECK(refused(sound, 0) == "audition.audio");
    audio::AudioData unrated = sound;
    unrated.sampleRate = 0;
    CHECK(refused(unrated, 48000) == "audition.audio");
}

TEST_CASE("audition: prepared audio plays under its label and shares the file audition's bus") {
    const fs::path root = supple::test::uniqueTempDir("supple-audition-memory-");
    struct Cleanup {
        fs::path dir;
        ~Cleanup() { fs::remove_all(dir); }
    } cleanup{root};
    AppOptions o;
    o.workdir = root;
    o.chainDir = root / "chains";
    o.presetDir = root / "presets";
    o.templateDir = root / "templates";
    o.projectTemplateDir = root / "project-templates";
    o.pluginPath = {kFixture};
    auto app = requireValue(EngineApp::create(o, model::Project::linear()));
    auto sound = [](std::size_t frames) {
        const auto ramp = rampVoice(frames);
        audio::AudioData data;
        data.sampleRate = 48000;
        data.channels = {ramp->left, ramp->right};
        return data;
    };
    const auto prepared = requireValue(prepareAudition(sound(1000), 48000));

    // Headless with the engine stopped: refused, and nothing is remembered.
    CHECK(requireError(app->audition().play(prepared, "music:1")).code == "engine.stopped");
    CHECK_FALSE(app->audition().status().playing);

    constexpr std::int64_t kCaptured = 64;
    DummyBackend backend({.mode = DummyBackend::Mode::Manual, .captureFrames = kCaptured * kBlock});
    const BackendConfig config{.sampleRate = 48000, .blockSize = kBlock, .outputs = 4};
    REQUIRE(app->startEngine(backend, config, {.anticipative = false}).ok());
    backend.run(2);

    // Published at once, with no decode to wait for.
    const auto info = requireValue(app->audition().play(prepared, "music:1"));
    CHECK(info.path == "music:1");
    CHECK(info.seconds == doctest::Approx(1000 / 48000.0));
    CHECK(info.channels == 2);
    auto status = app->audition().status();
    CHECK(status.playing);
    CHECK_FALSE(status.decoding);
    CHECK(status.path == "music:1");
    CHECK(status.position == 0);
    backend.run(1);
    app->tick();
    CHECK(app->audition().status().position == doctest::Approx(kBlock / 48000.0));
    backend.run(3);  // 1000 frames end in the fourth cycle
    app->tick();
    CHECK_FALSE(app->audition().status().playing);
    CHECK(app->audition().status().path.empty());
    const auto& out = backend.capture().channels;
    for (std::size_t c = 0; c < 4; ++c) {
        CAPTURE(c);
        std::size_t wrong = 6 * kBlock;
        for (std::size_t i = 0; i < 6 * kBlock && wrong == 6 * kBlock; ++i) {
            const bool heard = c < 2 && i >= 2 * kBlock && i < 2 * kBlock + 1000;
            const auto& voice = c == 0 ? prepared.voice->left : prepared.voice->right;
            if (out[c][i] != (heard ? voice[i - 2 * kBlock] : 0.0f)) wrong = i;
        }
        CHECK(wrong == 6 * kBlock);  // the first frame that differs
    }

    // It plays again; audio for another rate is refused and leaves it alone.
    REQUIRE(app->audition().play(prepared, "music:2"));
    const auto other = requireValue(prepareAudition(sound(1000), 44100));
    CHECK(requireError(app->audition().play(other, "music:3")).code == "audition.rate");
    CHECK(requireError(app->audition().play({}, "music:3")).code == "audition.rate");
    CHECK(app->audition().status().path == "music:2");
    app->audition().stop();
    CHECK_FALSE(app->audition().status().playing);

    // It replaces a file, whose decode then never takes the bus back; a file
    // replaces it in turn.
    const fs::path wav = root / "tone.wav";
    REQUIRE(audio::writeWav(wav, sound(5000)));
    REQUIRE(app->audition().play(wav));
    CHECK(app->audition().status().decoding);
    REQUIRE(app->audition().play(prepared, "music:4"));
    CHECK_FALSE(app->audition().status().decoding);
    app->tick();
    CHECK(app->audition().status().path == "music:4");
    REQUIRE(app->audition().play(wav));
    CHECK(app->audition().status().decoding);
    CHECK(app->audition().status().path == wav.string());

    // No frames: accepted as an empty file is, and nothing plays.
    const auto empty = requireValue(prepareAudition(sound(0), 48000));
    REQUIRE(app->audition().play(empty, "music:5"));
    CHECK_FALSE(app->audition().status().playing);

    // The engine stopping ends it, and the rate is checked again after a
    // restart: the same voice is no longer the device's.
    REQUIRE(app->audition().play(prepared, "music:6"));
    app->stopEngine();
    CHECK_FALSE(app->audition().status().playing);
    DummyBackend faster({.mode = DummyBackend::Mode::Manual});
    REQUIRE(app->startEngine(faster, {.sampleRate = 96000, .blockSize = kBlock, .outputs = 4},
                             {.anticipative = false})
                .ok());
    CHECK(requireError(app->audition().play(prepared, "music:6")).code == "audition.rate");
    CHECK_FALSE(app->audition().status().playing);
    app->stopEngine();
}

TEST_CASE("audition: a looping voice wraps at its last frame, however short its cycle" *
          doctest::description("rt")) {
    const model::Session silent = model::Session::create(model::Project::linear());
    const std::int64_t at = 3;
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}})
        // Not a multiple of the block, one block exactly, several wraps in a
        // callback, and a single frame.
        for (const std::size_t length : {1000, 256, 7, 1})
            for (const bool stereo : {true, false}) {
                CAPTURE(options.anticipative);
                CAPTURE(length);
                CAPTURE(stereo);
                const auto voice = rampVoice(length, stereo);
                voice->loop = true;
                const auto& right = stereo ? voice->right : voice->left;
                std::uint64_t serial = 0;
                std::vector<AuditionState> states;
                const auto out = run(silent, options, false, [&](Engine& e, std::int64_t c) {
                    if (c == at) serial = e.audition(voice);
                    states.push_back(e.auditionState());
                });
                const std::size_t from = at * kBlock;
                for (std::size_t c = 0; c < 4; ++c) {
                    CAPTURE(c);
                    std::size_t wrong = out[c].size();
                    for (std::size_t i = 0; i < out[c].size() && wrong == out[c].size(); ++i) {
                        float expected = 0;
                        if (c < 2 && i >= from)
                            expected = (c == 0 ? voice->left : right)[(i - from) % length];
                        if (out[c][i] != expected) wrong = i;
                    }
                    CHECK(wrong == out[c].size());  // the first frame that differs
                }
                // It never ends, and its frame stays within the cycle.
                REQUIRE(states.size() == kCycles);
                for (std::int64_t c = at + 1; c < kCycles; ++c) {
                    CAPTURE(c);
                    const AuditionState& s = states[static_cast<std::size_t>(c)];
                    CHECK(s.playing);
                    CHECK(s.serial == serial);
                    CHECK(s.position == static_cast<std::int64_t>(static_cast<std::size_t>(c - at) *
                                                                  kBlock % length));
                }
            }
}

TEST_CASE("audition: a looping voice keeps wrapping under the fade of a stop or a replacement" *
          doctest::description("rt")) {
    const model::Session silent = model::Session::create(model::Project::linear());
    const std::int64_t at = 4, change = 12;
    const std::size_t from = change * kBlock, played = (change - at) * kBlock;
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}})
        // 2100: the cycle ends 52 frames into the fade; 7: it wraps 34 times.
        for (const std::size_t length : {2100, 7})
            for (const bool replace : {false, true}) {
                CAPTURE(options.anticipative);
                CAPTURE(length);
                CAPTURE(replace);
                const auto first = rampVoice(length), second = rampVoice(3000);
                first->loop = true;  // what replaces it plays once
                AuditionState last;
                const auto out = run(silent, options, false, [&](Engine& e, std::int64_t c) {
                    if (c == at) e.audition(first);
                    if (c == change) e.audition(replace ? second : nullptr);
                    last = e.auditionState();
                });
                for (std::size_t c = 0; c < 2; ++c) {
                    CAPTURE(c);
                    const auto& old = c == 0 ? first->left : first->right;
                    const auto& next = c == 0 ? second->left : second->right;
                    std::size_t wrong = out[c].size();
                    for (std::size_t i = from; i < out[c].size() && wrong == out[c].size(); ++i) {
                        const std::size_t k = i - from;
                        float expected = 0;
                        if (k < kFade)
                            expected +=
                                (1.0f - static_cast<float>(k + 1) / static_cast<float>(kFade)) *
                                old[(played + k) % length];
                        if (replace && k < next.size()) expected += next[k];
                        if (out[c][i] != expected) wrong = i;
                    }
                    CHECK(wrong == out[c].size());  // the first frame that differs
                }
                CHECK_FALSE(last.playing);
            }
}

TEST_CASE("audition: a looping voice is freed once its fade is over, or the engine stops" *
          doctest::description("rt")) {
    auto [pool, media, backend, engine] =
        ManualRig(kInCallback, {.sampleRate = 48000, .blockSize = 128});
    REQUIRE(engine.load(model::Session::create(model::Project::linear())));
    auto publish = [&rig = engine] {
        auto voice = rampVoice(50);
        voice->loop = true;
        std::weak_ptr<AuditionVoice> watch = voice;
        rig.audition(std::move(voice));
        return watch;
    };
    const auto first = publish();
    backend.run(20);
    engine.service();
    CHECK_FALSE(first.expired());  // many cycles on, still playing
    const auto second = publish();
    backend.run(1);
    engine.service();
    CHECK_FALSE(first.expired());  // 128 of its 240 fade frames
    backend.run(1);
    engine.service();
    CHECK(first.expired());
    CHECK_FALSE(second.expired());
    engine.audition(nullptr);
    backend.run(2);
    engine.service();
    CHECK(second.expired());
    const auto third = publish();
    backend.run(1);
    CHECK(engine.auditionState().playing);
    engine.stop();
    CHECK(third.expired());
    CHECK_FALSE(engine.auditionState().playing);
}

TEST_CASE("audition: prepared audio loops only when asked, and only when it is whole") {
    const auto ramp = rampVoice(1000);
    audio::AudioData sound;
    sound.sampleRate = 48000;
    sound.channels = {ramp->left, ramp->right};
    CHECK_FALSE(requireValue(prepareAudition(sound, 48000)).voice->loop);
    CHECK_FALSE(requireValue(auditionVoice(sound, 48000)).get()->loop);  // a file's

    // Exactly the cap loops whole; one frame more is refused, where playing
    // it once keeps its start.
    const auto looped = requireValue(prepareAudition(sound, 48000, 1000, true));
    CHECK(looped.voice->loop);
    CHECK(looped.voice->left == sound.channels[0]);
    CHECK(looped.voice->right == sound.channels[1]);
    CHECK_FALSE(looped.info.truncated);
    const auto error = requireError(prepareAudition(sound, 48000, 999, true));
    CHECK(error.code == "audition.loop");
    CHECK_FALSE(error.hint.empty());
    CHECK(requireValue(prepareAudition(sound, 48000, 999)).info.truncated);
    // The cap counts at the device's rate when that is the higher.
    CHECK(requireError(prepareAudition(sound, 96000, 1999, true)).code == "audition.loop");
    CHECK(requireValue(prepareAudition(sound, 96000, 2000, true)).voice->frames() == 2000);
    audio::AudioData head = sound;
    head.truncated = true;  // cut before it came here
    CHECK(requireError(prepareAudition(head, 48000, 1000, true)).code == "audition.loop");

    const fs::path root = supple::test::uniqueTempDir("supple-audition-loop-");
    struct Cleanup {
        fs::path dir;
        ~Cleanup() { fs::remove_all(dir); }
    } cleanup{root};
    AppOptions o;
    o.workdir = root;
    o.chainDir = root / "chains";
    o.presetDir = root / "presets";
    o.templateDir = root / "templates";
    o.projectTemplateDir = root / "project-templates";
    o.pluginPath = {kFixture};
    auto app = requireValue(EngineApp::create(o, model::Project::linear()));
    DummyBackend backend({.mode = DummyBackend::Mode::Manual});
    REQUIRE(app->startEngine(backend, {.sampleRate = 48000, .blockSize = kBlock, .outputs = 2},
                             {.anticipative = false})
                .ok());
    REQUIRE(app->audition().play(looped, "music:loop"));
    CHECK(app->audition().status().position == 0);
    for (std::size_t c = 1; c <= 20; ++c) {
        CAPTURE(c);
        backend.run(1);
        app->tick();
        const auto status = app->audition().status();
        CHECK(status.playing);
        CHECK(status.path == "music:loop");
        CHECK(status.seconds == doctest::Approx(1000 / 48000.0));
        CHECK(status.position == doctest::Approx(static_cast<double>(c * kBlock % 1000) / 48000.0));
        CHECK(status.position < status.seconds);
    }
    app->audition().stop();
    CHECK_FALSE(app->audition().status().playing);
    // Replaced by audio that plays once, it ends with that.
    REQUIRE(app->audition().play(looped, "music:loop"));
    backend.run(5);
    REQUIRE(app->audition().play(requireValue(prepareAudition(sound, 48000)), "music:once"));
    backend.run(1);
    CHECK(app->audition().status().path == "music:once");
    CHECK(app->audition().status().position == doctest::Approx(kBlock / 48000.0));
    backend.run(3);
    CHECK_FALSE(app->audition().status().playing);
    // Nothing to repeat: accepted, and nothing plays.
    audio::AudioData empty = sound;
    for (auto& channel : empty.channels) channel.clear();
    REQUIRE(app->audition().play(requireValue(prepareAudition(empty, 48000, 1000, true)),
                                 "music:empty"));
    CHECK_FALSE(app->audition().status().playing);
    app->stopEngine();
}

TEST_CASE("audition: a cancel or a newer request ends the wait for a file") {
    // The disk is stopped, so nothing but the cancel can end the wait.
    disk_audio::SlowDisk disk("supple-audition-cancel-");
    const fs::path wav = disk.folder.path / "long.wav";
    REQUIRE(audio::writeWav(wav, disk_audio::noise(1, 2, 4)));
    for (const bool newer : {false, true}) {
        CAPTURE(newer);
        std::atomic<int> woken{0};
        AuditionLoadJob loader([&] { ++woken; }, loadAudition);
        AuditionFile file{.path = wav, .frames = 48000, .rate = 48000, .reader = disk.reader};
        disk.open(false);
        REQUIRE(loader.request(file) == 1);
        while (disk.reader->stats().waiting == 0) std::this_thread::yield();  // it waits
        if (newer) {
            file.path = disk.folder.path / "missing.wav";
            loader.request(file);
        } else {
            loader.cancel();
        }
        while (loader.discarded() == 0) std::this_thread::yield();
        if (newer) {
            // The newer request is answered: the missing file's error.
            while (woken == 0) std::this_thread::yield();
            auto done = loader.take();
            REQUIRE(done);
            CHECK(done->generation == 2);
            REQUIRE_FALSE(done->result);
            CHECK(done->result.error().code == "audio.open");
        } else {
            CHECK(woken == 0);
            CHECK_FALSE(loader.take());
        }
        disk.open(true);
        disk.settle();
    }
}

TEST_CASE("audition: a stopping engine is silent in a cycle the device runs after the request" *
          doctest::description("rt")) {
    // Engine::stop asks the callback for silence, then closes the device; a
    // device may run another cycle in between. This one runs one in stop().
    struct LateCycle : DummyBackend {
        using DummyBackend::DummyBackend;
        bool late = true;
        void stop() override {
            if (std::exchange(late, false)) run(1);
            DummyBackend::stop();
        }
    };
    const model::Session silent = model::Session::create(model::Project::linear());
    for (const EngineOptions& options : {kInCallback, EngineOptions{.workers = 0}}) {
        CAPTURE(options.anticipative);
        auto pool = makePool();
        MediaCache media;
        LateCycle backend({.mode = DummyBackend::Mode::Manual, .captureFrames = 4 * kBlock});
        Engine engine(pool, media, options);
        REQUIRE(engine.start(backend, {.sampleRate = 48000, .blockSize = kBlock}));
        REQUIRE(engine.load(silent));
        const auto voice = rampVoice(100000);
        REQUIRE(engine.audition(voice) != 0);
        backend.run(2);
        CHECK(engine.auditionState().playing);
        engine.stop();
        REQUIRE(backend.cycles() == 3);  // the late cycle ran
        const auto& out = backend.capture().channels;
        for (std::size_t c = 0; c < 2; ++c) {
            CAPTURE(c);
            // Heard up to the request, at unity...
            CHECK(out[c][2 * kBlock - 1] == (c == 0 ? voice->left : voice->right)[2 * kBlock - 1]);
            // ... and not at all in the cycle after it.
            CHECK(std::all_of(out[c].begin() + 2 * kBlock, out[c].begin() + 3 * kBlock,
                              [](float v) { return v == 0.0f; }));
        }
    }
}
