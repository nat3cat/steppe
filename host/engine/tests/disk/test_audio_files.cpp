// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
// The cache of converted audio: made once, kept while it is used, and never in
// the way when it cannot be written.
#include <doctest/doctest.h>
#include <supple/audio/audio_file.h>
#include <supple/test/result.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include "app/session_lock.h"
#include "disk/audio_files.h"
#include "engine_fixture.h"

using namespace supple;
using namespace supple::engine::detail;
namespace fs = std::filesystem;

namespace {
// A second of a constant, 192 kB.
constexpr std::uint64_t kBytes = 48000 * sizeof(float);
AudioFiles::Make constant(float value, int* made = nullptr) {
    return [=](std::span<AudioFiles::Output> outputs) -> Status {
        if (made) ++*made;
        for (AudioFiles::Output& output : outputs) {
            SUPPLE_TRY(output.open(48000, 1));
            const std::vector<float> run(48000, value);
            SUPPLE_TRY(output.writer.append(run.data(), run.size()));
        }
        return okStatus();
    };
}
std::vector<std::string> names(std::initializer_list<const char*> list) {
    return {list.begin(), list.end()};
}
std::size_t filesIn(const fs::path& folder) {
    std::size_t count = 0;
    for (const auto& entry : fs::directory_iterator(folder)) count += entry.is_regular_file();
    return count;
}
void age(const fs::path& file, std::chrono::hours by) {
    fs::last_write_time(file, fs::file_time_type::clock::now() - by);
}
}  // namespace

TEST_CASE("audio is converted once for each name") {
    const engine_fixture::ProcessTempDir dir("supple-audio-files-");
    AudioFiles files(dir.path / "cache");
    int made = 0;
    const auto first =
        requireValue(files.files(names({"a", "b"}), 2 * kBytes, constant(.5f, &made)));
    REQUIRE(first.size() == 2);
    CHECK(*first[0] != *first[1]);
    CHECK(filesIn(dir.path / "cache") == 2);
    CHECK(fs::exists(files.pathOf("a")));
    const auto audio = requireValue(audio::readAudio(*first[1]));
    CHECK(audio.frames() == 48000);
    CHECK(audio.channels[0][47999] == .5f);

    const auto again = requireValue(files.files(names({"b"}), kBytes, constant(1, &made)));
    CHECK(made == 1);
    CHECK(again[0] == first[1]);  // one lease, so it is known to be in use
    // Another name is another file, and one that turned out bad is made again.
    (void)requireValue(files.files(names({"c"}), kBytes, constant(.25f, &made)));
    CHECK(made == 2);
    files.discard(first[0]);
    (void)requireValue(files.files(names({"a"}), kBytes, constant(.5f, &made)));
    CHECK(made == 3);
}

TEST_CASE("a conversion that fails leaves nothing behind") {
    const engine_fixture::ProcessTempDir dir("supple-audio-files-fail-");
    AudioFiles files(dir.path);
    const auto failed =
        files.files(names({"a"}), kBytes, [](std::span<AudioFiles::Output> outputs) -> Status {
            SUPPLE_TRY(outputs[0].open(48000, 1));
            const float sample = 1;
            SUPPLE_TRY(outputs[0].writer.append(&sample, 1));
            return Error("test.stopped", "stopped");
        });
    REQUIRE_FALSE(failed);
    CHECK(failed.error().code == "test.stopped");
    CHECK(fs::is_empty(dir.path));
}

TEST_CASE("a folder that cannot take the audio says so") {
    const engine_fixture::ProcessTempDir dir("supple-audio-files-full-", true);
    int made = 0;
    const auto code = [&](AudioFiles files) {
        const auto result = files.files(names({"a"}), kBytes, constant(1, &made));
        return result ? std::string() : result.error().code;
    };
    CHECK(code(AudioFiles(fs::path{})) == "media.cache");
    // The disk has to keep more free than it has.
    CHECK(code(AudioFiles(dir.path / "full", {.spare = std::uint64_t{1} << 62})) == "media.cache");
    // A file is where the folder should be.
    std::ofstream(dir.path / "file") << "x";
    CHECK(code(AudioFiles(dir.path / "file")) == "media.cache");
    CHECK(made == 0);
}

TEST_CASE("audio that is not needed yet is made along if there is room for it") {
    const engine_fixture::ProcessTempDir dir("supple-audio-files-along-", true);
    AudioFiles files(dir.path, {.spare = 0});
    const auto there = [&] {
        std::string out;
        for (const char* name : {"a", "b", "c", "d"})
            if (fs::exists(files.pathOf(name))) out += name;
        return out;
    };
    int made = 0;
    const auto make = [&](std::initializer_list<const char*> asked, std::uint64_t bytes) {
        return requireValue(files.files(names(asked), bytes, constant(1, &made), 1)).size();
    };
    CHECK(make({"a", "b"}, 2 * kBytes) == 1);
    CHECK(there() == "ab");
    CHECK(make({"b", "c"}, 2 * kBytes) == 1);  // c isn't missed
    CHECK(there() == "ab");
    CHECK(made == 1);
    // All four would take more than there is, and the one that is needed doesn't.
    const auto free = fs::space(dir.path).available;
    CHECK(make({"c", "d", "a", "b"}, free / 2 * 4) == 1);
    CHECK(fs::exists(files.pathOf("c")));
    CHECK_FALSE(fs::exists(files.pathOf("d")));
    CHECK(made == 2);
}

TEST_CASE("what was used last stays when the cache is full") {
    const engine_fixture::ProcessTempDir dir("supple-audio-files-prune-");
    AudioFiles files(dir.path, {.bytes = 3 * kBytes + kBytes / 2});
    const auto make = [&](const char* name) {
        (void)requireValue(files.files(names({name}), kBytes, constant(1)));
        return files.pathOf(name);
    };
    const fs::path a = make("a"), b = make("b"), c = make("c");
    age(a, std::chrono::hours(5));
    age(b, std::chrono::hours(30));
    age(c, std::chrono::hours(10));
    // The oldest goes; one in use does not, however old it is.
    const auto lease = requireValue(files.files(names({"c"}), kBytes, constant(1)));
    age(c, std::chrono::hours(100));
    const fs::path d = make("d");
    CHECK(fs::exists(a));
    CHECK_FALSE(fs::exists(b));
    CHECK(fs::exists(c));
    // One used within the hour is taken to be in use elsewhere: the folder may
    // hold more than it should for that long.
    age(a, std::chrono::hours(0));
    const fs::path e = make("e");
    for (const fs::path& file : {a, c, d, e}) CHECK(fs::exists(file));

    // What another process left unfinished a day ago goes too, today's stays.
    const fs::path old = dir.path / ".part-old", fresh = dir.path / ".part-fresh";
    std::ofstream(old) << "x";
    std::ofstream(fresh) << "x";
    age(old, std::chrono::hours(25));
    (void)make("f");
    CHECK_FALSE(fs::exists(old));
    CHECK(fs::exists(fresh));
}

TEST_CASE("two that need the same audio at once get one file") {
    const engine_fixture::ProcessTempDir dir("supple-audio-files-race-");
    std::vector<std::thread> threads;
    std::vector<AudioFile> got(6);
    for (std::size_t i = 0; i < got.size(); ++i)
        threads.emplace_back([&, i] {
            AudioFiles files(dir.path);
            if (auto made = files.files(names({"a"}), kBytes, constant(.125f))) got[i] = (*made)[0];
        });
    for (auto& thread : threads) thread.join();
    for (const AudioFile& file : got) CHECK(file == got[0]);
    CHECK(filesIn(dir.path) == 1);
    CHECK(requireValue(audio::readAudio(*got[0])).frames() == 48000);
}

TEST_CASE("a file another process plays stays, one a crashed process played does not") {
    const engine_fixture::ProcessTempDir dir("supple-audio-files-shared-");
    AudioFiles files(dir.path, {.bytes = 2 * kBytes + kBytes / 2});
    const auto make = [&](const char* name) {
        (void)requireValue(files.files(names({name}), kBytes, constant(1)));
        return files.pathOf(name);
    };
    const fs::path played = make("played"), crashed = make("crashed");
    // As the other processes do: a name of their own in a folder they lock.
    const fs::path one = dir.path / ".pending" / "one", two = dir.path / ".pending" / "two";
    for (const auto& [folder, file] : {std::pair{one, played}, std::pair{two, crashed}}) {
        fs::create_directories(folder);
        fs::create_hard_link(file, folder / "1");
        age(file, std::chrono::hours(100));
    }
    const auto lock = SessionLock::tryAcquire(one);
    REQUIRE(lock);
    (void)SessionLock::tryAcquire(two);  // and lets go of it

    const fs::path next = make("next");
    CHECK(fs::exists(played));
    CHECK_FALSE(fs::exists(crashed));
    CHECK_FALSE(fs::exists(two));
    CHECK(fs::exists(one / "1"));
    CHECK(fs::exists(next));
}

TEST_CASE("a file in use is there although its folder was emptied, and leaves no name behind") {
    const engine_fixture::ProcessTempDir dir("supple-audio-files-own-");
    AudioFiles files(dir.path);
    int made = 0;
    auto lease = requireValue(files.files(names({"a"}), kBytes, constant(.5f, &made)));
    // Another process prunes, or the user empties the folder.
    fs::remove(files.pathOf("a"));
    CHECK(requireValue(audio::readAudio(*lease[0])).frames() == 48000);
    CHECK(requireValue(files.files(names({"a"}), kBytes, constant(.5f, &made))) == lease);
    CHECK(made == 1);
    lease.clear();
    CHECK(fs::is_empty(dir.path));
}

TEST_CASE("the whole folder can be deleted while its files are in use") {
    const engine_fixture::ProcessTempDir dir("supple-audio-files-all-");
    AudioFiles files(dir.path);
    int made = 0;
    const auto a = requireValue(files.files(names({"a"}), kBytes, constant(.5f, &made)));
    fs::remove_all(dir.path);
    for (const char* name : {"a", "b"}) {
        CAPTURE(name);
        auto lease = requireValue(files.files(names({name}), kBytes, constant(.25f, &made)));
        CHECK(requireValue(audio::readAudio(*lease[0])).channels[0][0] == .25f);
        // It has a name that a pruning process respects.
        CHECK(*lease[0] != files.pathOf(name));
        CHECK(fs::hard_link_count(files.pathOf(name)) == 2);
    }
    CHECK(made == 3);
}
