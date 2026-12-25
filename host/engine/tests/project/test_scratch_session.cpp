// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 Supple Audio
#include <doctest/doctest.h>

#include <filesystem>
#include <string>
#include <vector>

#include "app/scratch_session.h"
#include "app_test_support.h"
#include "supple/base/files.h"
#include "supple/test/result.h"

using namespace supple;
using namespace supple::engine;
using namespace app_test;
namespace fs = std::filesystem;

namespace {
struct Rig {
    Root root;
    const fs::path folder = root.path / "unsaved" / "run", project = root.path / "song";
    ScratchSession scratch{folder, root.path / "work"};
    std::vector<schema::Warning> warnings;
    bool published = false;

    Rig() {
        scratch.hold();
        write("media/rec/Vocal-1.wav", "one");
        write("media/loop.wav", "two");
    }
    void write(const std::string& name, const std::string& text) {
        fs::create_directories((folder / name).parent_path());
        REQUIRE(writeFileAtomic(folder / name, text));
    }
    Status save(Status outcome = okStatus()) {
        MediaStage stage(folder / "media", project / "media", MediaStage::Originals::Go);
        return scratch.moveMedia(
            stage, {},
            [&] {
                published = true;
                return outcome;
            },
            &warnings);
    }
    static std::string text(const fs::path& file) {
        const auto read = readTextFile(file);
        return read ? *read : "(" + read.error().code + ")";
    }
    std::size_t copies() const {
        std::size_t n = 0;
        std::error_code ec;
        for (fs::recursive_directory_iterator it(project, ec), end; !ec && it != end;
             it.increment(ec))
            n += it->is_regular_file();
        return n;
    }
};
}  // namespace

TEST_CASE_FIXTURE(Rig, "a first save leaves out what a job has not finished") {
    // A job writes on in the first; the others are what a crash of an earlier version left.
    for (const char* pending : {".pending/7-1/1", ".freeze-pending/a.wav", ".mix-pending/7-2/b.wav",
                                ".consolidate-pending/7-3/c.wav"})
        write(std::string("media/") + pending, "unfinished");
    REQUIRE(save());
    CHECK(text(project / "media/loop.wav") == "two");
    CHECK(copies() == 2);
    CHECK(text(folder / "media/.pending/7-1/1") == "unfinished");
    CHECK(warnings.empty());
}

TEST_CASE_FIXTURE(Rig, "a first save moves the media and leaves nothing behind") {
    std::vector<fs::path> asked;
    bool resumed = false;
    scratch.addReader([&](const fs::path& from, const fs::path& to) {
        asked = {from, to};
        CHECK(fs::exists(folder / "media/loop.wav"));
        return [&] { resumed = true; };
    });
    REQUIRE(save());
    CHECK(text(project / "media/rec/Vocal-1.wav") == "one");
    CHECK(text(project / "media/loop.wav") == "two");
    CHECK(copies() == 2);
    CHECK_FALSE(fs::exists(folder / "media"));
    CHECK(asked == std::vector<fs::path>{folder / "media", project / "media"});
    CHECK(resumed);
    CHECK(warnings.empty());
    scratch.release();
    CHECK_FALSE(fs::exists(folder));
}

TEST_CASE_FIXTURE(Rig, "a first save that cannot write the project changes nothing") {
    SUBCASE("the project's file fails") {
        const auto failed = save(Error("file.write", "no space"));
        REQUIRE_FALSE(failed);
        CHECK(failed.error().code == "file.write");
        CHECK(copies() == 0);
    }
    SUBCASE("a media file is there already") {
        fs::create_directories(project / "media");
        REQUIRE(writeFileAtomic(project / "media/loop.wav", "theirs"));
        const auto failed = save();
        REQUIRE_FALSE(failed);
        CHECK(failed.error().code == "project.media_exists");
        CHECK_FALSE(published);
        CHECK(text(project / "media/loop.wav") == "theirs");
        CHECK(copies() == 1);
    }
    SUBCASE("a media file of the same length is there already") {
        fs::create_directories(project / "media");
        REQUIRE(writeFileAtomic(project / "media/loop.wav", "2.0"));
        CHECK(requireError(save()).code == "project.media_exists");
        CHECK(text(project / "media/loop.wav") == "2.0");
        CHECK(copies() == 1);
    }
    CHECK(text(folder / "media/rec/Vocal-1.wav") == "one");
    CHECK(text(folder / "media/loop.wav") == "two");
}

TEST_CASE_FIXTURE(Rig, "a first save goes on where one that crashed had placed the media") {
    fs::create_directories(project / "media/rec");
    REQUIRE(writeFileAtomic(project / "media/rec/Vocal-1.wav", "one"));
    REQUIRE(save());
    CHECK(text(project / "media/rec/Vocal-1.wav") == "one");
    CHECK(text(project / "media/loop.wav") == "two");
    CHECK_FALSE(fs::exists(folder / "media"));
}

TEST_CASE_FIXTURE(Rig, "a project that may be on disk keeps its media, and so does the folder") {
    REQUIRE_FALSE(save(Error("project.sync", "the disk did not confirm the file")));
    CHECK(copies() == 2);
    CHECK(text(folder / "media/loop.wav") == "two");
}

TEST_CASE("an unsaved project's folder is given up only when it holds nothing else") {
    Root root;
    const fs::path folder = root.path / "unsaved";
    SUBCASE("discarded with everything in it") {
        ScratchSession scratch{folder, root.path / "work"};
        scratch.hold();
        REQUIRE(writeFileAtomic(folder / "autosave-1.json", "{}"));
        scratch.discard();
        CHECK_FALSE(fs::exists(folder));
    }
    SUBCASE("never when the work directory is in it") {
        fs::create_directories(folder / "work");
        ScratchSession scratch{folder, folder / "work"};
        scratch.hold();
        scratch.discard();
        CHECK(fs::exists(folder / "work"));
    }
    SUBCASE("released, a file that is not an autosave stays") {
        ScratchSession scratch{folder, root.path / "work"};
        scratch.hold();
        REQUIRE(writeFileAtomic(folder / "autosave-1.json", "{}"));
        REQUIRE(writeFileAtomic(folder / "kept.wav", "x"));
        scratch.release();
        CHECK_FALSE(fs::exists(folder / "autosave-1.json"));
        CHECK(fs::exists(folder / "kept.wav"));
    }
}
