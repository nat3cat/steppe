// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>
#include <supple/test/result.h>

#include <filesystem>
#include <fstream>
#include <vector>

#include <supple/audio/audio_store.h>
#include "../../../tests/file_platform.h"

using namespace supple::audio;
namespace fs = std::filesystem;

namespace {
AudioData ramp(std::size_t frames, std::size_t channels, float from = 0) {
    AudioData d;
    d.sampleRate = 44100;
    d.channels.assign(channels, std::vector<float>(frames));
    for (std::size_t c = 0; c < channels; ++c)
        for (std::size_t i = 0; i < frames; ++i)
            d.channels[c][i] = from + static_cast<float>(i * channels + c);
    return d;
}
}  // namespace

TEST_CASE("a store gives back what was written, held or on the disk") {
    const auto dir = supple::test::uniqueTempDir("supple-store-");
    const auto audio = ramp(40000, 3);
    for (const bool onDisk : {false, true}) {
        CAPTURE(onDisk);
        AudioStore store(dir / "made" / "for it", onDisk ? 30000 : AudioStore::kHeld);
        REQUIRE(store.begin(44100, 3, 40000));
        // Written in runs of every size, read in between.
        std::vector<float> last(3);
        float* one[] = {&last[0], &last[1], &last[2]};
        for (std::size_t at = 0; at < audio.frames();) {
            const std::size_t n = std::min<std::size_t>(at / 3 + 1, audio.frames() - at);
            const float* in[] = {audio.channels[0].data() + at, audio.channels[1].data() + at,
                                 audio.channels[2].data() + at};
            REQUIRE(store.write(in, n));
            at += n;
            REQUIRE(store.frames() == static_cast<std::int64_t>(at));
            REQUIRE(store.read(static_cast<std::int64_t>(at / 2), 1, one));
            CHECK(last[2] == audio.channels[2][at / 2]);
        }
        CHECK(store.onDisk() == onDisk);
        CHECK(store.sampleRate() == 44100);
        CHECK(store.channels() == 3);
        CHECK(requireValue(readAll(store)).channels == audio.channels);
        // Anywhere, backwards too, and to the end exactly.
        for (const std::int64_t first : {39990, 0, 17000, 16384}) {
            std::vector<std::vector<float>> got(3, std::vector<float>(10));
            float* out[] = {got[0].data(), got[1].data(), got[2].data()};
            REQUIRE(store.read(first, 10, out));
            for (std::size_t c = 0; c < 3; ++c)
                CHECK(std::equal(got[c].begin(), got[c].end(), audio.channels[c].begin() + first));
        }
        // More after it, from another source.
        const auto more = ramp(20000, 3, 1e6f);
        HeldAudio held(more);
        REQUIRE(store.append(held));
        const auto both = requireValue(readAll(store));
        REQUIRE(both.frames() == 60000);
        CHECK(both.channels[1][39999] == audio.channels[1][39999]);
        CHECK(both.channels[1][40000] == more.channels[1][0]);
        CHECK(both.channels[2][59999] == more.channels[2][19999]);
        // Moved, it is the same store; begun again, an empty one.
        AudioStore moved = std::move(store);
        CHECK(requireValue(readAll(moved)).channels == both.channels);
        REQUIRE(moved.begin(48000, 1, 0));
        CHECK(moved.frames() == 0);
        CHECK(moved.channels() == 1);
    }
    CHECK(fs::is_empty(dir / "made" / "for it"));  // nothing of it stays
    fs::remove_all(dir);
}

TEST_CASE("a store that cannot reach its folder says so") {
    const auto dir = supple::test::uniqueTempDir("supple-store-refused-");
    fs::create_directories(dir);
    std::ofstream(dir / "file") << "in the way";
    AudioStore store(dir / "file", 10);
    const auto audio = ramp(100, 1);
    REQUIRE(store.begin(44100, 1, 100));
    const float* in[] = {audio.channels[0].data()};
    REQUIRE(store.write(in, 10));  // held: no folder is needed
    const auto error = requireError(store.write(in, 100));
    CHECK(error.code == "file.write");
    CHECK_FALSE(error.hint.empty());
    fs::remove_all(dir);
}
